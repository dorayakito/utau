#pragma once

#include "core/Models.hpp"

#include <string>
#include <array>
#include <vector>

namespace utau::core {

/// Parsed classic UTAU resampler flags (subset: g, B/BRE).
struct ParsedFlags {
    double gender = 0.0;     ///< g-50..+50 (formant/brightness tilt)
    double breathiness = 0.0;///< B0..100 (noise mix %)
};

ParsedFlags parseFlags(const std::string& globalFlags, const std::string& noteFlags);

/// Reads a numeric flag value (e.g. 'g' in "g-10B25") or returns `fallback`.
double getFlagValue(const std::string& flags, char key, double fallback = 0.0);

/// Sets or updates a numeric flag in a UTAU flag string (removes it if value == 0).
std::string setFlagValue(const std::string& flags, char key, int value);

/// Evaluates the instantaneous pitch in MIDI note units (fractional) at `timeSec`
/// within a sorted list of notes at `tempo` BPM.
double evaluatePitchAtTime(const std::vector<Note>& sortedNotes, size_t noteIndex,
                           double timeSec, double tempo, bool mode2);

/// Evaluates the classic UTAU volume envelope (0.0..2.0) at `localSec` within a note of duration `noteDurSec`.
/// One vertex of the classic UTAU volume envelope.
struct EnvelopePoint {
    double timeMs = 0.0; ///< From the start of the note's audio
    double value = 0.0;  ///< Gain (1.0 = 100%)
};

/// The 7 envelope vertices in UTAU / wavtool-yawu order:
/// start(0) · p1/v1 · p1+p2/v2 · p1+p2+p5/v5 · end-p4-p3/v3 · end-p4/v4 · end(0).
/// p1, p2 and p5 count from the start; p4 counts back from the end and p3 back from p4.
std::array<EnvelopePoint, 7> envelopePoints(const Envelope& env, double noteDurMs);

/// Envelope gain at `localSec`, identical to the wavtool's curve (piecewise linear,
/// taking the maximum where segments overlap).
double evaluateEnvelopeAtTime(const Envelope& env, double localSec, double noteDurSec);

/// Ensures a note has default Mode2 control points initialized from its previous neighbor.
void ensureDefaultMode2Points(Note& note, const Note* prevNote);

/// True when `prev` (the note just before `cur` in time) is close enough for an automatic Mode2
/// portamento into `cur`. Evaluation and the editor both use this, so they always agree.
bool isAutoPortamentoNeighbor(const Note& cur, const Note& prev, double tempo);

/// Time span (ms, relative to the note start) that the note's Mode2 curve and Mode1 pitch bend
/// occupy, including the portamento that starts before the note and control points past its end.
/// The piano roll draws the whole span so nothing outside the note is lost.
void pitchCurveExtentMs(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo,
                        bool mode2, double& minMs, double& maxMs);

} // namespace utau::core
