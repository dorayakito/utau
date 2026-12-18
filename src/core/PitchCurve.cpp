#include "core/PitchCurve.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace utau::core {

namespace {

constexpr double kPi = 3.14159265358979323846;

double ticksToSec(int ticks, double tempo) {
    return (static_cast<double>(ticks) / kTicksPerBeat) * (60.0 / std::max(20.0, tempo));
}

double interpSegment(double t, PitchCurveType type) {
    t = std::clamp(t, 0.0, 1.0);
    switch (type) {
    case PitchCurveType::Linear:
        return t;
    case PitchCurveType::R:
        return std::sin(0.5 * kPi * t);
    case PitchCurveType::J:
        return 1.0 - std::cos(0.5 * kPi * t);
    case PitchCurveType::S:
    default:
        return 0.5 - 0.5 * std::cos(kPi * t);
    }
}

void applyFlagString(const std::string& s, ParsedFlags& out) {
    size_t i = 0;
    while (i < s.size()) {
        const char ch = s[i];
        if (ch == 'g' || ch == 'G') {
            ++i;
            char* endPtr = nullptr;
            const double val = std::strtod(s.c_str() + i, &endPtr);
            if (endPtr != s.c_str() + i) {
                out.gender = std::clamp(val, -50.0, 50.0);
                i = static_cast<size_t>(endPtr - s.c_str());
            }
        } else if (ch == 'B') {
            ++i;
            if (i + 1 < s.size() && s[i] == 'R' && s[i + 1] == 'E') {
                i += 2;
            }
            char* endPtr = nullptr;
            const double val = std::strtod(s.c_str() + i, &endPtr);
            if (endPtr != s.c_str() + i) {
                out.breathiness = std::clamp(val, 0.0, 100.0);
                i = static_cast<size_t>(endPtr - s.c_str());
            }
        } else {
            ++i;
        }
    }
}

} // namespace

ParsedFlags parseFlags(const std::string& globalFlags, const std::string& noteFlags) {
    ParsedFlags res;
    applyFlagString(globalFlags, res);
    applyFlagString(noteFlags, res);
    return res;
}

double getFlagValue(const std::string& flags, char key, double fallback) {
    const size_t pos = flags.find(key);
    if (pos == std::string::npos) return fallback;
    char* endPtr = nullptr;
    const double val = std::strtod(flags.c_str() + pos + 1, &endPtr);
    return (endPtr != flags.c_str() + pos + 1) ? val : fallback;
}

std::string setFlagValue(const std::string& flags, char key, int value) {
    std::string out;
    size_t i = 0;
    while (i < flags.size()) {
        if (flags[i] == key) {
            ++i;
            if (i < flags.size() && (flags[i] == '-' || flags[i] == '+')) ++i;
            while (i < flags.size() && (std::isdigit(static_cast<unsigned char>(flags[i])) || flags[i] == '.')) {
                ++i;
            }
        } else {
            out.push_back(flags[i++]);
        }
    }
    if (value != 0) {
        out.push_back(key);
        out += std::to_string(value);
    }
    return out;
}

void ensureDefaultMode2Points(Note& note, const Note* prevNote) {
    if (!note.pitchPoints.empty()) return;
    const double startOffsetSemis = prevNote
        ? static_cast<double>(prevNote->noteNum - note.noteNum)
        : 0.0;
    note.pbsTimeMs = -note.portamentoMs * 0.5;
    note.pbsPitchSemis = startOffsetSemis;
    note.pitchPoints.push_back(PitchControlPoint{note.portamentoMs, 0.0, PitchCurveType::S});
}

double evaluatePitchAtTime(const std::vector<Note>& sortedNotes, size_t noteIndex,
                           double timeSec, double tempo, bool mode2) {
    if (noteIndex >= sortedNotes.size()) return 60.0;
    const Note& note = sortedNotes[noteIndex];
    const double noteTempo = note.tempoOverride.value_or(tempo);
    const double noteStartSec = ticksToSec(note.startTick, noteTempo);
    const double noteDurSec = std::max(0.01, ticksToSec(note.lengthTicks, noteTempo));
    const double localSec = timeSec - noteStartSec;
    const double localMs = localSec * 1000.0;

    double pitch = static_cast<double>(note.noteNum);

    if (mode2) {
        if (!note.pitchPoints.empty()) {
            // Mode2 explicit control points (PBS, PBW, PBY, PBM)
            double curT = note.pbsTimeMs;
            double curP = note.pbsPitchSemis;
            if (localMs <= curT) {
                pitch += curP;
            } else {
                bool matched = false;
                for (const auto& pt : note.pitchPoints) {
                    const double nextT = curT + std::max(0.01, pt.widthMs);
                    const double nextP = pt.pitchOffsetSemis;
                    if (localMs <= nextT) {
                        const double frac = (localMs - curT) / (nextT - curT);
                        pitch += curP + (nextP - curP) * interpSegment(frac, pt.curveType);
                        matched = true;
                        break;
                    }
                    curT = nextT;
                    curP = nextP;
                }
                if (!matched) {
                    pitch += curP;
                }
            }
        } else if (noteIndex > 0 && note.portamentoMs > 1.0) {
            // Auto Mode2 S-curve portamento from previous adjacent note
            const Note& prev = sortedNotes[noteIndex - 1];
            const double prevEndSec = ticksToSec(prev.startTick + prev.lengthTicks, noteTempo);
            const double gapSec = noteStartSec - prevEndSec;
            if (gapSec >= -0.05 && gapSec <= 0.12 && prev.lyric != "R" && prev.lyric != "r") {
                const double portSec = std::min(note.portamentoMs / 1000.0, noteDurSec * 0.75);
                const double halfPort = portSec * 0.5;
                if (localSec >= -halfPort && localSec <= halfPort && portSec > 1e-4) {
                    const double t = (localSec + halfPort) / portSec;
                    const double sCurve = interpSegment(t, PitchCurveType::S);
                    pitch = prev.noteNum + (note.noteNum - prev.noteNum) * sCurve;
                }
            }
        }
    }

    // Mode1 freehand PitchBend (cents, 5ms per sample starting at pbStartMs)
    if (!note.pitchBend.empty()) {
        const double stepMs = 5.0;
        const double relMs = localMs - note.pbStartMs;
        if (relMs >= 0.0) {
            const double idxD = relMs / stepMs;
            const size_t i0 = static_cast<size_t>(idxD);
            if (i0 < note.pitchBend.size()) {
                const size_t i1 = std::min(note.pitchBend.size() - 1, i0 + 1);
                const double frac = idxD - i0;
                const double cents = note.pitchBend[i0] * (1.0 - frac) + note.pitchBend[i1] * frac;
                pitch += cents / 100.0;
            }
        }
    }

    // Vibrato (VBR) on the tail of the note
    const double vibPct = (note.vibratoLengthPct > 0.0)
        ? note.vibratoLengthPct
        : (note.modulation > 0 ? std::min(80.0, note.modulation * 0.65) : 0.0);
    if (vibPct > 0.0 && localSec > 0.0) {
        const double vibStart = noteDurSec * (1.0 - std::clamp(vibPct, 0.0, 100.0) / 100.0);
        if (localSec >= vibStart) {
            const double vibElapsed = localSec - vibStart;
            const double vibTotal = std::max(0.01, noteDurSec - vibStart);
            const double fadeInSec = std::max(1e-4, vibTotal * (std::clamp(note.vbrFadeInPct, 0.0, 100.0) / 100.0));
            const double fadeOutSec = std::max(1e-4, vibTotal * (std::clamp(note.vbrFadeOutPct, 0.0, 100.0) / 100.0));
            const double envIn = std::min(1.0, vibElapsed / fadeInSec);
            const double envOut = std::min(1.0, std::max(0.0, (vibTotal - vibElapsed) / fadeOutSec));
            const double periodSec = std::max(0.05, note.vibratoPeriodMs / 1000.0);
            const double phaseRad = (note.vbrPhasePct / 100.0) * 2.0 * kPi;
            const double depthSemis = (note.vibratoDepthCents / 100.0) * envIn * envOut;
            const double offsetSemis = (note.vbrPitchOffsetPct / 100.0) * (note.vibratoDepthCents / 100.0);
            pitch += std::sin(2.0 * kPi * vibElapsed / periodSec + phaseRad) * depthSemis + offsetSemis;
        }
    }

    return pitch;
}

std::array<EnvelopePoint, 7> envelopePoints(const Envelope& env, double noteDurMs) {
    const double dur = std::max(0.0, noteDurMs);
    const auto v = [](double pct) { return std::clamp(pct / 100.0, 0.0, 2.0); };
    return {{
        {0.0, 0.0},
        {env.p1, v(env.v1)},
        {env.p1 + env.p2, v(env.v2)},
        {env.p1 + env.p2 + env.p5, v(env.v5)},
        {dur - env.p3 - env.p4, v(env.v3)},
        {dur - env.p4, v(env.v4)},
        {dur, 0.0},
    }};
}

double evaluateEnvelopeAtTime(const Envelope& env, double localSec, double noteDurSec) {
    const double durMs = std::max(1.0, noteDurSec * 1000.0);
    const double tMs = std::clamp(localSec * 1000.0, 0.0, durMs);
    const auto pts = envelopePoints(env, durMs);

    // Mirrors wavtool-yawu's pcm_merger: every segment is drawn and overlaps keep the max.
    double best = 0.0;
    bool covered = false;
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        const double ta = pts[i].timeMs, tb = pts[i + 1].timeMs;
        const double lo = std::min(ta, tb), hi = std::max(ta, tb);
        if (tMs < lo || tMs > hi) continue;
        const double f = (hi - lo > 1e-9) ? (tMs - ta) / (tb - ta) : 1.0;
        best = std::max(best, pts[i].value + (pts[i + 1].value - pts[i].value) * std::clamp(f, 0.0, 1.0));
        covered = true;
    }
    return covered ? std::clamp(best, 0.0, 2.0) : 0.0;
}

} // namespace utau::core
