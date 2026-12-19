// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The classic UTAU envelope buttons: ACPT, P2P3, P1P4 and OPT, as edits on a list of notes.
#include "audio/SynthEngine.hpp"
#include "core/Models.hpp"

#include <unordered_set>
#include <vector>

namespace utau::audio {

/// Which envelope points hold the top corners of a crossfade. Both give the same shape and sound.
enum class CrossfadePoints {
    P2P3, ///< p1 and p4 stay at the very ends, at zero
    P1P4  ///< p2 and p3 sit on top of p1 and p4
};

// `selected` limits each edit to those note ids (empty = every note). `timings` come from
// SynthEngine::computeNoteTimings for the same notes. All return how many places were changed.

/// P2P3 / P1P4: shapes both envelopes of each transition over the crossfade really rendered.
int shapeCrossfades(std::vector<core::Note>& notes, const std::vector<NoteTiming>& timings,
                    CrossfadePoints points, const std::unordered_set<int>& selected = {});

/// ACPT: writes into each note the preutterance, overlap and STP it is being rendered with, so
/// they can be seen and edited, and no longer follow the voicebank. The sound does not change.
int applyAutoParameters(std::vector<core::Note>& notes, const std::vector<NoteTiming>& timings,
                        const std::unordered_set<int>& selected = {});

/// Drops those three values, so that they are again worked out from the voicebank (RESET).
int clearTimingParameters(std::vector<core::Note>& notes, const std::unordered_set<int>& selected = {});

/// How long the crossfade into each note lasts.
enum class CrossfadeLength {
    Automatic, ///< From the voicebank (oto.ini)
    Balanced,  ///< OPT: in proportion to the two notes, within what the sample allows
    Fixed,     ///< `value` ms
    Change,    ///< `value` ms longer (or shorter, if negative) than now
    Percent    ///< `value` % of the shorter of the two notes
};
/// For Balanced, `timings` must be the automatic ones. `selected` holds the notes faded into.
int setCrossfadeLengths(std::vector<core::Note>& notes, const std::vector<NoteTiming>& timings,
                        CrossfadeLength mode, double value = 0.0, const std::unordered_set<int>& selected = {});

/// Volume shapes for the body of a note. The crossfades at both ends keep their lengths.
enum class EnvelopePreset { Flat, SoftAttack, SoftEnding, Crescendo, Decrescendo, Accent };
int applyEnvelopePreset(std::vector<core::Note>& notes, EnvelopePreset preset, double tempo,
                        const std::unordered_set<int>& selected);

} // namespace utau::audio
