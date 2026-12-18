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

bool isAutoPortamentoNeighbor(const Note& cur, const Note& prev, double tempo) {
    if (cur.portamentoMs <= 1.0) return false;
    if (prev.lyric == "R" || prev.lyric == "r") return false;
    const double noteTempo = cur.tempoOverride.value_or(tempo);
    const double gapSec = ticksToSec(cur.startTick, noteTempo) -
                          ticksToSec(prev.startTick + prev.lengthTicks, noteTempo);
    return gapSec >= -0.05 && gapSec <= 0.12;
}

namespace {

/// The portamento a note gets when it has no explicit points: the pitch glides from the previous
/// note over `portamentoMs`, centred on the note start (half before, half after).
struct PortamentoDefault {
    double startMs;
    double startSemis;
    PitchControlPoint point;
};

PortamentoDefault defaultPortamento(int prevNoteNum, int noteNum, double portamentoMs) {
    return PortamentoDefault{
        -portamentoMs * 0.5,
        static_cast<double>(prevNoteNum - noteNum),
        PitchControlPoint{portamentoMs, 0.0, PitchCurveType::S}};
}

/// Pitch offset (semitones) of an explicit Mode2 curve at `localMs`. The curve starts at
/// (startMs, startSemis) and each point is a segment of `widthMs` ending at its offset. Before
/// the start the pitch is the start offset, after the last point it holds the last offset.
double explicitOffsetAt(double localMs, double startMs, double startSemis,
                        const PitchControlPoint* pts, size_t count) {
    double curT = startMs;
    double curP = startSemis;
    if (localMs <= curT) return curP;
    for (size_t i = 0; i < count; ++i) {
        const double nextT = curT + std::max(0.01, pts[i].widthMs);
        const double nextP = pts[i].pitchOffsetSemis;
        if (localMs <= nextT) {
            const double frac = (localMs - curT) / (nextT - curT);
            return curP + (nextP - curP) * interpSegment(frac, pts[i].curveType);
        }
        curT = nextT;
        curP = nextP;
    }
    return curP;
}

} // namespace

double evaluatePitchAtTime(const std::vector<Note>& sortedNotes, size_t noteIndex,
                           double timeSec, double tempo, bool mode2) {
    if (noteIndex >= sortedNotes.size()) return 60.0;
    const Note& note = sortedNotes[noteIndex];
    const double noteTempo = note.tempoOverride.value_or(tempo);
    const double noteStartSec = ticksToSec(note.startTick, noteTempo);
    const double noteDurSec = std::max(0.01, ticksToSec(note.lengthTicks, noteTempo));
    const double localSec = timeSec - noteStartSec;
    const double localMs = localSec * 1000.0;
    (void)noteDurSec;

    double pitch = static_cast<double>(note.noteNum);

    if (mode2) {
        if (!note.pitchPoints.empty()) {
            // Explicit Mode2 control points (PBS, PBW, PBY, PBM)
            pitch += explicitOffsetAt(localMs, note.pbsTimeMs, note.pbsPitchSemis,
                                      note.pitchPoints.data(), note.pitchPoints.size());
        } else if (noteIndex > 0 && isAutoPortamentoNeighbor(note, sortedNotes[noteIndex - 1], tempo)) {
            // Automatic portamento: the same curve the editor would write as explicit points.
            const PortamentoDefault d = defaultPortamento(sortedNotes[noteIndex - 1].noteNum,
                                                          note.noteNum, note.portamentoMs);
            pitch += explicitOffsetAt(localMs, d.startMs, d.startSemis, &d.point, 1);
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

    return pitch;
}

void pitchCurveExtentMs(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo,
                        bool mode2, double& minMs, double& maxMs) {
    minMs = 0.0;
    maxMs = 0.0;
    if (noteIndex >= sortedNotes.size()) return;
    const Note& note = sortedNotes[noteIndex];
    const double noteTempo = note.tempoOverride.value_or(tempo);
    maxMs = ticksToSec(note.lengthTicks, noteTempo) * 1000.0;

    if (mode2) {
        if (!note.pitchPoints.empty()) {
            double t = note.pbsTimeMs;
            minMs = std::min(minMs, t);
            for (const auto& pt : note.pitchPoints) {
                t += std::max(0.01, pt.widthMs);
            }
            maxMs = std::max(maxMs, t);
        } else if (noteIndex > 0 && isAutoPortamentoNeighbor(note, sortedNotes[noteIndex - 1], tempo)) {
            const double half = note.portamentoMs * 0.5;
            minMs = std::min(minMs, -half);
            maxMs = std::max(maxMs, half);
        }
    }
    if (!note.pitchBend.empty()) {
        minMs = std::min(minMs, note.pbStartMs);
        maxMs = std::max(maxMs, note.pbStartMs + 5.0 * static_cast<double>(note.pitchBend.size()));
    }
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
