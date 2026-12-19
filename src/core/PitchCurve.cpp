// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/PitchCurve.hpp"

#include "core/Vibrato.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>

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

namespace {

bool isRest(const Note& n) { return n.lyric.empty() || n.lyric == "R" || n.lyric == "r"; }

/// Use the same tolerance as the voicebank's adjacent-phoneme lookup. Rests in imported
/// tracks can be represented by a gap instead of an explicit "R" note.
bool areAdjacent(const Note& cur, const Note& prev, double tempo) {
    if (isRest(cur) || isRest(prev)) return false;
    const int64_t gap = static_cast<int64_t>(cur.startTick) - prev.startTick - prev.lengthTicks;
    return gap >= -20 && static_cast<double>(gap) <= 0.025 * kTicksPerBeat * std::max(20.0, tempo) / 60.0;
}

} // namespace

bool isAutoPortamentoNeighbor(const Note& cur, const Note& prev, double tempo) {
    return cur.portamentoMs > 1.0 && areAdjacent(cur, prev, tempo);
}

namespace {

constexpr double kBendStepMs = 5.0;

double noteStartMs(const Note& n, double tempo) {
    // Match the scheduler: a local override changes duration, not the preceding timeline.
    return ticksToSec(n.startTick, tempo) * 1000.0;
}

/// Evaluate a Mode2 curve in chronological order. The first segment starts at PBS.
double mode2OffsetAt(const std::vector<Note>& notes, size_t idx, double localMs, double tempo,
                     size_t& i, double& startMs) {
    const Note& note = notes[idx];
    const auto& points = note.pitchPoints;
    if (points.empty()) {
        if (idx == 0 || !isAutoPortamentoNeighbor(note, notes[idx - 1], tempo)) return 0.0;
        // Same centred S-curve as ensureDefaultMode2Points.
        const double start = notes[idx - 1].noteNum - note.noteNum;
        const double u = (localMs + 0.5 * note.portamentoMs) / note.portamentoMs;
        return start - start * interpSegment(u, PitchCurveType::S);
    }
    double value = i == 0 ? note.pbsPitchSemis : points[i - 1].pitchOffsetSemis;
    while (i < points.size()) {
        const auto& pt = points[i];
        const double endMs = startMs + std::max(0.01, pt.widthMs);
        if (localMs <= startMs) break;
        if (localMs <= endMs) {
            const double u = (localMs - startMs) / (endMs - startMs);
            return value + (pt.pitchOffsetSemis - value) * interpSegment(u, pt.curveType);
        }
        startMs = endMs;
        value = pt.pitchOffsetSemis;
        ++i;
    }
    return value;
}

double mode2OffsetAt(const std::vector<Note>& notes, size_t idx, double localMs, double tempo) {
    size_t i = 0;
    double startMs = notes[idx].pbsTimeMs;
    return mode2OffsetAt(notes, idx, localMs, tempo, i, startMs);
}

/// Mode1 freehand bend (cents) at `localMs`: 5 ms per sample from pbStartMs, zero outside. The
/// first sample also covers the 5 ms before it: a start rounded when the project was saved would
/// otherwise leave a spike to zero at the takeover.
double bendAt(const Note& note, double localMs) {
    const double relMs = localMs - note.pbStartMs;
    if (note.pitchBend.empty() || !(relMs >= -kBendStepMs && relMs < note.pitchBend.size() * kBendStepMs)) return 0.0;
    const double idxD = std::max(0.0, relMs / kBendStepMs);
    const size_t i0 = static_cast<size_t>(idxD);
    if (i0 >= note.pitchBend.size()) return 0.0;
    const size_t i1 = std::min(note.pitchBend.size() - 1, i0 + 1);
    const double frac = idxD - static_cast<double>(i0);
    return note.pitchBend[i0] * (1.0 - frac) + note.pitchBend[i1] * frac;
}

/// Local time (ms, <= 0) at which the note takes the pitch over from the one before it.
double takeoverMs(const std::vector<Note>& notes, size_t idx, double tempo) {
    // Only the first point matters here, even on a dense hand-drawn curve.
    const Note& n = notes[idx];
    double first = n.pitchBend.empty() ? 0.0 : std::min(0.0, n.pbStartMs);
    if (!n.pitchPoints.empty()) return std::min(first, n.pbsTimeMs);
    if (idx > 0 && isAutoPortamentoNeighbor(n, notes[idx - 1], tempo))
        first = std::min(first, -0.5 * n.portamentoMs);
    return first;
}

/// How long the note takes to absorb what the previous note's pitch was doing at the takeover.
double joinLengthMs(const Note& note) {
    // A short explicit segment must still hit its first control point exactly.
    if (!note.pitchPoints.empty()) return std::clamp(note.pitchPoints.front().widthMs, 0.01, 200.0);
    return std::clamp(note.portamentoMs, 20.0, 200.0);
}

struct Join {
    double bendCents = 0.0;    ///< From the previous note's bend and control points
    double vibratoCents = 0.0; ///< From the previous note's vibrato
};

double joinGain(const Note& note, double elapsedMs) {
    const double length = joinLengthMs(note);
    if (elapsedMs >= length) return 0.0;
    return 1.0 - interpSegment(elapsedMs / length, PitchCurveType::S);
}

/// Keeps the line unbroken at the takeover. The Mode2 curve only links the two note numbers, so
/// whatever else the previous note was doing there (bend, control points, vibrato) is carried
/// into this note and fades out along its first glide.
Join joinAt(const std::vector<Note>& notes, size_t idx, double localMs, double tempo) {
    Join out;
    // Very short notes can chain thousands of overlapping portamentos. Accumulate their
    // contributions with the product of the intervening fades in constant stack space.
    double weight = 1.0;
    for (; arePitchNeighbors(notes, idx, tempo); --idx) {
        const Note& note = notes[idx];
        const Note& prev = notes[idx - 1];
        const double t0 = takeoverMs(notes, idx, tempo);
        weight *= joinGain(note, localMs - t0);
        if (weight == 0.0) break;
        // A PBS explicitly moved off the previous note is a deliberate jump.
        const double startPitch = note.noteNum + mode2OffsetAt(notes, idx, t0, tempo);
        if (std::abs(startPitch - prev.noteNum) >= 0.01) break;

        const double absMs = noteStartMs(note, tempo) + t0;
        localMs = absMs - noteStartMs(prev, tempo);
        out.bendCents += weight * (bendAt(prev, localMs) - bendAt(note, t0) +
                                   mode2OffsetAt(notes, idx - 1, localMs, tempo) * 100.0);
        out.vibratoCents += weight * vibratoCentsAtTime(prev, absMs / 1000.0, tempo);
    }
    return out;
}

} // namespace

bool arePitchNeighbors(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo) {
    return noteIndex > 0 && noteIndex < sortedNotes.size() &&
           areAdjacent(sortedNotes[noteIndex], sortedNotes[noteIndex - 1], tempo);
}

bool isContinuationLyric(const std::string& lyric) {
    return lyric == "+" || lyric == "-" || lyric == "+~" || lyric == "+*";
}

bool isTiedToPrevious(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo) {
    return arePitchNeighbors(sortedNotes, noteIndex, tempo) && isContinuationLyric(sortedNotes[noteIndex].lyric);
}

void snapMode2Starts(std::vector<Note>& sortedNotes, double tempo, size_t first, size_t count) {
    for (size_t i = first; i < sortedNotes.size() && i - first < count; ++i) {
        Note& note = sortedNotes[i];
        if (note.pitchPoints.empty() || std::abs(note.pbsPitchSemis) > 1e-6) continue;
        if (arePitchNeighbors(sortedNotes, i, tempo)) {
            note.pbsPitchSemis = static_cast<double>(sortedNotes[i - 1].noteNum - note.noteNum);
        }
    }
}

double evaluatePitchAtTime(const std::vector<Note>& sortedNotes, size_t noteIndex,
                           double timeSec, double tempo, bool mode2) {
    if (noteIndex >= sortedNotes.size()) return 60.0;
    const Note& note = sortedNotes[noteIndex];
    const double localMs = timeSec * 1000.0 - noteStartMs(note, tempo);
    double pitch = note.noteNum + bendAt(note, localMs) / 100.0;
    if (mode2) {
        const Join join = joinAt(sortedNotes, noteIndex, localMs, tempo);
        pitch += mode2OffsetAt(sortedNotes, noteIndex, localMs, tempo) +
                 (join.bendCents + join.vibratoCents) / 100.0;
    }
    return pitch;
}

double pitchLineAtTime(const std::vector<Note>& sortedNotes, size_t noteIndex,
                       double timeSec, double tempo, bool mode2) {
    return PitchCursor(sortedNotes, noteIndex, tempo, mode2).at(timeSec);
}

double PitchCursor::at(double timeSec) {
    if (m_source >= m_notes.size() || !std::isfinite(timeSec)) return 60.0;
    if (timeSec < m_lastSec || timeSec >= m_nextSec) {
        const auto takesOverAt = [&](size_t i) {
            const double offset = m_mode2 ? takeoverMs(m_notes, i, m_tempo) : 0.0;
            return (noteStartMs(m_notes[i], m_tempo) + offset) / 1000.0;
        };
        if (timeSec < m_lastSec) {
            m_owner = m_source;
            // A preutterance can start several notes before the source.
            while (m_mode2 && arePitchNeighbors(m_notes, m_owner, m_tempo) &&
                   timeSec < takesOverAt(m_owner)) --m_owner;
        }
        // Step forward through the phrase only once, including long chains of "+" notes.
        m_nextSec = std::numeric_limits<double>::infinity();
        while (m_mode2 ? arePitchNeighbors(m_notes, m_owner + 1, m_tempo)
                       : isTiedToPrevious(m_notes, m_owner + 1, m_tempo)) {
            m_nextSec = takesOverAt(m_owner + 1);
            if (timeSec < m_nextSec) break;
            ++m_owner;
            m_nextSec = std::numeric_limits<double>::infinity();
        }
        const Note& note = m_notes[m_owner];
        m_startMs = noteStartMs(note, m_tempo);
        m_point = 0;
        m_segmentMs = note.pbsTimeMs;
        m_carryCents = 0.0;
        if (m_mode2) {
            m_takeoverMs = takeoverMs(m_notes, m_owner, m_tempo);
            if (timeSec * 1000.0 - m_startMs < m_takeoverMs + joinLengthMs(note)) {
                const Join join = joinAt(m_notes, m_owner, m_takeoverMs, m_tempo);
                m_carryCents = join.bendCents + join.vibratoCents;
            }
        }
    }
    m_lastSec = timeSec;
    const Note& note = m_notes[m_owner];
    const double localMs = timeSec * 1000.0 - m_startMs;
    double pitch = note.noteNum + bendAt(note, localMs) / 100.0;
    if (m_mode2) {
        pitch += mode2OffsetAt(m_notes, m_owner, localMs, m_tempo, m_point, m_segmentMs) +
                 m_carryCents * joinGain(note, localMs - m_takeoverMs) / 100.0;
    }
    return pitch + vibratoCentsAtTime(note, timeSec, m_tempo) / 100.0;
}

double effectiveBendCents(const std::vector<Note>& sortedNotes, size_t noteIndex,
                          double localMs, double tempo, bool mode2) {
    if (noteIndex >= sortedNotes.size()) return 0.0;
    return bendAt(sortedNotes[noteIndex], localMs) +
           (mode2 ? joinAt(sortedNotes, noteIndex, localMs, tempo).bendCents : 0.0);
}

void pitchSpanMs(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo,
                 bool mode2, double& minMs, double& maxMs) {
    pitchCurveExtentMs(sortedNotes, noteIndex, tempo, mode2, minMs, maxMs);
    if (mode2 && arePitchNeighbors(sortedNotes, noteIndex + 1, tempo)) {
        maxMs = noteStartMs(sortedNotes[noteIndex + 1], tempo) + takeoverMs(sortedNotes, noteIndex + 1, tempo) -
                noteStartMs(sortedNotes[noteIndex], tempo);
    }
}

namespace {

double sampleMs(const Note& note, size_t i) { return note.pbStartMs + kBendStepMs * static_cast<double>(i); }

/// Index of the bend sample nearest to `localMs`, growing the bend with zeros to hold it.
size_t ensureSample(Note& note, double localMs) {
    auto& pb = note.pitchBend;
    if (pb.empty()) note.pbStartMs = localMs;
    if (localMs < note.pbStartMs - 0.5 * kBendStepMs) {
        const double add = std::ceil((note.pbStartMs - localMs) / kBendStepMs - 1e-6);
        pb.insert(pb.begin(), static_cast<size_t>(add), 0.0);
        note.pbStartMs -= add * kBendStepMs;
    }
    const size_t i = static_cast<size_t>(std::max(0.0, std::round((localMs - note.pbStartMs) / kBendStepMs)));
    if (pb.size() <= i) pb.resize(i + 1, 0.0);
    return i;
}

/// Turns the bend carried over from the previous note into this note's own samples, without
/// changing the line, so that samples written next land exactly where they are drawn.
void bakeJoin(std::vector<Note>& notes, size_t idx, double tempo) {
    if (!arePitchNeighbors(notes, idx, tempo)) return;
    Note& note = notes[idx];
    const double t0 = takeoverMs(notes, idx, tempo);
    const bool covered = !note.pitchBend.empty() && note.pbStartMs <= t0 + 1e-3;
    if (covered && std::abs(joinAt(notes, idx, t0, tempo).bendCents) < 0.05) return;

    const double oldEndMs = note.pitchBend.empty() ? t0 : sampleMs(note, note.pitchBend.size() - 1);
    const double endMs = std::max(oldEndMs, t0 + joinLengthMs(note));
    std::vector<double> baked(static_cast<size_t>(std::ceil((endMs - t0) / kBendStepMs - 1e-6)) + 1);
    for (size_t i = 0; i < baked.size(); ++i) {
        const double ms = t0 + kBendStepMs * static_cast<double>(i);
        baked[i] = bendAt(note, ms) + joinAt(notes, idx, ms, tempo).bendCents;
    }
    note.pbStartMs = t0;
    note.pitchBend = std::move(baked);
}

/// Adds a step of `cents` to the samples on one side of sample `from` (excluded), fading it out
/// over `lengthMs`.
void fadeStep(Note& note, size_t from, int dir, double cents, double lengthMs) {
    const size_t count = static_cast<size_t>(lengthMs / kBendStepMs);
    for (size_t k = 1; k < count; ++k) {
        if (dir < 0 && k > from) return;
        const size_t i = dir < 0 ? from - k : from + k;
        if (i >= note.pitchBend.size()) note.pitchBend.resize(i + 1, 0.0);
        note.pitchBend[i] += cents * (1.0 - interpSegment(static_cast<double>(k) / static_cast<double>(count),
                                                          PitchCurveType::S));
    }
}

} // namespace

void PitchStroke::draw(std::vector<Note>& notes, double ms0, double v0, double ms1, double v1,
                       double tempo, bool mode2, Value kind) {
    if (ms0 > ms1) {
        std::swap(ms0, ms1);
        std::swap(v0, v1);
    }
    const auto valueAt = [&](double ms) {
        const double t = ms1 - ms0 > 1e-9 ? std::clamp((ms - ms0) / (ms1 - ms0), 0.0, 1.0) : 1.0;
        return v0 + (v1 - v0) * t;
    };
    const auto writeSample = [&](size_t idx, size_t i, bool track = true) {
        Note& n = notes[idx];
        const double localMs = sampleMs(n, i);
        const double absMs = noteStartMs(n, tempo) + localMs;
        double cents = valueAt(absMs);
        if (kind == Value::MidiPitch) {
            cents = (cents - n.noteNum - (mode2 ? mode2OffsetAt(notes, idx, localMs, tempo) : 0.0)) * 100.0;
        }
        n.pitchBend[i] = std::clamp(cents, -2400.0, 2400.0);
        if (!track) return;
        // Two notes can hold a sample at the very instant one takes over from the other: the
        // stroke then starts in the earlier note and ends in the later one.
        const auto before = [](double msA, int tickA, double msB, int tickB) {
            return std::abs(msA - msB) > 1e-6 ? msA < msB : tickA < tickB;
        };
        if (!m_any || before(absMs, n.startTick, m_firstMs, m_firstTick)) {
            m_firstMs = absMs; m_firstTick = n.startTick; m_firstId = n.id;
        }
        if (!m_any || before(m_lastMs, m_lastTick, absMs, n.startTick)) {
            m_lastMs = absMs; m_lastTick = n.startTick; m_lastId = n.id;
        }
        m_any = true;
    };

    // Each note owns the time from its takeover up to the next one's. A rest before a phrase
    // belongs to the note after it, and whatever follows the last note belongs to that note.
    std::vector<size_t> order;
    for (size_t i = 0; i < notes.size(); ++i) {
        if (!isRest(notes[i])) order.push_back(i);
    }
    std::vector<double> begins(order.size());
    double prevEndMs = -std::numeric_limits<double>::infinity();
    for (size_t k = 0; k < order.size(); ++k) {
        const Note& n = notes[order[k]];
        const double startMs = noteStartMs(n, tempo);
        const double ownMs = startMs + (mode2 ? takeoverMs(notes, order[k], tempo) : 0.0);
        begins[k] = arePitchNeighbors(notes, order[k], tempo) ? ownMs : std::min(ownMs, prevEndMs);
        if (k > 0) begins[k] = std::max(begins[k], begins[k - 1]);
        prevEndMs = std::max(prevEndMs, startMs + ticksToSec(n.lengthTicks, n.tempoOverride.value_or(tempo)) * 1000.0);
    }

    const auto endOf = [&](size_t k) {
        return k + 1 < order.size() ? begins[k + 1] : std::numeric_limits<double>::infinity();
    };
    const auto touches = [&](size_t k) { return ms1 >= begins[k] && ms0 < endOf(k) && begins[k] < endOf(k); };

    // Settle every note involved before writing to any: a sample written near the end of one note
    // must not be taken for something the next one still has to absorb.
    for (size_t k = 0; mode2 && k < order.size(); ++k) {
        if (!touches(k)) continue;
        if (arePitchNeighbors(notes, order[k], tempo)) bakeJoin(notes, order[k] - 1, tempo);
        bakeJoin(notes, order[k], tempo);
    }

    for (size_t k = 0; k < order.size(); ++k) {
        if (!touches(k)) continue;
        const size_t idx = order[k];
        const double begin = begins[k];
        const double end = endOf(k);
        Note& n = notes[idx];
        const double startMs = noteStartMs(n, tempo);
        const double lo = std::max(ms0, begin) - startMs;
        const double hi = std::min(ms1, end) - startMs;
        const bool joined = mode2 && arePitchNeighbors(notes, idx, tempo);

        bool reachesTakeover = ms0 <= begin;
        ensureSample(n, lo);
        const double firstD = std::max(0.0, std::ceil((lo - n.pbStartMs) / kBendStepMs - 1e-6));
        const double lastD = std::floor((hi - n.pbStartMs) / kBendStepMs + 1e-6);
        if (lastD < firstD) {
            const size_t i = ensureSample(n, 0.5 * (lo + hi)); // shorter than one sample
            reachesTakeover = reachesTakeover || startMs + sampleMs(n, i) <= begin + 1e-6;
            writeSample(idx, i);
        } else {
            ensureSample(n, sampleMs(n, static_cast<size_t>(lastD)));
            for (size_t i = static_cast<size_t>(firstD); i <= static_cast<size_t>(lastD); ++i) writeSample(idx, i);
        }

        // Reaching the takeover: the previous note must arrive at the same pitch, so the two
        // samples around that instant are written too, even where its 5 ms grid misses the stroke.
        if (joined && reachesTakeover) {
            Note& prev = notes[idx - 1];
            const double at = begin - noteStartMs(prev, tempo);
            ensureSample(prev, at);
            const size_t g0 = static_cast<size_t>(std::max(0.0, std::floor((at - prev.pbStartMs) / kBendStepMs + 1e-6)));
            ensureSample(prev, sampleMs(prev, g0 + 1));
            writeSample(idx - 1, g0);
            writeSample(idx - 1, g0 + 1, false); // past the takeover: never heard as such
        }
    }
}

void PitchStroke::finish(std::vector<Note>& notes, double tempo, bool mode2) {
    constexpr double kBlendMs = 60.0;
    if (!m_any) return;
    m_any = false;
    if (!mode2) return;
    const auto indexOf = [&](int id) {
        size_t i = 0;
        while (i < notes.size() && notes[i].id != id) ++i;
        return i;
    };
    const auto sampleAt = [&](const Note& n, double absMs) {
        return static_cast<size_t>(std::max(0.0, std::round((absMs - noteStartMs(n, tempo) - n.pbStartMs) / kBendStepMs)));
    };
    // Only ends near a junction are blended; elsewhere the stroke stays exactly as drawn.
    const auto takeoverAbs = [&](size_t i) { return noteStartMs(notes[i], tempo) + takeoverMs(notes, i, tempo); };
    const auto nearJunction = [&](size_t i, double absMs) {
        return (arePitchNeighbors(notes, i, tempo) && absMs <= takeoverAbs(i) + joinLengthMs(notes[i])) ||
               (arePitchNeighbors(notes, i + 1, tempo) && absMs >= takeoverAbs(i + 1) - kBlendMs);
    };

    if (const size_t last = indexOf(m_lastId); last < notes.size() && nearJunction(last, m_lastMs)) {
        Note& n = notes[last];
        const size_t i = sampleAt(n, m_lastMs);
        if (i < n.pitchBend.size()) {
            const double after = i + 1 < n.pitchBend.size() ? n.pitchBend[i + 1] : 0.0;
            fadeStep(n, i, 1, n.pitchBend[i] - after, kBlendMs);
        }
    }
    if (const size_t first = indexOf(m_firstId); first < notes.size() && nearJunction(first, m_firstMs)) {
        Note& n = notes[first];
        const double t0 = takeoverMs(notes, first, tempo);
        const double firstMs = m_firstMs - noteStartMs(n, tempo);
        ensureSample(n, std::min(firstMs, std::max(t0 + kBendStepMs, firstMs - kBlendMs)));
        const size_t i = sampleAt(n, m_firstMs);
        const bool joined = arePitchNeighbors(notes, first, tempo);
        if (i < n.pitchBend.size() && (i > 0 || joined)) {
            const double step = i > 0 ? n.pitchBend[i] - n.pitchBend[i - 1]
                                      : -joinAt(notes, first, t0, tempo).bendCents;
            if (joined && firstMs - t0 < kBlendMs) {
                // The blend reaches the previous note: shift the head of this one by its share of
                // the step, and lead the previous note to the same pitch.
                bakeJoin(notes, first - 1, tempo);
                Note& prev = notes[first - 1];
                const double at = m_firstMs - firstMs + t0 - noteStartMs(prev, tempo);
                const double prevT0 = takeoverMs(notes, first - 1, tempo);
                ensureSample(prev, std::min(at, std::max(prevT0 + kBendStepMs, at - kBlendMs)));
                const size_t g = ensureSample(prev, at + kBendStepMs);
                const double span = firstMs - t0 + kBlendMs;
                const auto fade = [&](double backMs) {
                    return 1.0 - interpSegment(std::max(0.0, backMs) / span, PitchCurveType::S);
                };
                for (size_t k = 0; k < i; ++k) n.pitchBend[k] += step * fade(firstMs - sampleMs(n, k));
                for (size_t k = 0; k <= g; ++k) {
                    prev.pitchBend[k] += step * fade(m_firstMs - noteStartMs(prev, tempo) - sampleMs(prev, k));
                }
            } else {
                fadeStep(n, i, -1, step, kBlendMs);
            }
        }
    }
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
        maxMs = std::max(maxMs, note.pbStartMs + 5.0 * static_cast<double>(note.pitchBend.size() - 1)); // last sample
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
