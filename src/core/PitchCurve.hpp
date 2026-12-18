#pragma once

#include "core/Models.hpp"

#include <string>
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
double evaluateEnvelopeAtTime(const Envelope& env, double localSec, double noteDurSec);

/// Ensures a note has default Mode2 control points initialized from its previous neighbor.
void ensureDefaultMode2Points(Note& note, const Note* prevNote);

} // namespace utau::core
