// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#pragma once

// AutoPitch Curve: a neural model predicts a natural pitch deviation curve (PITD, cents)
// from the notes. Feature building and post-processing are a C++ port of AutoPitchEdit
// from UtauV (https://github.com/emeraldsingers/UtauV), MIT License, Copyright (c) 2014
// StAkira and the OpenUtau / UtauV contributors. The model itself is downloaded separately.

#include "core/Models.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace utau::core::autopitch {

struct Config {
    // data
    int dt = 2;
    float noteLenNorm = 480.f, noteLenClip = 4.f, noteLenScale = 4.f;
    float pitchCenter = 60.f, pitchScale = 24.f;
    int intervalClip = 24;
    float intervalScale = 24.f;
    float pitdClamp = 1200.f;
    int postNoteTailTicks = 24, postNoteTailMaxGapTicks = 96;
    float bpmScale = 120.f;
    int ticksPerBeat = 480;
    float noteDurSecClip = 2.f, noteDurSecScale = 1.f;
    // model
    int inChannels = 10;
    float modelDropout = 0.1f;
    bool styleConditioning = false;
    // infer
    int smoothWindow = 2;
    float rdpEpsilon = 12.f;
    int chunkSize = 2048, chunkOverlap = 128, padTicks = 10;
    float clampOutput = 1200.f;
    // top level
    bool alwaysRandomSeed = true;
    bool stochasticDropout = false;
    float dropoutP = -1.f;        ///< < 0: use modelDropout
    float featNoiseStd = 0.f, featNoiseStdTiny = 0.f;
    std::string lyricConditioning = "vocab"; ///< "vocab", "class" or "none"
    int selectionPadLeft = 100, selectionPadRight = 50;
    std::string style = "base";
    float styleStrength = 1.f;
    int classCount = 11;
    std::map<std::string, int> vocab;
};

/// Reads autopitch.onnx.config.json (and, if given, the vocab JSON). Modes the port does not
/// implement ("edge" variants) are refused with an error rather than guessed.
bool parseConfig(const std::string& configJson, const std::string& vocabJson, Config& out, std::string& error);

/// Runs one model window: features [1, channels, len], lyric/class ids [1, len] (empty when
/// unused). Fills `out` with 2*len values (base curve, then residual). False on failure.
using ChunkRunner = std::function<bool(const std::vector<float>& features, const std::vector<std::int64_t>& lyricIds,
                                       int channels, int len, std::vector<float>& out, std::string& error)>;

struct Curve {
    std::vector<int> ticks; ///< Absolute ticks, ascending
    std::vector<int> cents; ///< Pitch deviation from the note steps
};

/// Predicts the curve for `notes` (rests are ignored). With `selectedIds` non-empty only that
/// range (plus the configured padding) is produced.
bool predict(const std::vector<Note>& notes, const std::vector<int>& selectedIds, double bpm, const Config& cfg,
             const ChunkRunner& run, Curve& out, std::string& error);

/// How much of the predicted curve to keep, by where in the phrase it falls. 1.0 = as predicted.
struct Shape {
    double amount = 1.0;      ///< Scales everything
    double phraseStart = 1.0; ///< Rise into the first note after a silence
    double transitions = 1.0; ///< Dips and overshoots around a note change
    double sustain = 1.0;     ///< Movement in the middle of the notes
    double phraseEnd = 1.0;   ///< Fall of the last note before a silence
    double smoothMs = 0.0;    ///< Gaussian smoothing (standard deviation), 0 = off
    double limitCents = 0.0;  ///< Soft limit of the deviation, 0 = off
};

/// Applies `shape` to a predicted curve. Cheap enough to run on every move of a slider.
Curve shapeCurve(const Curve& curve, const std::vector<Note>& notes, double tempo, const Shape& shape);

/// Writes `curve` into the Mode1 PitchBend (5 ms samples) of every note it covers; a note keeps
/// the samples after its end up to the next note, so the release is not cut. Returns the
/// number of notes changed.
int applyToNotes(std::vector<Note>& notes, const Curve& curve, double tempo, const std::vector<int>& selectedIds);

// Exposed for tests.
std::string normalizePhoneme(const std::string& lyric);
int classifyPhoneme(const std::string& token);

} // namespace utau::core::autopitch
