// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Small DSP helpers shared by the synthesis paths (SynthEngine, Resampler).

#include <cmath>
#include <cstdint>

namespace utau::audio {

// MIDI note number -> frequency in Hz (A4 = note 69 = 440 Hz, equal temperament).
inline double midiToFreq(double noteNum) {
    return 440.0 * std::pow(2.0, (noteNum - 69.0) / 12.0);
}

// Deterministic LCG white-noise generator; returns a sample in [-1, 1).
inline float nextNoise(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return (static_cast<float>(state >> 8) / 8388608.0f) - 1.0f;
}

} // namespace utau::audio
