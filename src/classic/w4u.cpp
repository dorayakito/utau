// SPDX-License-Identifier: GPL-3.0-only
// Modified in 2026 for UTAU-RT: in-memory port, see NOTICE.md.
// world4utau, in memory. Copyright (C) 2011 Ameya; WORLD 0.0.4 (C) M. Morise. GPL-3.0; see LICENSE.
//
// Differences from the program: spectra are computed for the frames a note uses instead of for the
// whole file (so no .dio/.star/.platinum files are written), and reads past the arrays are gone.
#include "w4u.hpp"

#include "world004.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace utau::classic::w4u {

namespace {

constexpr double kFramePeriodMs = 5.80498866213152;
constexpr double kDefaultF0 = kW4uVariant.defaultF0;
constexpr double kFloorF0 = kW4uVariant.floorF0;
constexpr double kTiny = 1.0e-20;

int roundHalfAway(double v) { return static_cast<int>(v > 0 ? v + 0.5 : v - 0.5); }

struct Frame {
    int index = -1;
    std::vector<double> envelope; ///< STAR power spectrum, n/2 + 1 bins
    std::vector<std::pair<double, double>> residual; ///< PLATINUM, n/2 + 1 bins
};

/// Spectra of the recording's frames, computed on demand. One per render (not thread-safe).
class FrameSource {
public:
    FrameSource(const Analysis& a, std::span<const float> x)
        : m_a(a), m_x(x), m_n(a.fftLength), m_fft(m_n) {
        const int half = m_n / 2;
        m_power.resize(half + 1);
    }

    const Frame& at(int index) {
        for (const Frame& f : m_recent) {
            if (f.index == index) return f;
        }
        Frame& f = m_recent[m_next];
        m_next = (m_next + 1) % m_recent.size();
        f.envelope = envelope(index);
        f.residual = residual(index, f.envelope);
        f.index = index;
        return f;
    }

    /// Minimum-phase spectrum (bins 0..n/2) of a power spectrum.
    std::vector<std::pair<double, double>> minimumPhase(const std::vector<double>& power) {
        const int half = m_n / 2;
        for (int i = 0; i <= half; ++i) m_fft.time[i] = std::log(power[i] > 0.0 ? power[i] : kTiny) / 2.0;
        for (int i = half + 1; i < m_n; ++i) m_fft.time[i] = m_fft.time[m_n - i];
        m_fft.forward();
        // The cepstrum is real and even; keep its second half, doubled.
        const double dc = m_fft.spec[0].first;
        std::fill(m_fft.time.begin(), m_fft.time.end(), 0.0);
        m_fft.time[0] = dc;
        for (int i = half; i < m_n; ++i) m_fft.time[i] = m_fft.spec[m_n - i].first * 2.0;
        m_fft.forward();
        std::vector<std::pair<double, double>> out(half + 1);
        for (int i = 0; i <= half; ++i) {
            const double gain = std::exp(m_fft.spec[i].first / m_n);
            const double angle = -m_fft.spec[i].second / m_n;
            out[i] = {gain * std::cos(angle), gain * std::sin(angle)};
        }
        return out;
    }

    RealFft& fft() { return m_fft; }

private:
    double usableF0(int index) const {
        const double f = m_a.f0[index];
        return f <= kFloorF0 ? kDefaultF0 : f;
    }

    std::vector<double> envelope(int index) {
        const int fs = m_a.sampleRate;
        const int half = m_n / 2;
        const double f0 = usableF0(index);
        const double at = index * kFramePeriodMs / 1000.0 * fs;
        const int fragment = static_cast<int>(0.5 + 3.0 * fs / f0 / 2.0);
        const int length = static_cast<int>(m_x.size());

        std::fill(m_fft.time.begin(), m_fft.time.end(), 0.0);
        double energy = 0.0;
        for (int i = 0; i <= fragment * 2; ++i) {
            const int base = i - fragment;
            const double position = base / static_cast<double>(fs) / 1.5 + (at - roundHalfAway(at)) / fs;
            const double w = 0.5 * std::cos(kPi * position * f0) + 0.5;
            energy += w * w;
            const int source = std::clamp(roundHalfAway(at + 1 + base), 1, length) - 1;
            m_fft.time[i] = m_x[source] * w;
        }
        const double norm = 1.0 / std::sqrt(energy);
        for (int i = 0; i <= fragment * 2; ++i) m_fft.time[i] *= norm;
        m_fft.forward();
        for (int i = 1; i <= half; ++i) {
            const auto [re, im] = m_fft.spec[i];
            m_power[i] = re * re + im * im;
        }
        m_power[0] = m_power[1];

        // Smooth the log spectrum over one F0, through its running sum.
        const double binHz = static_cast<double>(fs) / m_n;
        const int limit = static_cast<int>(f0 / binHz) + 1;
        std::vector<double> sum(half + limit * 2 + 1);
        double running = 0.0;
        for (int i = 0; i < static_cast<int>(sum.size()); ++i) {
            const double p = i < limit ? m_power[limit - i]
                : i < half + limit     ? m_power[i - limit]
                                       : m_power[half - (i - half - limit + 1)];
            running += std::log(p > 0.0 ? p : kTiny) * binHz;
            sum[i] = running;
        }
        const double origin = -(limit - 0.5) * binHz;
        const auto sumAt = [&](double hz) {
            const double position = (hz - origin) / binHz;
            const int k = std::clamp(static_cast<int>(std::floor(position)), 0, static_cast<int>(sum.size()) - 2);
            return sum[k] + (sum[k + 1] - sum[k]) * (position - k);
        };
        std::vector<double> out(half + 1);
        for (int i = 0; i <= half; ++i) {
            const double hz = i * binHz;
            out[i] = std::exp((sumAt(hz + f0 / 2.0) - sumAt(hz - f0 / 2.0)) / f0);
            if (!std::isnormal(out[i])) out[i] = 0.0;
        }
        return out;
    }

    /// The two-period window of a frame. False when it would run past the recording.
    bool residualWindow(int index, int* start, int* length) const {
        const int pulse = nearestPulse(m_a.pulses, index * kFramePeriodMs / 1000.0);
        if (pulse < 0) return false;
        const int fs = m_a.sampleRate;
        const double period = fs / usableF0(index);
        const int center = 1 + static_cast<int>(0.5 + m_a.pulses[pulse] * fs);
        *length = static_cast<int>(0.5 + period * 2.0);
        *start = center - static_cast<int>(0.5 + period);
        return *length + *start < static_cast<int>(m_x.size());
    }

    /// What the waveform has beyond its envelope: waveform spectrum / minimum-phase envelope.
    std::vector<std::pair<double, double>> residual(int index, const std::vector<double>& ownEnvelope) {
        const int half = m_n / 2;
        std::vector<std::pair<double, double>> out(half + 1, {0.0, 0.0});
        int length = 0;
        int start = 0;
        int used = index;
        // Frames too close to the end repeat the last one that fitted. Frame 0 is always silent.
        while (used >= 1 && !residualWindow(used, &start, &length)) --used;
        if (used < 1) return out;

        const std::vector<double> envelopeUsed = used == index ? ownEnvelope : envelope(used);
        const auto star = minimumPhase(envelopeUsed);
        std::fill(m_fft.time.begin(), m_fft.time.end(), 0.0);
        const int last = static_cast<int>(m_x.size()) - 1;
        for (int i = 0; i < std::min(length, m_n); ++i) {
            m_fft.time[i] = m_x[std::clamp(start + i, 0, last)] *
                            (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 1) / (length + 1)));
        }
        m_fft.forward();
        for (int i = 0; i <= half; ++i) {
            const auto [sr, si] = star[i];
            const auto [tr, ti] = m_fft.spec[i];
            if (i == 0 || i == half) {
                out[i] = {tr / sr, 0.0};
            } else {
                const double norm = sr * sr + si * si;
                out[i] = {(sr * tr + si * ti) / norm, (sr * ti - si * tr) / norm};
            }
            if (!std::isfinite(out[i].first) || !std::isfinite(out[i].second)) out[i] = {0.0, 0.0};
        }
        return out;
    }

    const Analysis& m_a;
    std::span<const float> m_x;
    int m_n;
    RealFft m_fft;
    std::vector<double> m_power;
    std::array<Frame, 4> m_recent;
    size_t m_next = 0;
};

/// g flag: scales the envelope along the frequency axis.
void stretchEnvelope(std::vector<double>& power, double ratio) {
    const int half = static_cast<int>(power.size()) - 1;
    std::vector<double> logs(power.size());
    for (int i = 0; i <= half; ++i) logs[i] = std::log(power[i] > 0.0 ? power[i] : kTiny);
    for (int i = 0; i <= half; ++i) {
        const double position = i / ratio;
        const int k = std::min(static_cast<int>(position), half - 1);
        power[i] = std::exp(logs[k] + (logs[k + 1] - logs[k]) * std::min(position - k, 1.0));
    }
    if (ratio < 1.0) {
        const int edge = static_cast<int>(half * ratio);
        for (int i = edge; i <= half; ++i) power[i] = power[std::max(0, edge - 1)];
    }
}

} // namespace

Analysis analyze(std::span<const float> x, int sampleRate) {
    Analysis a;
    a.sampleRate = sampleRate;
    a.fftLength = analysisFftLength(sampleRate, kFloorF0);
    a.f0 = estimateDio(x, sampleRate, kFramePeriodMs, kW4uVariant);
    a.pulses = pulseTimes(x, sampleRate, kFramePeriodMs, a.f0, kW4uVariant);
    a.averageF0 = averageF0(a.f0);
    return a;
}

std::vector<double> render(const Analysis& a, std::span<const float> x, const Options& o) {
    if (x.size() < 64 || a.f0.empty() || a.pulses.empty() || !(o.durationMs > 0.0)) return {};
    const int fs = a.sampleRate;
    const double recordingMs = static_cast<double>(x.size()) / fs * 1000.0;

    //  offset   fixed      m2      blank
    // |--------|--------|---------|---------|  recording
    //          |   l1   |    l2     |          output: l1 = fixed / velocity, l2 = the rest
    const double offset = std::max(0.0, o.offsetMs);
    double blank = o.cutoffMs;
    if (blank < 0.0) blank = std::max(0.0, recordingMs - offset + blank);
    if (offset + blank >= recordingMs) return {};
    const double fixed = std::clamp(o.consonantMs, 0.0, recordingMs - offset - blank);
    const double vowel = recordingMs - offset - blank - fixed;
    const double velocity = std::pow(2.0, o.velocity / 100.0 - 1.0);
    const double fixedOut = fixed / velocity;
    const double vowelOut = o.durationMs - fixedOut;
    const double stretch = vowelOut > 0.0 ? std::min(1.0, vowel / vowelOut) : 1.0;

    const size_t wanted = static_cast<size_t>(o.durationMs * 0.001 * fs + 1);
    const size_t length = wanted + static_cast<size_t>(std::max(0.0, o.tailMs) * 0.001 * fs);
    const int frames = frameCount(fs, length, kFramePeriodMs);
    const int sourceFrames = static_cast<int>(a.f0.size());

    struct SourcePoint { int frame; double fraction; };
    const auto sourceAt = [&](int outFrame) -> SourcePoint {
        const double out = kFramePeriodMs * outFrame;
        double in = out < fixedOut ? offset + out * velocity : offset + fixed + (out - fixedOut) * stretch;
        in = std::min(in, recordingMs - blank);
        const double v = in / kFramePeriodMs;
        const int n = static_cast<int>(v);
        return n >= sourceFrames - 1 ? SourcePoint{sourceFrames - 1, 0.0} : SourcePoint{n, v - n};
    };
    const auto pitchAt = [&](int outFrame) {
        const auto [n, v] = sourceAt(outFrame);
        double source = a.f0[n];
        if (n < sourceFrames - 1) {
            const double next = a.f0[n + 1];
            if (source != 0.0 || next != 0.0) {
                source = (source == 0.0 ? a.averageF0 : source) * (1.0 - v) + (next == 0.0 ? a.averageF0 : next) * v;
            }
        }
        const double ms = kFramePeriodMs * outFrame;
        const double cents = o.pitchCents ? o.pitchCents(ms) : 0.0;
        const double modulation = o.modulation ? o.modulation(ms) : 100.0;
        // An unvoiced frame stays unvoiced (0) unless modulation is 0, as in the original.
        const double drift = a.averageF0 > 0.0 ? std::pow(source / a.averageF0, modulation * 0.01) : 0.0;
        const double hz = o.targetHz * std::pow(2.0, cents / 1200.0) * drift;
        return std::isfinite(hz) && hz > 1.0 ? hz : kDefaultF0;
    };

    FrameSource source(a, x);
    const int n = a.fftLength;
    const double gender = std::clamp(o.gender, -100.0, 100.0);
    const double genderRatio = std::pow(10.0, -gender / 200.0);

    std::vector<double> response(static_cast<size_t>(n), 0.0);
    int responseFrame = -1;
    const auto computeResponse = [&](int outFrame) {
        const auto [k, v] = sourceAt(outFrame);
        std::vector<double> envelope = source.at(k).envelope;
        if (k < sourceFrames - 1) {
            const std::vector<double>& next = source.at(k + 1).envelope;
            for (size_t i = 0; i < envelope.size(); ++i) envelope[i] = envelope[i] * (1.0 - v) + next[i] * v;
        }
        if (gender != 0.0) stretchEnvelope(envelope, genderRatio);
        const auto phase = source.minimumPhase(envelope);
        const Frame& nearest = source.at(v > 0.5 ? std::min(k + 1, sourceFrames - 1) : k);
        RealFft& fft = source.fft();
        for (int i = 0; i <= n / 2; ++i) {
            const auto [ar, ai] = phase[i];
            const auto [br, bi] = nearest.residual[i];
            fft.spec[i] = {ar * br - ai * bi, ar * bi + ai * br};
        }
        fft.spec[0].second = 0.0;
        fft.spec[n / 2].second = 0.0;
        fft.inverse();
        response = fft.time;
    };

    std::vector<double> y(length, 0.0);
    double time = 0.0;
    int frame = 0;
    while (true) {
        if (frame != responseFrame) {
            computeResponse(frame);
            responseFrame = frame;
        }
        const size_t position = static_cast<size_t>(time * fs);
        for (int j = 0; j < 3 * n / 4 && j + position < length; ++j) y[j + position] += response[j];

        time += 1.0 / pitchAt(frame);
        frame = static_cast<int>(time / (kFramePeriodMs / 1000.0) + 0.5);
        if (n / 8 + static_cast<size_t>(time * fs) >= length || frame >= frames) break;
    }

    y.resize(wanted);
    double peak = 0.0;
    for (double v : y) peak = std::max(peak, std::fabs(v));
    if (!(peak > 0.0)) return y;
    const double gain = 32.0 * std::pow(512.0 / peak, std::clamp(o.peakCompressor, 0.0, 100.0) * 0.01) / 32768.0;
    for (double& v : y) v = std::clamp(v * gain, -1.0, 1.0);
    return y;
}

} // namespace utau::classic::w4u
