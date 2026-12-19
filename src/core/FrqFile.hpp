// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/WavFile.hpp"

#include <string>
#include <vector>

namespace utau::core {

/// Classic UTAU .frq frequency table (FREQ0003 format, 256 samples per frame).
struct FrqData {
    int samplesPerFrq = 256;
    double averageF0 = 220.0;
    std::vector<double> f0;  ///< Per-frame fundamental frequency (Hz), 0 if unvoiced
    std::vector<double> amp; ///< Per-frame RMS amplitude
};

/// Loads a classic UTAU .frq file from disk.
bool loadFrqFile(const std::string& filePath, FrqData& out);

/// Saves a classic UTAU .frq file (FREQ0003) to disk.
bool saveFrqFile(const std::string& filePath, const FrqData& data);

/// Computes an FrqData table from a WavData buffer using normalized autocorrelation.
FrqData generateFrq(const WavData& wav, int samplesPerFrq = 256);

/// Returns the expected .frq path for a given .wav path (e.g. "a.wav" -> "a_wav.frq").
std::string frqPathForWav(const std::string& wavPath);

} // namespace utau::core
