// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace utau::core {

struct WavData {
    int sampleRate = 44100;
    std::vector<float> samples; ///< Mono normalized [-1.0, 1.0]
};

/// Loads a PCM (8/16/24-bit) or IEEE float (32-bit) WAV file, mixing down to mono.
bool loadWavFile(const std::string& filePath, WavData& out, std::string* errorMsg = nullptr);

/// Writes a mono or stereo interleaved 16-bit PCM WAV file.
bool saveWavFile16(const std::string& filePath, int sampleRate, const std::vector<float>& samples,
                   std::string* errorMsg = nullptr, int channels = 1);

} // namespace utau::core
