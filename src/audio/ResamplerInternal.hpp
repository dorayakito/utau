// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Request handling shared by the in-process resamplers (Resampler.cpp, ClassicResamplers.cpp).

#include "audio/Resampler.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace utau::audio {

struct EffectiveOtoParams {
    double effStpMs = 0.0;
    double effOffsetMs = 0.0;
    double effConsonantMs = 0.0;
    double effCutoffMs = 0.0;
};

/// Intensity as a gain over the output timeline: the note's scalar, or its automation curve
/// (linear between points, held at the ends). Gain 1.0 = intensity 100.
class IntensityGain {
public:
    explicit IntensityGain(const ResampleRequest& req) : m_req(req) {}

    /// Gain for output sample `index` at `sampleRate`.
    double at(size_t index, int sampleRate) {
        const auto& pts = m_req.intensityCurve;
        if (pts.empty()) return std::clamp(m_req.intensity / 100.0, 0.0, 2.0);
        const double noteMs = static_cast<double>(index) * 1000.0 / std::max(1, sampleRate) + m_req.curveOffsetMs;
        while (m_next < pts.size() && pts[m_next].offsetMs <= noteMs) ++m_next;
        double value;
        if (m_next == 0) {
            value = pts.front().value;
        } else if (m_next >= pts.size()) {
            value = pts.back().value;
        } else {
            const auto& a = pts[m_next - 1];
            const auto& b = pts[m_next];
            const double f = (noteMs - a.offsetMs) / std::max(1e-6, b.offsetMs - a.offsetMs);
            value = a.value + (b.value - a.value) * std::clamp(f, 0.0, 1.0);
        }
        return std::clamp(value / 100.0, 0.0, 2.0);
    }

private:
    const ResampleRequest& m_req;
    size_t m_next = 0;
};

inline EffectiveOtoParams computeEffectiveOto(
    const core::OtoEntry& oto, double rawStpMs, size_t sampleCount, int sampleRate) {
    const double wavDurMs = static_cast<double>(sampleCount) * 1000.0 / std::max(1, sampleRate);
    const double rawStp = std::max(0.0, rawStpMs);

    const double origStartMs = std::clamp(oto.offsetMs, 0.0, wavDurMs);
    double origEndMs = wavDurMs;
    if (oto.cutoffMs < 0.0) {
        origEndMs = origStartMs - oto.cutoffMs;
    } else if (oto.cutoffMs > 0.0) {
        origEndMs = wavDurMs - oto.cutoffMs;
    }
    origEndMs = std::clamp(origEndMs, origStartMs, wavDurMs);

    const double minLenMs = std::max(5.0, 64.0 * 1000.0 / std::max(1, sampleRate));
    const double maxStpMs = std::max(0.0, (origEndMs - origStartMs) - minLenMs);
    const double effStpMs = std::clamp(rawStp, 0.0, maxStpMs);

    EffectiveOtoParams eff;
    eff.effStpMs = effStpMs;
    eff.effOffsetMs = origStartMs + effStpMs;
    eff.effConsonantMs = std::max(0.0, oto.consonantMs - effStpMs);
    eff.effCutoffMs = (oto.cutoffMs < 0.0) ? -(origEndMs - eff.effOffsetMs) : oto.cutoffMs;
    return eff;
}

inline double samplePitchCurveCents(const std::vector<int>& curve, double timeMs) {
    if (curve.empty() || timeMs < 0.0) return 0.0;
    const double idxD = timeMs / 5.0;
    const size_t i0 = std::min(curve.size() - 1, static_cast<size_t>(idxD));
    const size_t i1 = std::min(curve.size() - 1, i0 + 1);
    const double frac = std::clamp(idxD - static_cast<double>(i0), 0.0, 1.0);
    return curve[i0] * (1.0 - frac) + curve[i1] * frac;
}

} // namespace utau::audio
