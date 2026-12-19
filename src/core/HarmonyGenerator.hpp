// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#pragma once

// Harmony generator: detects the key and the chords under a melody and writes extra voices.
// C++ port of HarmGenEdit from UtauV (https://github.com/emeraldsingers/UtauV),
// MIT License, Copyright (c) 2014 StAkira and the OpenUtau / UtauV contributors.

#include "core/Models.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace utau::core::harmony {

struct KeyEstimate {
    int keyIndex = 0;   ///< Pitch class of the tonic, 0 = C
    bool minor = false;
    double score = 0.0;
    double confidence = 0.0; ///< Softmax share among all 24 keys
};

/// Krumhansl-Schmuckler key finding over (MIDI note, duration) pairs; best first.
std::vector<KeyEstimate> detectKeys(const std::vector<std::pair<int, int>>& toneDurations, int topN = 3);

struct Options {
    int numVoices = 2;                 ///< 1..8
    std::string style = "Pop";         ///< See styleNames()
    bool sustainedChoir = false;       ///< Long chord pads instead of following each note
    int windowSizeIndex = 1;           ///< Chord window: 0 = bar, 1 = two beats, 2 = one beat
    bool useManualKey = false;
    int manualKeyIndex = 0;
    bool manualMinor = false;
    bool blankLyrics = false;
    std::string lyricReplacement;      ///< Empty keeps the melody's lyrics (pads default to "a")
    bool avoidCrossing = true;
    bool rangesRelative = true;        ///< Ranges in semitones from the melody note
    bool useDefaultRanges = true;
    std::vector<std::pair<int, int>> voiceRanges;
    int densityMinDuration = 0;        ///< Skip melody notes shorter than this (ticks)
    int melismaNoteDuration = 0;       ///< Notes this short in a run count as a melisma...
    int melismaRunLen = 4;             ///< ...when the run is this long, and are skipped
    int humanizeTiming = 0;            ///< ± ticks
    int humanizeVelocity = 0;          ///< ± consonant velocity
    std::uint32_t seed = 0;
    double harmonyVolumeDb = -5.0;
    bool allowSus = true;
    bool allowSevenths = true;
    double chordConfidenceThreshold = 0.45;
    double strongBeatWeight = 1.0;
    double weakBeatWeight = 0.5;
    int beatsPerBar = 4;
    int beatUnit = 4;
};

struct Voice {
    std::string label;          ///< "Harmony 1", "Alto", ...
    std::vector<Note> notes;    ///< Note ids are left at 0: the caller assigns them
};

struct Result {
    int keyIndex = 0;
    bool minor = false;
    std::vector<Voice> voices;
};

std::vector<std::string> styleNames();

/// Builds harmony voices for `melody` (one layer's notes, rests included). When
/// `selectedIds` is non-empty only those notes get harmonies, but the whole melody
/// still decides the key and chords.
Result generate(const std::vector<Note>& melody, const std::vector<int>& selectedIds, const Options& options);

} // namespace utau::core::harmony
