// SPDX-License-Identifier: GPL-3.0-only
// Modified in 2026 for UTAU-RT: in-memory port, see NOTICE.md.
// DIO, pulse location and helpers of WORLD 0.0.4. Copyright (C) 2010-2011 M. Morise; changes by
// Ameya (world4utau), tn_fnds and titinko (macres). GPL-3.0; see LICENSE.
#include "world004.hpp"

#include "world/matlabfunctions.h"

#include <algorithm>
#include <cmath>

namespace utau::classic {

static_assert(sizeof(std::pair<double, double>) == sizeof(fft_complex));

RealFft::RealFft(int n) : time(static_cast<size_t>(n), 0.0), spec(static_cast<size_t>(n / 2 + 1)), m_n(n) {
    auto* bins = reinterpret_cast<fft_complex*>(spec.data());
    m_forward = fft_plan_dft_r2c_1d(n, time.data(), bins, FFT_ESTIMATE);
    m_inverse = fft_plan_dft_c2r_1d(n, bins, time.data(), FFT_ESTIMATE);
}

RealFft::~RealFft() {
    fft_destroy_plan(m_forward);
    fft_destroy_plan(m_inverse);
}

int analysisFftLength(int fs, double floorF0) {
    return 1 << (1 + static_cast<int>(std::log(3.0 * fs / floorF0 + 1.0) / std::log(2.0)));
}

int frameCount(int fs, size_t samples, double framePeriodMs) {
    return static_cast<int>(static_cast<double>(samples) / fs / (framePeriodMs / 1000.0)) + 1;
}

namespace {

constexpr double kDioFloor = 80.0;
constexpr double kDioCeil = 640.0;
constexpr double kBandsPerOctave = 2.0;
constexpr double kUnusable = 100000.0;

struct Crossings {
    std::vector<double> at;   ///< Midpoint of each interval, seconds
    std::vector<double> rate; ///< 1 / interval, Hz
};

/// Interpolated negative-going zero crossings of x.
Crossings negativeCrossings(const std::vector<double>& x, size_t length, double fs) {
    Crossings out;
    double previous = -1.0;
    for (size_t i = 0; i + 1 < length; ++i) {
        if (!(x[i] * x[i + 1] < 0.0 && x[i + 1] < x[i])) continue;
        const double edge = static_cast<double>(i + 1) - x[i] / (x[i + 1] - x[i]);
        if (previous >= 0.0) {
            out.rate.push_back(fs / (edge - previous));
            out.at.push_back((previous + edge) / 2.0 / fs);
        }
        previous = edge;
    }
    return out;
}

struct Candidates {
    std::vector<std::vector<double>> f0;        ///< [band][frame]
    std::vector<std::vector<double>> stability; ///< lower is better
};

Candidates dioCandidates(std::span<const float> x, int fs, const std::vector<double>& frameTimes, double floorF0) {
    const int ratio = std::clamp(static_cast<int>(fs / 4000.0), 2, 12);
    const double lowFs = static_cast<double>(fs) / ratio;
    const int lastBand = static_cast<int>(std::log(kDioCeil / kDioFloor) / std::log(2.0) * kBandsPerOctave);

    const int length = 1 + static_cast<int>(x.size()) / ratio;
    const double needed = length + 4.0 * static_cast<int>(1.0 + fs / kDioFloor / 2.0);
    const int n = 1 << (1 + static_cast<int>(std::log(needed) / std::log(2.0)));

    RealFft signal(n);
    {
        const std::vector<double> input(x.begin(), x.end());
        // decimate() may write one sample more than the length used below.
        std::vector<double> low(static_cast<size_t>(length) + 16, 0.0);
        decimate(input.data(), static_cast<int>(input.size()), ratio, low.data());
        double mean = 0.0;
        for (int i = 0; i < length; ++i) mean += low[i];
        mean /= length;
        for (int i = 0; i < length; ++i) signal.time[i] = low[i] - mean;
    }
    signal.forward();

    Candidates out;
    const size_t frames = frameTimes.size();
    RealFft band(n);
    for (int b = 0; b <= lastBand; ++b) {
        const double boundary = kDioFloor * std::pow(2.0, b / kBandsPerOctave);
        const int halfAverage = static_cast<int>(lowFs / boundary / 2.0 + 0.5);
        const int bias = halfAverage * 2;

        // Nuttall-windowed low-pass around the band.
        std::fill(band.time.begin(), band.time.end(), 0.0);
        const int window = halfAverage * 4;
        for (int i = 0; i < window; ++i) {
            const double t = ((i + 1) - (window + 1) / 2.0) / (window + 1);
            band.time[i] = 0.355768 + 0.487396 * std::cos(2 * kPi * t) + 0.144232 * std::cos(4 * kPi * t) +
                           0.012604 * std::cos(6 * kPi * t);
        }
        band.forward();
        for (int i = 0; i <= n / 2; ++i) {
            const auto [ar, ai] = signal.spec[i];
            const auto [br, bi] = band.spec[i];
            band.spec[i] = {ar * br - ai * bi, ar * bi + ai * br};
        }
        band.inverse();

        std::vector<double> y(static_cast<size_t>(length));
        for (int i = 0; i < length; ++i) y[i] = band.time[i + bias];
        const size_t len = y.size();
        std::vector<Crossings> sets;
        sets.push_back(negativeCrossings(y, len, lowFs));
        for (double& v : y) v = -v;
        sets.push_back(negativeCrossings(y, len, lowFs));
        for (size_t i = 0; i + 1 < len; ++i) y[i] = y[i] - y[i + 1];
        sets.push_back(negativeCrossings(y, len - 1, lowFs));
        for (double& v : y) v = -v;
        sets.push_back(negativeCrossings(y, len - 1, lowFs));

        std::vector<double> f0(frames, 0.0);
        std::vector<double> stability(frames, kUnusable / 1e-8);
        if (std::all_of(sets.begin(), sets.end(), [](const Crossings& c) { return c.at.size() > 2; })) {
            std::vector<std::vector<double>> tracks(4, std::vector<double>(frames));
            for (int s = 0; s < 4; ++s) {
                interp1(sets[s].at.data(), sets[s].rate.data(), static_cast<int>(sets[s].at.size()),
                        frameTimes.data(), static_cast<int>(frames), tracks[s].data());
            }
            for (size_t i = 0; i < frames; ++i) {
                const double mean = (tracks[0][i] + tracks[1][i] + tracks[2][i] + tracks[3][i]) / 4.0;
                double variance = 0.0;
                for (const auto& track : tracks) variance += (track[i] - mean) * (track[i] - mean);
                const bool usable = mean <= boundary && mean >= boundary / 2.0 && mean <= kDioCeil && mean >= floorF0;
                if (!usable) continue;
                f0[i] = mean;
                stability[i] = std::sqrt(variance / 3.0) / (mean + 0.00000001);
            }
        }
        out.f0.push_back(std::move(f0));
        out.stability.push_back(std::move(stability));
    }
    return out;
}

/// Best candidate per frame. macres also drops frames much less stable than the average.
std::vector<double> bestTrack(const Candidates& c, bool macres) {
    const size_t frames = c.f0.front().size();
    std::vector<double> best(frames, 0.0);
    std::vector<double> bestStability(frames, 0.0);
    for (size_t i = 0; i < frames; ++i) {
        // macres never takes the lowest band here: it marks the frame unvoiced instead.
        best[i] = macres ? 0.0 : c.f0[0][i];
        bestStability[i] = c.stability[0][i];
        for (size_t b = 1; b < c.f0.size(); ++b) {
            if (bestStability[i] > c.stability[b][i]) {
                bestStability[i] = c.stability[b][i];
                best[i] = c.f0[b][i];
            }
        }
    }
    if (macres) {
        double sum = 0.0;
        int count = 0;
        for (double s : bestStability) {
            if (s < 0.05) { sum += s; ++count; }
        }
        const double limit = count > 0 ? sum * 2.0 / count : 0.0;
        for (size_t i = 0; i < frames; ++i) {
            if (bestStability[i] > limit) best[i] = 0.0;
        }
    }
    return best;
}

} // namespace

std::vector<double> estimateDio(std::span<const float> x, int fs, double framePeriodMs,
                                const AnalysisVariant& variant) {
    const double period = framePeriodMs / 1000.0;
    const int frames = frameCount(fs, x.size(), framePeriodMs);
    std::vector<double> f0(static_cast<size_t>(frames), 0.0);
    const int minimumRun = static_cast<int>(0.5 + 1.0 / period / kDioFloor);
    if (frames < 2 * minimumRun + 2) return f0; // too short to find a pitch in

    std::vector<double> times(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) times[i] = i * framePeriodMs / 1000.0;
    const Candidates c = dioCandidates(x, fs, times, variant.floorF0);
    const int bands = static_cast<int>(c.f0.size());
    const double allowed = 0.1 * period / 0.005;

    std::vector<double> base = bestTrack(c, variant.macres);
    std::fill(base.begin(), base.begin() + minimumRun, 0.0);
    std::fill(base.end() - minimumRun, base.end(), 0.0);

    // 1. Drop jumps. 2. Drop voiced runs that are too short to be real.
    std::vector<double> steady(base.size(), 0.0);
    for (int i = minimumRun; i < frames; ++i) {
        if (std::fabs((base[i] - base[i - 1]) / (0.00001 + base[i])) < allowed) steady[i] = base[i];
    }
    f0 = steady;
    for (int i = minimumRun; i < frames; ++i) {
        for (int j = 0; j < minimumRun; ++j) {
            if (steady[i - j] == 0.0) { f0[i] = 0.0; break; }
        }
    }
    if (variant.macres) {
        for (int i = frames - 1 - minimumRun; i >= 0; --i) {
            for (int j = 0; j < minimumRun; ++j) {
                if (steady[i + j] == 0.0) { f0[i] = 0.0; break; }
            }
        }
    }

    std::vector<int> starts;
    std::vector<int> ends;
    for (int i = 1; i < frames; ++i) {
        if (f0[i] == 0.0 && f0[i - 1] != 0.0) ends.push_back(i - 1);
        else if (f0[i - 1] == 0.0 && f0[i] != 0.0) starts.push_back(i);
    }

    const auto distance = [&](int band, int frame, double a, double b) {
        return std::min(std::fabs(a - c.f0[band][frame]), std::fabs(b - c.f0[band][frame]));
    };
    const auto tooFar = [&](double error, double a, double b) {
        return std::min(error / (a + 0.0001), error / (b + 0.0001)) > allowed;
    };

    // 3. Grow each voiced section forwards.
    for (size_t s = 0; s < ends.size(); ++s) {
        for (int j = ends[s]; j < frames - 1; ++j) {
            if (variant.macres && f0[j + 1] != 0.0) break;
            const double ahead = f0[j] * 2.0 - f0[j - 1];
            const double same = f0[j];
            double error = distance(0, j + 1, ahead, same);
            for (int k = 1; k < bands; ++k) {
                const double e = distance(k, j + 1, ahead, same);
                if (e < error && (!variant.macres || c.stability[k][j + 1] < 0.1)) {
                    error = e;
                    f0[j + 1] = c.f0[k][j + 1];
                }
            }
            if (tooFar(error, ahead, same)) { f0[j + 1] = 0.0; break; }
            if (s + 1 < starts.size() && j == starts[s + 1] - 1) {
                // Kept from the original: it overwrites entry j of the list of section ends.
                if (j < static_cast<int>(ends.size())) ends[j] = j;
                break;
            }
        }
    }

    // 4. And backwards.
    for (int s = static_cast<int>(starts.size()) - 1; s >= 0; --s) {
        for (int j = starts[s] + (variant.macres ? 0 : 1); j > 1; --j) {
            if (variant.macres && f0[j - 1] != 0.0) break;
            const double ahead = f0[j] * 2.0 - f0[j - 1];
            const double same = f0[j];
            double error = distance(0, std::min(j + 1, frames - 1), ahead, same);
            for (int k = 1; k < bands; ++k) {
                if (tooFar(error, ahead, same) && (!variant.macres || c.stability[k][j - 1] < 0.1)) {
                    error = distance(k, j - 1, ahead, same);
                    f0[j - 1] = c.f0[k][j - 1];
                }
            }
            if (tooFar(error, ahead, same)) { f0[j - 1] = 0.0; break; }
            if (s != 0 && s - 1 < static_cast<int>(ends.size()) && j == ends[s - 1] + 1) break;
        }
    }
    for (double& v : f0) {
        if (!std::isnormal(v)) v = 0.0;
    }
    return f0;
}

std::vector<double> pulseTimes(std::span<const float> x, int fs, double framePeriodMs,
                               const std::vector<double>& f0, const AnalysisVariant& variant) {
    std::vector<double> pulses;
    const int frames = static_cast<int>(f0.size());
    const int length = static_cast<int>(x.size());
    if (frames == 0 || length < 2) return pulses;
    const auto f0Or = [&](int i) { return f0[i] == 0.0 ? variant.defaultF0 : f0[i]; };

    // Phase of a pulse train that follows the F0 curve (linear between frames).
    std::vector<double> phase(static_cast<size_t>(length));
    double total = 0.0;
    for (int i = 0; i < length; ++i) {
        const double at = static_cast<double>(i) / fs * 1000.0 / framePeriodMs;
        const int k = std::clamp(static_cast<int>(at), 0, std::max(0, frames - 2));
        const double a = f0Or(k);
        const double b = f0Or(std::min(k + 1, frames - 1));
        total += (a + (b - a) * (at - k)) * 2.0 * kPi / fs;
        phase[i] = total;
    }

    std::vector<double> around; // kept between sections: world4utau looks one sample past what it loads
    for (int first = 0; first < frames;) {
        int last = first;
        while (last + 1 < frames && (f0[last + 1] == 0.0) == (f0[first] == 0.0)) ++last;

        // The peak of the waveform near the middle of the section anchors its pulses.
        const int center = (first + last + 1) / 2;
        const int safeCenter = std::min(center, frames - 1);
        const int period = static_cast<int>(fs / f0Or(safeCenter) + 0.5);
        const double middle = (variant.macres ? center : center + 1) * framePeriodMs * fs / 1000.0;
        const int middleSample = static_cast<int>(middle + 0.5);
        const int loaded = period * 2 + (variant.macres ? 1 : 0);
        if (around.size() < static_cast<size_t>(period * 2 + 1)) around.resize(static_cast<size_t>(period * 2 + 1), 0.0);
        for (int j = 0; j < loaded; ++j) around[j] = x[std::clamp(middleSample - period + j - 1, 0, length - 1)];
        double peak = 0.0;
        int peakIndex = 0;
        for (int j = 0; j < period * 2 + 1; ++j) {
            if (std::fabs(around[j]) > peak) { // signed on purpose, as in the original
                peak = around[j];
                peakIndex = j;
            }
        }
        const int anchor = std::clamp(static_cast<int>(0.5 + middle - period + peakIndex + 1.0) - 1, 0, length - 1);

        const int from = std::max(0, static_cast<int>(static_cast<double>(fs) * first * framePeriodMs / 1000.0));
        const int to = std::min(length - 1,
            static_cast<int>(static_cast<double>(fs) * (last + 1) * framePeriodMs / 1000.0 + 0.5) - 1);
        const double shift = variant.macres ? kPi * 0.5 : 0.0;
        const auto wrapped = [&](int j) { return std::fmod(phase[j] - phase[anchor] + shift, 2.0 * kPi); };
        for (int j = from; j < to - 1; ++j) {
            const double step = wrapped(j + 1) - wrapped(j);
            const bool hit = variant.macres ? step < 0.0 : (j > 0 && std::fabs(step) > kPi / 2.0);
            if (hit) pulses.push_back(static_cast<double>(j) / fs);
        }
        first = last + 1;
    }
    return pulses;
}

double averageF0(const std::vector<double>& f0) {
    double sum = 0.0;
    double weightSum = 0.0;
    for (size_t i = 0; i < f0.size(); ++i) {
        const double value = f0[i];
        if (!(value < 1000.0 && value > 55.0)) continue;
        double weight = 1.0;
        for (size_t j = 0; j <= 5; ++j) {
            if (i > j) {
                const double q = f0[i - j - 1] - value;
                weight *= value / (value + q * q);
            } else {
                weight *= 1.0 / (1.0 + value);
            }
        }
        sum += value * weight;
        weightSum += weight;
    }
    return weightSum > 0.0 ? sum / weightSum : 0.0;
}

int nearestPulse(const std::vector<double>& pulses, double seconds) {
    if (pulses.empty()) return -1;
    const auto it = std::lower_bound(pulses.begin(), pulses.end(), seconds);
    if (it == pulses.begin()) return 0;
    const auto before = it - 1;
    if (it == pulses.end() || std::fabs(*before - seconds) <= std::fabs(*it - seconds)) {
        return static_cast<int>(before - pulses.begin());
    }
    return static_cast<int>(it - pulses.begin());
}

} // namespace utau::classic
