// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later AND LGPL-3.0-or-later
/*
 * Built-in native wavtool based on wavtool-yawu:
 *   Copyright (C) 2015 StarBrilliant <m13253@hotmail.com>
 *   Licensed under GNU Lesser General Public License v3.0 or later (LGPL-3.0+).
 *   See third_party/wavtool-yawu/COPYING for full license text.
 */
#include "core/TempFiles.hpp"
#include "audio/Wavtool.hpp"
#include "core/PitchCurve.hpp"
#include "core/WavFile.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <limits>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace utau::audio {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool endsWithIgnoreCase(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    const size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace

bool runExternalTool(const std::string& executablePath, const std::vector<std::string>& args) {
    if (executablePath.empty()) return false;

    std::vector<std::string> fullArgs;
    if (endsWithIgnoreCase(executablePath, ".exe")) {
        fullArgs.push_back("wine");
    }
    fullArgs.push_back(executablePath);
    fullArgs.insert(fullArgs.end(), args.begin(), args.end());

    std::vector<char*> cArgs;
    cArgs.reserve(fullArgs.size() + 1);
    for (auto& a : fullArgs) {
        cArgs.push_back(a.data());
    }
    cArgs.push_back(nullptr);

    const pid_t pid = fork();
    if (pid == 0) {
        execvp(cArgs[0], cArgs.data());
        _exit(127);
    }
    if (pid < 0) return false;

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

namespace {

// Vertical envelope edges do not occupy a sample. For short notes where two
// lines cross, yawu keeps the larger gain. Most notes can walk a single line
// at a time, with no note-length scratch buffer.
class EnvelopeCursor {
    struct Line {
        size_t first, last;
        double value, slope;
        double at(size_t i) const { return value + slope * static_cast<double>(i - first); }
    };
    std::array<Line, 6> lines{};
    size_t count = 0, current = 0;
    bool crossed = false;

public:
    EnvelopeCursor(const core::Envelope& env, size_t length, int rate) {
        // A zero duration gives signed offsets from the appropriate edge.
        // Round them before adding the last sample, as in pcm_merger.
        const auto points = core::envelopePoints(env, 0.0);
        const ptrdiff_t last = static_cast<ptrdiff_t>(length - 1);
        const auto position = [&](size_t i) {
            const double offset = points[i].timeMs * 0.001 * rate;
            constexpr double bound = static_cast<double>(std::numeric_limits<ptrdiff_t>::max() / 4);
            return (i < 4 ? 0 : last) + static_cast<ptrdiff_t>(
                std::llround(std::isfinite(offset) ? std::clamp(offset, -bound, bound) : 0.0));
        };
        for (size_t j = 1; j < points.size(); ++j) {
            const ptrdiff_t a = position(j - 1), b = position(j);
            const auto lo = std::clamp(std::min(a, b), ptrdiff_t{0}, last);
            const auto hi = std::clamp(std::max(a, b), ptrdiff_t{0}, last);
            if (lo == hi) continue;
            crossed |= a > b;
            const double v0 = points[j - 1].value, v1 = points[j].value;
            lines[count++] = {static_cast<size_t>(lo), static_cast<size_t>(hi),
                              a < b ? v0 : v1, (v1 - v0) / static_cast<double>(b - a)};
        }
    }

    double next(size_t i) {
        if (!crossed && count) {
            const auto& line = lines[current];
            if (i == line.last && current + 1 < count) {
                return std::max(line.at(i), lines[++current].value);
            }
            return line.at(i);
        }
        double gain = 0.0;
        for (size_t n = 0; n < count; ++n) {
            const auto& line = lines[n];
            if (i >= line.first && i <= line.last) gain = std::max(gain, line.at(i));
        }
        return gain;
    }
};

size_t mixLength(const WavtoolSegment& seg) {
    return seg.targetSamples ? std::min(seg.audio.size(), seg.targetSamples) : seg.audio.size();
}

size_t overlapLength(const WavtoolSegment& seg, size_t prevEnd, size_t length) {
    return prevEnd > seg.startSample ? std::min(length, prevEnd - seg.startSample) : 0;
}

float limited(double sample, double limit) {
    return std::isfinite(sample) ? static_cast<float>(std::clamp(sample, -limit, limit)) : 0.0f;
}

// A dot product with independent accumulators lets the compiler vectorize the
// innermost loop of the phase search without enabling unsafe floating point flags.
double dot(const float* a, const float* b, size_t count) {
    double sums[4]{};
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        for (size_t k = 0; k < 4; ++k) sums[k] += static_cast<double>(a[i + k]) * b[i + k];
    }
    for (; i < count; ++i) sums[0] += static_cast<double>(a[i]) * b[i];
    return sums[0] + sums[1] + sums[2] + sums[3];
}

// Only consume the phase margin supplied by the resampler. Never shorten a note.
size_t phaseShift(const WavtoolSegment& seg, int rate, const float* tail, size_t overlap, size_t length) {
    if (overlap < 128 || seg.audio.size() <= length) return 0;
    double f0 = seg.overlapF0Hz;
    if (!(f0 >= 50.0 && f0 <= 1200.0)) f0 = seg.targetF0Hz;
    if (!std::isfinite(f0)) return 0;
    const size_t period = static_cast<size_t>(std::llround(rate / std::clamp(f0, 50.0, 1200.0)));
    const size_t maxShift = std::min(period, seg.audio.size() - length);
    const size_t window = std::min<size_t>(880, overlap);
    const double tailEnergy = dot(tail, tail, window);
    if (tailEnergy <= 1e-7) return 0;

    const float* head = seg.audio.data();
    double energy = dot(head, head, window);
    const auto correlation = [&](size_t shift) {
        return energy > 1e-7 ? dot(tail, head + shift, window) / std::sqrt(tailEnergy * energy) : 0.0;
    };
    const double initial = correlation(0);
    if (initial >= 0.98) return 0;
    double best = initial;
    size_t bestShift = 0;
    for (size_t shift = 1; shift <= maxShift; ++shift) {
        const double removed = head[shift - 1], added = head[shift - 1 + window];
        energy += added * added - removed * removed;
        const double rho = correlation(shift);
        if (rho > best) {
            best = rho;
            bestShift = shift;
        }
    }
    return best >= 0.25 && best > initial + 0.02 ? bestShift : 0;
}

// Let the crossfade supply the attack/release for ordinary P2P3 or P1P4
// transitions, keeping an edited onset delay, middle dip or sustained endpoint.
core::Envelope smoothEnvelope(const WavtoolSegment& seg, size_t overlap, int rate) {
    auto env = seg.envelope;
    if (overlap && (env.p1 + env.p2) * rate / 1000.0 <= overlap + 1.0) {
        if (env.p1 == 0 && env.v1 == 0) env.v1 = env.v2;
        if (env.p2 == 0 && env.v1 == env.v2) {
            env.p2 = env.p1;
            env.p1 = 0;
        }
    }
    if (!seg.fadeOutTail) {
        if (env.p4 > 0 && env.p3 == 0 && env.v4 == env.v3) {
            env.p3 = env.p4;
            env.p4 = 0;
        }
        if (env.p4 == 0 && env.v4 == 0) env.v4 = env.v3;
    }
    return env;
}

} // namespace

void YawuWavtool::appendSegment(std::vector<float>& mix, size_t& prevEnd,
                                int rate, const WavtoolSegment& seg) const {
    const size_t length = mixLength(seg);
    if (!length || rate <= 0 || seg.startSample > mix.max_size() - length) return;
    const size_t overlap = overlapLength(seg, std::min(prevEnd, mix.size()), length);
    const size_t edge = std::min<size_t>(length / 4, std::llround(0.005 * rate));
    const double requested = std::max(0.005, seg.overlapSec) * rate;
    const size_t fade = requested >= overlap ? overlap : static_cast<size_t>(std::llround(requested));
    const size_t end = seg.startSample + length;
    if (end > mix.size()) mix.resize(end);
    float* out = mix.data() + seg.startSample;
    const float* head = seg.audio.data() + phaseShift(seg, rate, out, fade, length);

    // Correlated waves use complementary gains, unrelated waves equal power.
    double rho = 0.0;
    if (fade) {
        const double t = dot(out, out, fade), h = dot(head, head, fade);
        if (t > 1e-7 && h > 1e-7) rho = std::clamp(dot(out, head, fade) / std::sqrt(t * h), 0.0, 1.0);
    }
    EnvelopeCursor env(smoothEnvelope(seg, fade, rate), length, rate);
    for (size_t i = 0; i < length; ++i) {
        double sample = head[i] * env.next(i);
        if (seg.fadeOutTail && i >= length - edge) sample *= static_cast<double>(length - 1 - i) / edge;
        if (i < fade) {
            const double b = 0.5 - 0.5 * std::cos(kPi * (i + 0.5) / fade);
            const double a = 1.0 - b;
            const double norm = std::sqrt(a * a + b * b + 2.0 * rho * a * b);
            sample = (out[i] * a + sample * b) / norm;
        } else if (!fade) {
            if (i < edge) sample *= static_cast<double>(i) / edge;
            sample += out[i];
        }
        out[i] = limited(sample, 0.98);
    }
    if (end < prevEnd) std::fill(mix.begin() + end, mix.begin() + std::min(prevEnd, mix.size()), 0.0f);
    prevEnd = end;
}

void ClassicWavtool::appendSegment(std::vector<float>& mix, size_t& prevEnd,
                                  int rate, const WavtoolSegment& seg) const {
    const size_t length = mixLength(seg);
    if (!length || rate <= 0 || seg.startSample > mix.max_size() - length) return;
    const size_t end = seg.startSample + length;
    if (end > mix.size()) mix.resize(end);
    EnvelopeCursor env(seg.envelope, length, rate);
    float* out = mix.data() + seg.startSample;
    for (size_t i = 0; i < length; ++i) {
        out[i] = limited(out[i] + seg.audio[i] * env.next(i), 1.0);
    }
    prevEnd = std::max(prevEnd, end);
}

ExternalWavtool::ExternalWavtool(std::string executablePath)
    : m_executablePath(std::move(executablePath)) {}

std::string ExternalWavtool::name() const {
    return std::filesystem::path(m_executablePath).filename().string();
}

void ExternalWavtool::appendSegment(std::vector<float>& mix, size_t& prevEnd,
                                    int rate, const WavtoolSegment& seg) const {
    namespace fs = std::filesystem;
    const size_t length = mixLength(seg);
    if (!length || rate <= 0 || seg.startSample > mix.max_size() - length) return;

    // wavtool edits the tail of an existing file. Supply just the shared
    // frames, otherwise it discards the incoming prefix before frame zero.
    const size_t overlap = overlapLength(seg, std::min(prevEnd, mix.size()), length);
    const fs::path input = core::uniqueTempPath("wt_in_", ".wav");
    const fs::path output = core::uniqueTempPath("wt_out_", ".wav");
    const auto writeTail = [&]() {
        if (!overlap) return true;
        const auto start = mix.begin() + seg.startSample;
        return core::saveWavFile16(output.string(), rate, {start, start + overlap});
    };

    // The resampler and the scheduler have already trimmed STP and any
    // negative start. Pass the full length, including the overlap, only once.
    const auto& e = seg.envelope;
    const auto number = [](double value) {
        char buf[64];
        const auto r = std::to_chars(buf, buf + sizeof(buf), value);
        return std::string(buf, r.ptr);
    };
    const std::vector<std::string> args = {
        output.string(), input.string(), "0", number(length * 1000.0 / rate),
        number(e.p1), number(e.p2), number(e.p3), number(e.v1), number(e.v2), number(e.v3), number(e.v4),
        number(overlap * 1000.0 / rate), number(e.p4), number(e.p5), number(e.v5)
    };

    // Tools round the length from milliseconds in their own way: up to 1 ms is the same note.
    const size_t slack = static_cast<size_t>(rate) / 1000;
    core::WavData processed;
    const bool ok = !input.empty() && !output.empty() && core::saveWavFile16(input.string(), rate, seg.audio)
                 && writeTail() && runExternalTool(m_executablePath, args)
                 && core::loadWavFile(output.string(), processed) && processed.sampleRate == rate
                 && processed.samples.size() + slack >= length && processed.samples.size() <= length + slack;

    std::error_code ec;
    fs::remove(input, ec);
    fs::remove(output, ec);
    if (!ok) {
        ClassicWavtool().appendSegment(mix, prevEnd, rate, seg);
        return;
    }

    // The tool already applied both the envelope and the overlap.
    processed.samples.resize(length, 0.0f);
    const size_t end = seg.startSample + length;
    if (end > mix.size()) mix.resize(end);
    std::transform(processed.samples.begin(), processed.samples.end(), mix.begin() + seg.startSample,
                   [](float sample) { return limited(sample, 1.0); });
    prevEnd = std::max(prevEnd, end);
}

} // namespace utau::audio
