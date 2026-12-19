// SPDX-License-Identifier: GPL-3.0-only
// Modified in 2026 for UTAU-RT: in-memory port, see NOTICE.md.
// macres, in memory. Copyright (C) 2017-2021 titinko; from tn_fnds and WORLD 0.0.4 (M. Morise).
// GPL-3.0; see LICENSE.
#pragma once

#include <functional>
#include <span>
#include <vector>

namespace utau::classic::macres {

enum class F0Source { Pyin, Dio, Given, Constant };

/// The part of a recording one oto entry uses, with 100 ms on each side. Immutable: share freely.
struct Analysis {
    struct Pulse {
        int start = 0;  ///< First sample of its two periods, from `firstSample`; may be negative
        int length = 0; ///< 0 = silent
    };
    int sampleRate = 44100;
    int fftLength = 2048;
    size_t firstSample = 0; ///< The region analyzed, in samples of the recording
    size_t sampleCount = 0;
    double offsetMs = 0.0;  ///< Within the region
    double cutoffMs = 0.0;  ///< From the end of the region
    std::vector<double> f0; ///< One value per 2 ms frame; 0 = unvoiced
    std::vector<Pulse> pulses;
    std::vector<int> framePulse; ///< Pulse closest to each frame
    double averageF0 = 0.0;
};

struct AnalysisOptions {
    double offsetMs = 0.0;
    double cutoffMs = 0.0; ///< From the end, or from the offset when negative
    F0Source f0Source = F0Source::Pyin;
    double constantF0 = 0.0;                 ///< For Constant; 0 = everything unvoiced
    std::function<double(double)> givenF0;   ///< For Given: F0 by recording time in ms, 0 = unvoiced
};

struct Options {
    double consonantMs = 0.0;
    double durationMs = 500.0;
    double velocity = 100.0;
    double targetHz = 440.0;
    double gender = 0.0;     ///< g, -100..100
    double breath = 50.0;    ///< B, 0..100; only above 50 does it add noise
    double consonantGain = 0.0; ///< b, 0..100
    double pitchVolume = 0.0;   ///< A, 0..100
    double strength = 0.0;      ///< O, -100..100
    bool stretch = false;       ///< e: stretch the vowel instead of looping it
    double tailMs = 50.0;       ///< Rendered past the end and cut off
    std::function<double(double)> pitchCents; ///< By output ms; may be empty
    std::function<double(double)> modulation; ///< By output ms, 0..100; empty = 100
};

/// The recording must be at 8 to 48 kHz.
Analysis analyze(std::span<const float> x, int sampleRate, const AnalysisOptions& o);

/// `x` is the recording `a` was made from. Empty when there is nothing to render.
std::vector<double> render(const Analysis& a, std::span<const float> x, const Options& o);

} // namespace utau::classic::macres
