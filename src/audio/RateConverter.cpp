// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/RateConverter.hpp"

#include "CDSPResampler.h"

#include <algorithm>
#include <cmath>

namespace utau::audio {

namespace {

template <typename T>
std::vector<float> convert(std::span<const T> in, int fromRate, int toRate, size_t outLength) {
    if (in.empty() || fromRate <= 0 || toRate <= 0) return std::vector<float>(outLength, 0.0f);
    if (outLength == 0) {
        outLength = std::max<size_t>(1, static_cast<size_t>(
            std::llround(static_cast<double>(in.size()) * toRate / fromRate)));
    }
    std::vector<float> out(outLength, 0.0f);
    if (fromRate == toRate) {
        std::transform(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(std::min(in.size(), outLength)),
                       out.begin(), [](T v) { return static_cast<float>(v); });
        return out;
    }
    constexpr int kBlock = 4096;
    r8b::CDSPResampler24 converter(fromRate, toRate, kBlock);
    std::vector<double> input(in.begin(), in.end()); // r8brain may write to its input
    converter.oneshot(input.data(), static_cast<int>(input.size()), out.data(), static_cast<int>(outLength));
    return out;
}

} // namespace

std::vector<float> convertRate(std::span<const float> in, int fromRate, int toRate, size_t outLength) {
    return convert(in, fromRate, toRate, outLength);
}

std::vector<float> convertRate(std::span<const double> in, int fromRate, int toRate, size_t outLength) {
    return convert(in, fromRate, toRate, outLength);
}

} // namespace utau::audio
