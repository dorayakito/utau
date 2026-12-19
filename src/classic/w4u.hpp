// SPDX-License-Identifier: GPL-3.0-only
// Modified in 2026 for UTAU-RT: in-memory port, see NOTICE.md.
// world4utau, in memory. Copyright (C) 2011 Ameya; WORLD 0.0.4 (C) M. Morise. GPL-3.0; see LICENSE.
#pragma once

#include <functional>
#include <span>
#include <vector>

namespace utau::classic::w4u {

/// What has to be known about a whole recording before rendering from it. Immutable: share freely.
struct Analysis {
    int sampleRate = 44100;
    int fftLength = 2048;
    std::vector<double> f0;     ///< One value per 5.8 ms frame; 0 = unvoiced
    std::vector<double> pulses; ///< Seconds
    double averageF0 = 0.0;
};

struct Options {
    double offsetMs = 0.0;
    double consonantMs = 0.0;
    double cutoffMs = 0.0; ///< From the end, or from the offset when negative
    double durationMs = 500.0;
    double velocity = 100.0;
    double targetHz = 440.0;
    double gender = 0.0;         ///< g flag, -100..100
    double peakCompressor = 86.0; ///< P flag, 0..100
    /// Rendered past the end and cut off: the original stops placing pulses shortly before the end.
    double tailMs = 50.0;
    std::function<double(double)> pitchCents; ///< By output ms; may be empty
    std::function<double(double)> modulation; ///< By output ms, 0..100; empty = 100
};

/// The recording must be at 8 to 48 kHz.
Analysis analyze(std::span<const float> x, int sampleRate);

/// `x` is the recording `a` was made from. Empty when there is nothing to render.
std::vector<double> render(const Analysis& a, std::span<const float> x, const Options& o);

} // namespace utau::classic::w4u
