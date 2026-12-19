// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Internal pieces of the synthesis engine shared between SynthEngine.cpp (rendering),
// SynthSchedule.cpp (note timing) and SynthFallback.cpp (built-in vowel). Not a public API.
#include "audio/Resampler.hpp"
#include "audio/VoicebankCache.hpp"
#include "core/PitchCurve.hpp"
#include "core/Models.hpp"

#include <memory>
#include <string>
#include <vector>

namespace utau::audio::detail {

double ticksToSeconds(int ticks, double tempo);

/// Pitch offsets (cents, 5 ms steps) for the item of note `noteIndex`, from `startSec` for
/// `durationSec`: pitch bends, portamento into the next note and the note's own vibrato.
std::vector<int> buildPitchCurveCents(const std::vector<core::Note>& sortedNotes, size_t noteIndex,
                                      double startSec, double durationSec, double tempo, bool mode2);

/// Formant-synthesized vowel used when no voicebank sample is available for a note.
std::vector<float> synthFallbackVowel(const std::vector<core::Note>& sortedNotes, size_t noteIndex,
                                      double durationSec, double tempo, bool mode2,
                                      const core::ParsedFlags& flags, int sampleRate);

/// A "+" note sung as part of the item of the note it extends.
struct TiedPart {
    size_t origIdx = 0;
    double nominalStartSec = 0.0;
};

struct ScheduledNote {
    size_t origIdx = 0;
    std::vector<TiedPart> tied; ///< Notes that extend this one, in order; durSec covers them
    int endTick = 0;            ///< End of the last note covered
    std::string phoneme;        ///< Lyric being sung: what the next note's transition comes from
    double noteTempo = 120.0;
    double nominalStartSec = 0.0;
    double durSec = 0.0;
    double nominalEndSec = 0.0;
    double preutterSec = 0.0;
    double overlapSec = 0.0;
    double effOverlapSec = 0.0;
    double stpExtraMs = 0.0;
    double actualStartSec = 0.0;
    double actualEndSec = 0.0;
    bool hasNextOverlap = false;
    const core::OtoEntry* oto = nullptr;
    std::shared_ptr<const core::WavData> wav;
    bool isFallback = false;
    bool overlapExplicit = false; ///< VoiceOverlap set on the note (user-defined crossfade)
};

/// Pass 1 + 2 of rendering: resolves aliases, preutterance/overlap and the actual
/// start/end of every audible note. Shared by rendering and the UI's transition view.
std::vector<ScheduledNote> buildSchedule(const core::Project& project, const std::vector<core::Note>& sorted,
                                         VoicebankCache& cache, int startTick, double originSec, double minCrossfadeSec);

} // namespace utau::audio::detail
