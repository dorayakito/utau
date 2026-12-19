// SPDX-License-Identifier: GPL-3.0-only
// Modified in 2026 for UTAU-RT: in-memory port, see NOTICE.md.
// macres, in memory. Copyright (C) 2017-2021 titinko; from tn_fnds and WORLD 0.0.4 (M. Morise).
// GPL-3.0; see LICENSE.
//
// Differences from the program: nothing goes through files, pulses are cut from the recording as
// they are needed, the breath noise is repeatable, and reads past the arrays are gone.
#include "macres.hpp"

#include "world004.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

#define FP_TYPE float
extern "C" {
#include "libpyin/pyin.h"
}

namespace utau::classic::macres {

namespace {

constexpr double kFramePeriodMs = 2.0;
constexpr double kDefaultF0 = kMacresVariant.defaultF0;
constexpr int kEqualizerFft = 1024;

std::vector<double> estimatePyin(std::span<const float> x, int fs, int frames) {
    std::vector<double> f0(static_cast<size_t>(frames), 0.0);
    const int hop = static_cast<int>(std::ceil(kFramePeriodMs * (fs / 1000.0)));
    pyin_config config = pyin_init(hop);
    config.fmin = 50.0f;
    config.fmax = 800.0f;
    config.trange = pyin_trange(config.nq, config.fmin, config.fmax);
    config.nf = hop * 5;
    config.w = config.nf / 3;
    if (static_cast<int>(x.size()) < hop) return f0;

    std::vector<float> input(x.begin(), x.end());
    int count = 0;
    float* track = pyin_analyze(config, input.data(), static_cast<int>(input.size()), static_cast<float>(fs), &count);
    if (track && count > 0) {
        for (int i = 1; i < frames; ++i) {
            const double v = track[std::min(i, count - 1)];
            f0[i] = std::isfinite(v) && v > 0.0 ? v : 0.0;
        }
    }
    std::free(track);
    return f0;
}

/// Moving average over the voiced frames within `reach` frames of each one.
void smoothF0(std::vector<double>& f0, int reach) {
    const int n = static_cast<int>(f0.size());
    std::vector<double> out(f0.size(), 0.0);
    for (int i = 0; i < n; ++i) {
        if (f0[i] == 0.0) continue;
        double sum = 0.0;
        int count = 0;
        for (int j = std::max(0, i - reach); j <= std::min(n - 1, i + reach); ++j) {
            if (f0[j] != 0.0) { sum += f0[j]; ++count; }
        }
        out[i] = sum / count;
    }
    f0 = std::move(out);
}

/// Source frame of every output frame.
std::vector<int> mapFrames(int outFrames, int mainFrames, int sourceFrames, int start, int vowelStart,
                           int vowelEnd, double consonantRatio, bool stretch) {
    const auto inside = [&](int k) { return std::clamp(k, 0, sourceFrames - 1); };
    std::vector<int> map(static_cast<size_t>(outFrames));
    const int consonantOut = std::min(outFrames, static_cast<int>((vowelStart - start) * consonantRatio + 0.5));
    int i = 0;
    for (; i < consonantOut; ++i) map[i] = inside(static_cast<int>(i / consonantRatio) + start);

    const int available = vowelEnd - vowelStart;
    if (available < 3) {
        for (; i < outFrames; ++i) map[i] = inside(vowelStart);
    } else if (!stretch) {
        // Back and forth over the vowel.
        while (i < outFrames) {
            for (int k = vowelStart; k < vowelEnd - 2 && i < outFrames; ++k) map[i++] = inside(k);
            for (int k = vowelEnd - 1; k > vowelStart && i < outFrames; --k) map[i++] = inside(k);
        }
    } else {
        const int needed = mainFrames - consonantOut;
        const double ratio = needed > available ? static_cast<double>(available) / needed : 1.0;
        const double rounding = needed > available ? 0.5 : 0.0;
        for (; i < outFrames; ++i) {
            map[i] = inside(std::min(vowelEnd, static_cast<int>((i - consonantOut) * ratio + rounding + vowelStart)));
        }
    }
    return map;
}

/// A flag: louder while the pitch rises, softer while it falls.
std::vector<double> pitchVolumes(const std::vector<double>& f0, int fs, double amount) {
    std::vector<double> volume(f0.size(), 1.0);
    if (amount == 0.0) return volume;
    for (size_t i = 0; i + 1 < f0.size(); ++i) {
        if (f0[i] == 0.0) continue;
        if (f0[i + 1] != 0.0) {
            const double cents = 1200.0 * std::log2(f0[i + 1] / f0[i]);
            volume[i] = std::min(1.2, std::pow(2.0, cents * (441.0 / (fs * kFramePeriodMs)) * amount));
        } else if (i > 0 && f0[i - 1] != 0.0) {
            volume[i] = volume[i - 1];
        }
    }
    const size_t last = f0.size() - 1;
    if (last > 0 && f0[last] != 0.0 && f0[last - 1] != 0.0) volume[last] = volume[last - 1];
    return volume;
}

/// b flag: raises the unvoiced frames, with 5 frames of ramp.
void raiseConsonants(const std::vector<double>& f0, std::vector<double>& volume, double amount) {
    constexpr int kReach = 5;
    const int n = static_cast<int>(f0.size());
    const double ratio = amount / 20.0;
    for (int i = 0; i < n - 1; ++i) {
        double sum = 0.0;
        int count = 0;
        for (int j = std::max(0, i - kReach); j <= std::min(n - 1, i + kReach); ++j) {
            ++count;
            if (f0[j] == 0.0) sum += ratio;
        }
        volume[i] *= sum / count + 1.0;
    }
}

using Spectrum = std::vector<std::pair<double, double>>;

std::vector<Spectrum> blockSpectra(const std::vector<double>& y, int blocks, RealFft& fft) {
    std::vector<Spectrum> out;
    out.reserve(static_cast<size_t>(blocks));
    const int n = fft.size();
    for (int b = 0; b < blocks; ++b) {
        for (int j = 0; j < n; ++j) {
            fft.time[j] = y[b * n / 2 + j] * (0.5 - 0.5 * std::cos(2.0 * kPi * j / n));
        }
        fft.forward();
        out.push_back(fft.spec);
    }
    return out;
}

/// O flag: tilts the voiced parts between 500 Hz and 2 kHz.
void applyStrength(std::vector<double>& y, std::vector<Spectrum>& spectra, const std::vector<double>& f0, int fs,
                   double amount, RealFft& fft) {
    const int n = fft.size();
    const double open = amount / 100.0;
    const int low = n * 500 / fs;
    const int high = n * 2000 / fs;
    std::vector<double> gain(static_cast<size_t>(n / 2 + 1));
    for (int j = 0; j <= n / 2; ++j) {
        const double ramp = j < low ? 0.0 : j >= high ? 1.0 : 0.5 - 0.5 * std::cos(kPi * (j - low) / (high - low));
        gain[j] = std::pow(10.0, (ramp * 20.0 - 10.0) * open / 20.0);
    }
    std::fill(y.begin(), y.end(), 0.0);
    for (size_t b = 0; b < spectra.size(); ++b) {
        const double ms = static_cast<double>((b + 1) * n / 2) / fs * 1000.0;
        const int frame = std::clamp(static_cast<int>(ms / kFramePeriodMs + 0.5), 0, static_cast<int>(f0.size()) - 1);
        if (f0[frame] != 0.0) {
            for (int j = 0; j <= n / 2; ++j) {
                spectra[b][j].first *= gain[j];
                spectra[b][j].second *= gain[j];
            }
        }
        fft.spec = spectra[b];
        fft.inverse();
        for (int j = 0; j < n; ++j) y[b * n / 2 + j] += fft.time[j] / n;
    }
}

/// B flag above 50: crossfades into noise shaped by the envelope between the harmonics.
void addBreath(std::vector<double>& y, const std::vector<Spectrum>& spectra, const std::vector<double>& f0, int fs,
               double amount, RealFft& fft) {
    const int n = fft.size();
    const int half = n / 2;
    const int from = std::min(half + 1, n * 1500 / fs);
    const int middle = n * 5000 / fs;
    const int to = static_cast<int>(static_cast<long long>(n) * 20000 / fs);

    uint32_t state = 0x9E3779B9u;
    std::vector<double> white(y.size());
    for (double& v : white) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        v = state / 4294967296.0 - 0.5;
    }

    std::vector<double> noise(y.size(), 0.0);
    std::vector<double> level(static_cast<size_t>(half + 1));
    std::vector<double> envelope(static_cast<size_t>(half + 1));
    const int frames = static_cast<int>(f0.size());
    for (size_t b = 0; b < spectra.size(); ++b) {
        const size_t start = b * half;
        for (int j = 0; j < n; ++j) fft.time[j] = white[start + j] * (0.5 - 0.5 * std::cos(2.0 * kPi * j / n));
        fft.forward();

        for (int j = 0; j <= half; ++j) {
            level[j] = std::log10(std::hypot(spectra[b][j].first, spectra[b][j].second) + 0.00000001);
        }
        const double position = std::clamp(static_cast<double>(start + half) / fs * 1000.0 / kFramePeriodMs,
                                           0.0, static_cast<double>(frames - 1));
        const int k = std::clamp(static_cast<int>(position), 0, std::max(0, frames - 2));
        const double a = f0[k];
        const double c = f0[std::min(k + 1, frames - 1)];
        const double hz = a == 0.0 && c == 0.0 ? kDefaultF0 : a == 0.0 ? c : c == 0.0 ? a : a + (c - a) * (position - k);

        // Straight lines (in log amplitude) from one harmonic to the next.
        int previous = 0;
        double previousLevel = 0.0;
        for (int harmonic = 1; previous <= half; ++harmonic) {
            const int next = std::clamp(static_cast<int>(static_cast<double>(n) / fs * hz * harmonic + 0.5),
                                        previous + 1, half + 1);
            const double nextLevel = level[std::min(next, half)];
            for (int j = previous; j < next; ++j) {
                envelope[j] = std::pow(10.0, (nextLevel - previousLevel) / (next - previous) * (j - previous) + previousLevel);
            }
            previous = next;
            previousLevel = nextLevel;
        }

        for (int j = 0; j <= half; ++j) {
            double gain = 0.0;
            if (j >= from && j < middle) gain = 0.5 - 0.5 * std::cos(kPi * (j - from) / (middle - from));
            else if (j >= middle && j < to) gain = 0.5 + 0.5 * std::cos(kPi * (j - middle) / (to - middle));
            fft.spec[j].first *= gain * envelope[j];
            fft.spec[j].second *= gain * envelope[j];
        }
        fft.spec[0].second = 0.0;
        fft.spec[half].second = 0.0;
        fft.inverse();
        for (int j = 0; j < n; ++j) noise[start + j] += fft.time[j] / n * 0.2;
    }
    const double mix = std::max(0.0, (amount - 50.0) / 50.0);
    for (size_t i = 0; i < y.size(); ++i) y[i] = y[i] * (1.0 - mix) + noise[i] * mix;
}

} // namespace

Analysis analyze(std::span<const float> recording, int sampleRate, const AnalysisOptions& o) {
    Analysis a;
    a.sampleRate = sampleRate;
    a.fftLength = analysisFftLength(sampleRate, kMacresVariant.floorF0);
    if (recording.size() < 64) return a;

    const int total = static_cast<int>(recording.size());
    const double totalMs = total * 1000.0 / sampleRate;
    double cutoff = o.cutoffMs;
    if (cutoff < 0.0) cutoff = std::max(0.0, totalMs - (o.offsetMs - cutoff));
    const int start = std::clamp(static_cast<int>((o.offsetMs - 100.0) * sampleRate / 1000.0), 0, total - 1);
    const int end = std::clamp(total - static_cast<int>(std::max(0.0, cutoff - 100.0) * sampleRate / 1000.0), start, total - 1);
    a.firstSample = static_cast<size_t>(start);
    a.sampleCount = static_cast<size_t>(end - start + 1);
    a.offsetMs = o.offsetMs - start * 1000.0 / sampleRate;
    a.cutoffMs = std::max(0.0, end * 1000.0 / sampleRate - (totalMs - cutoff));
    if (a.sampleCount < 64) return a;

    const std::span<const float> x = recording.subspan(a.firstSample, a.sampleCount);
    const int frames = frameCount(sampleRate, x.size(), kFramePeriodMs);
    switch (o.f0Source) {
    case F0Source::Pyin: a.f0 = estimatePyin(x, sampleRate, frames); break;
    case F0Source::Dio: a.f0 = estimateDio(x, sampleRate, kFramePeriodMs, kMacresVariant); break;
    case F0Source::Constant: a.f0.assign(static_cast<size_t>(frames), o.constantF0); break;
    case F0Source::Given:
        a.f0.assign(static_cast<size_t>(frames), 0.0);
        for (int i = 1; i < frames && o.givenF0; ++i) {
            const double v = o.givenF0(start * 1000.0 / sampleRate + i * kFramePeriodMs);
            a.f0[i] = std::isfinite(v) && v >= 40.0 ? v : 0.0;
        }
        break;
    }
    // In the program the m flag also cuts the smoothing down to one frame.
    if (o.f0Source != F0Source::Constant) smoothF0(a.f0, o.f0Source == F0Source::Dio ? 1 : 5);
    a.averageF0 = averageF0(a.f0);

    const std::vector<double> times = pulseTimes(x, sampleRate, kFramePeriodMs, a.f0, kMacresVariant);
    a.pulses.reserve(times.size());
    for (double t : times) {
        const double at = t / (kFramePeriodMs / 1000.0);
        const int k = std::clamp(static_cast<int>(at), 0, frames - 1);
        const double f1 = a.f0[k];
        const double f2 = a.f0[std::min(k + 1, frames - 1)];
        const double hz = f1 == 0.0 || f2 == 0.0 ? kDefaultF0 : f1 + (f2 - f1) * (at - k);
        const double period = sampleRate / hz;
        const int length = static_cast<int>(0.5 + period * 2.0);
        const int first = 1 + static_cast<int>(0.5 + t * sampleRate) - static_cast<int>(0.5 + period);
        const bool fits = length + first < static_cast<int>(x.size());
        a.pulses.push_back({first, fits ? std::min(a.fftLength - 1, length) : 0});
    }
    a.framePulse.resize(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) a.framePulse[i] = nearestPulse(times, i * kFramePeriodMs / 1000.0);
    return a;
}

std::vector<double> render(const Analysis& a, std::span<const float> recording, const Options& o) {
    if (a.f0.empty() || a.pulses.empty() || !(o.durationMs > 0.0) ||
        a.firstSample + a.sampleCount > recording.size()) {
        return {};
    }
    const std::span<const float> x = recording.subspan(a.firstSample, a.sampleCount);
    const int fs = a.sampleRate;
    const int sourceFrames = static_cast<int>(a.f0.size());

    const size_t wanted = static_cast<size_t>(o.durationMs / 1000.0 * fs);
    const size_t length = wanted + static_cast<size_t>(std::max(0.0, o.tailMs) / 1000.0 * fs);
    const int mainFrames = std::max(1, static_cast<int>(0.5 + o.durationMs / kFramePeriodMs));
    const int frames = mainFrames + static_cast<int>(std::max(0.0, o.tailMs) / kFramePeriodMs);
    if (wanted == 0) return {};

    const int start = static_cast<int>(a.offsetMs / kFramePeriodMs);
    const int vowelStart = static_cast<int>((a.offsetMs + std::max(0.0, o.consonantMs)) / kFramePeriodMs);
    const int vowelEnd = std::min(static_cast<int>((sourceFrames * kFramePeriodMs - a.cutoffMs) / kFramePeriodMs), sourceFrames - 1);
    const std::vector<int> map = mapFrames(frames, mainFrames, sourceFrames, start, vowelStart, vowelEnd,
                                           std::pow(2.0, 1.0 - o.velocity / 100.0), o.stretch);

    std::vector<double> f0(static_cast<size_t>(frames), 0.0);
    for (int i = 0; i < frames; ++i) {
        const double source = a.f0[map[i]];
        if (source == 0.0) continue;
        const double ms = kFramePeriodMs * i;
        double hz = o.targetHz;
        if (a.averageF0 != 0.0) {
            const double modulation = (o.modulation ? o.modulation(ms) : 100.0) / 100.0;
            hz *= ((source - a.averageF0) * modulation + a.averageF0) / a.averageF0;
        }
        if (o.pitchCents) hz *= std::pow(2.0, o.pitchCents(ms) / 1200.0);
        f0[i] = std::clamp(hz, 20.0, 4000.0);
    }

    std::vector<double> volume = pitchVolumes(f0, fs, std::clamp(o.pitchVolume, 0.0, 100.0));
    if (o.consonantGain > 0.0) raiseConsonants(f0, volume, std::min(100.0, o.consonantGain));

    const double genderRatio = std::pow(10.0, -std::clamp(o.gender, -100.0, 100.0) / 200.0);
    const double unvoicedHz = kDefaultF0 * genderRatio;
    std::vector<double> grain;
    int grainPulse = -1;
    const auto loadGrain = [&](int index) {
        const Analysis::Pulse& p = a.pulses[index];
        const int last = static_cast<int>(x.size()) - 1;
        const auto raw = [&](int i) { return static_cast<double>(x[std::clamp(p.start + i, 0, last)]); };
        if (genderRatio == 1.0 || p.length < 2) {
            grain.resize(static_cast<size_t>(p.length));
            for (int i = 0; i < p.length; ++i) grain[i] = raw(i);
        } else {
            const int stretched = std::clamp(static_cast<int>(p.length / genderRatio + 0.5), 0, a.fftLength - 1);
            grain.resize(static_cast<size_t>(stretched));
            for (int i = 0; i < stretched; ++i) {
                const double at = std::min(p.length - 1.0001, i * genderRatio);
                const int k = static_cast<int>(at);
                grain[i] = raw(k) + (raw(k + 1) - raw(k)) * (at - k);
            }
        }
        for (size_t i = 0; i < grain.size(); ++i) {
            grain[i] *= 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 1) / (grain.size() + 1));
        }
    };

    std::vector<double> y(length, 0.0);
    double time = 0.0;
    int frame = 0;
    while (true) {
        const int pulse = a.framePulse[map[frame]];
        if (pulse != grainPulse) {
            loadGrain(pulse);
            grainPulse = pulse;
        }
        const size_t position = static_cast<size_t>(time * fs);
        const size_t count = position < length ? std::min(grain.size(), length - position) : 0;
        for (size_t j = 0; j < count; ++j) y[position + j] += grain[j] * volume[frame];

        time += 1.0 / (f0[frame] == 0.0 ? unvoicedHz : f0[frame]);
        frame = static_cast<int>(time / (kFramePeriodMs / 1000.0) + 0.5);
        if (grain.size() + static_cast<size_t>(time * fs) >= length || frame >= frames) break;
    }

    const int blocks = static_cast<int>(length / (kEqualizerFft / 2)) - 1;
    if (blocks > 0 && (o.breath > 50.0 || o.strength != 0.0)) {
        RealFft fft(kEqualizerFft);
        std::vector<Spectrum> spectra = blockSpectra(y, blocks, fft);
        if (o.strength != 0.0) applyStrength(y, spectra, f0, fs, std::clamp(o.strength, -100.0, 100.0), fft);
        if (o.breath > 50.0) addBreath(y, spectra, f0, fs, std::min(100.0, o.breath), fft);
    }

    y.resize(wanted);
    double peak = 0.0;
    for (double v : y) peak = std::max(peak, std::fabs(v));
    if (peak > 0.0) {
        for (double& v : y) v *= 0.5 / peak;
    }
    return y;
}

} // namespace utau::classic::macres
