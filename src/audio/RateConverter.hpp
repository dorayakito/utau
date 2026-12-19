// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace utau::audio {

/// Band-limited sample rate conversion (r8brain-free-src). The result has `outLength` samples;
/// 0 = the length that keeps the duration. Thread-safe.
std::vector<float> convertRate(std::span<const float> in, int fromRate, int toRate, size_t outLength = 0);
std::vector<float> convertRate(std::span<const double> in, int fromRate, int toRate, size_t outLength = 0);

} // namespace utau::audio
