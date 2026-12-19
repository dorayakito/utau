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
#include <cctype>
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
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/// Constructs the 7-point UTAU envelope following wavtool-yawu's pcm_merger algorithm.
std::vector<double> buildYawuEnvelope(const core::Envelope& env, size_t totalSamples, int sampleRate) {
    std::vector<double> out(totalSamples, 0.0);
    if (totalSamples == 0) return out;

    const auto toSamples = [sampleRate](double ms) -> ptrdiff_t {
        return static_cast<ptrdiff_t>(std::llround((ms / 1000.0) * sampleRate));
    };

    const ptrdiff_t lastIdx = static_cast<ptrdiff_t>(totalSamples - 1);
    ptrdiff_t absP[7]{};
    double absV[7]{};
    absP[0] = 0;
    absV[0] = 0.0;
    absP[1] = toSamples(env.p1);
    absV[1] = std::clamp(env.v1 / 100.0, 0.0, 2.0);
    absP[2] = toSamples(env.p1 + env.p2);
    absV[2] = std::clamp(env.v2 / 100.0, 0.0, 2.0);
    absP[3] = toSamples(env.p1 + env.p2 + env.p5);
    absV[3] = std::clamp(env.v5 / 100.0, 0.0, 2.0);
    absP[4] = lastIdx - toSamples(env.p3 + env.p4);
    absV[4] = std::clamp(env.v3 / 100.0, 0.0, 2.0);
    absP[5] = lastIdx - toSamples(env.p4);
    absV[5] = std::clamp(env.v4 / 100.0, 0.0, 2.0);
    absP[6] = lastIdx;
    absV[6] = 0.0;

    auto interp = [&](ptrdiff_t pa, double va, ptrdiff_t pb, double vb) {
        if (pa == pb) return;
        const double slope = (vb - va) / static_cast<double>(pb - pa);
        const ptrdiff_t ca = std::clamp(pa, ptrdiff_t(0), lastIdx);
        const ptrdiff_t cb = std::clamp(pb, ptrdiff_t(0), lastIdx);
        if (pa < pb) {
            for (ptrdiff_t i = ca; i <= cb; ++i) {
                out[static_cast<size_t>(i)] = std::max(out[static_cast<size_t>(i)], (i - pa) * slope + va);
            }
        } else {
            for (ptrdiff_t i = cb; i <= ca; ++i) {
                out[static_cast<size_t>(i)] = std::max(out[static_cast<size_t>(i)], (i - pb) * slope + vb);
            }
        }
    };

    for (int s = 0; s < 6; ++s) {
        interp(absP[s], absV[s], absP[s + 1], absV[s + 1]);
    }
    return out;
}

void YawuWavtool::appendSegment(std::vector<float>& mixBuffer, size_t& prevEndSample,
                                int sampleRate, const WavtoolSegment& seg) const {
    if (seg.audio.empty() || sampleRate <= 0) return;

    const size_t len = seg.audio.size();
    size_t xfadeSamples = 0;
    if (prevEndSample > seg.startSample) {
        const size_t availPrev = prevEndSample - seg.startSample;
        const size_t minAntiClick = std::max<size_t>(1, static_cast<size_t>(std::llround(0.005 * sampleRate)));
        size_t desiredXfade = (seg.overlapSec > 0.0)
            ? static_cast<size_t>(std::llround(seg.overlapSec * sampleRate))
            : minAntiClick;
        desiredXfade = std::max(minAntiClick, desiredXfade);
        xfadeSamples = std::min({availPrev, len, desiredXfade});
        if (seg.targetSamples > 0) {
            xfadeSamples = std::min(xfadeSamples, seg.targetSamples);
        }
    }

    // Phase-alignment compensation via Normalized Cross-Correlation (NCC) for voiced overlap
    size_t headSkip = 0;
    if (xfadeSamples >= 128 && seg.startSample + xfadeSamples <= mixBuffer.size()) {
        const double f0 = (seg.overlapF0Hz >= 50.0 && seg.overlapF0Hz <= 1200.0)
            ? seg.overlapF0Hz
            : seg.targetF0Hz;
        const size_t periodSamples = static_cast<size_t>(
            std::round(static_cast<double>(sampleRate) / std::clamp(f0, 50.0, 1200.0)));
        const size_t minRequired = std::max(xfadeSamples, seg.targetSamples > 0 ? seg.targetSamples : xfadeSamples);
        const size_t maxShift = (len > minRequired && len > 64)
            ? std::min({periodSamples, len - minRequired, len - 65})
            : 0;
        const size_t winLen = (maxShift > 0 && len > maxShift)
            ? std::min({size_t(880), xfadeSamples, len - maxShift})
            : 0;

        if (winLen > 0) {
            double tailEnergy = 0.0;
            for (size_t j = 0; j < winLen; ++j) {
                const double t = static_cast<double>(mixBuffer[seg.startSample + j]);
                tailEnergy += t * t;
            }
            if (tailEnergy > 1e-7) {
                double rho0 = 0.0;
                double bestRho = -1.0;
                size_t bestShift = 0;
                for (size_t shift = 0; shift <= maxShift; ++shift) {
                    double dot = 0.0;
                    double headEnergy = 0.0;
                    for (size_t j = 0; j < winLen; ++j) {
                        const double t = static_cast<double>(mixBuffer[seg.startSample + j]);
                        const double h = static_cast<double>(seg.audio[shift + j]);
                        dot += t * h;
                        headEnergy += h * h;
                    }
                    if (headEnergy > 1e-7) {
                        const double rho = dot / std::sqrt(tailEnergy * headEnergy);
                        if (shift == 0) rho0 = rho;
                        if (rho > bestRho) {
                            bestRho = rho;
                            bestShift = shift;
                        }
                    }
                }
                if (bestShift > 0 && bestRho >= 0.25 && bestRho > rho0 + 0.02) {
                    headSkip = bestShift;
                }
            }
        }
    }

    const size_t rawAvail = len - headSkip;
    const size_t mixLen = (seg.targetSamples > 0) ? std::min(rawAvail, seg.targetSamples) : rawAvail;
    if (mixLen == 0) return;

    xfadeSamples = std::min(xfadeSamples, mixLen);
    if (seg.startSample + mixLen > mixBuffer.size()) {
        mixBuffer.resize(seg.startSample + mixLen, 0.0f);
    }

    // Compute correlation rho in [0, 1] across the full crossfade window
    double xfadeRho = 0.0;
    if (xfadeSamples > 0) {
        double dot = 0.0;
        double tailEnergy = 0.0;
        double headEnergy = 0.0;
        for (size_t i = 0; i < xfadeSamples; ++i) {
            const double t = static_cast<double>(mixBuffer[seg.startSample + i]);
            const double h = static_cast<double>(seg.audio[headSkip + i]);
            dot += t * h;
            tailEnergy += t * t;
            headEnergy += h * h;
        }
        if (tailEnergy > 1e-7 && headEnergy > 1e-7) {
            xfadeRho = std::clamp(dot / std::sqrt(tailEnergy * headEnergy), 0.0, 1.0);
        }
    }

    const size_t edgeFade = std::min<size_t>(mixLen / 4, static_cast<size_t>(std::llround(0.005 * sampleRate)));
    core::Envelope effEnv = seg.envelope;
    if (!seg.fadeOutTail && effEnv.p4 > 0.0 && effEnv.p3 <= 0.0) {
        // P1P4 crossfade: the same fade-out as P2P3, held by the outer point.
        effEnv.p3 = effEnv.p4;
        effEnv.v3 = effEnv.v4;
        effEnv.p4 = 0.0;
    }
    if (!seg.fadeOutTail && effEnv.p4 <= 0.0) {
        effEnv.v4 = effEnv.v3;
    }
    const std::vector<double> envCurve = buildYawuEnvelope(effEnv, mixLen, sampleRate);
    const auto envAt = [&](size_t i) {
        const size_t envIdx = (seg.targetSamples > 0) ? i : (i + headSkip);
        return (envIdx < envCurve.size()) ? envCurve[envIdx] : (effEnv.v3 / 100.0);
    };
    // Inside the crossfade the equal-power curve already shapes the attack: lift the
    // envelope's own fade-in to its level at the crossfade end to avoid a double fade
    // (which made transitions sound hollow / truncated).
    const double envAtXfadeEnd = (xfadeSamples > 0 && mixLen > 0) ? envAt(std::min(xfadeSamples, mixLen - 1)) : 0.0;
    for (size_t i = 0; i < mixLen; ++i) {
        double env = envAt(i);
        if (xfadeSamples > 0 && i < xfadeSamples) env = std::max(env, envAtXfadeEnd);
        double sample = static_cast<double>(seg.audio[i + headSkip]) * env;

        // Smooth 5ms edge fade-out at the end of the segment when requested
        if (seg.fadeOutTail && edgeFade > 0 && i >= mixLen - edgeFade) {
            sample *= static_cast<double>(mixLen - 1 - i) / static_cast<double>(edgeFade);
        }

        if (xfadeSamples > 0 && i < xfadeSamples) {
            const double t = (static_cast<double>(i) + 0.5) / static_cast<double>(xfadeSamples);
            const double u = 0.5 - 0.5 * std::cos(kPi * t);
            const double a = 1.0 - u;
            const double b = u;
            const double norm = std::sqrt(std::max(1e-12, a * a + b * b + 2.0 * xfadeRho * a * b));
            const double fadeOut = a / norm;
            const double fadeIn = b / norm;
            mixBuffer[seg.startSample + i] = static_cast<float>(std::clamp(
                static_cast<double>(mixBuffer[seg.startSample + i]) * fadeOut + sample * fadeIn,
                -0.98, 0.98));
        } else {
            if (xfadeSamples == 0 && edgeFade > 0 && i < edgeFade) {
                sample *= static_cast<double>(i) / static_cast<double>(edgeFade);
            }
            if (xfadeSamples > 0) {
                mixBuffer[seg.startSample + i] = static_cast<float>(std::clamp(sample, -0.98, 0.98));
            } else {
                mixBuffer[seg.startSample + i] = static_cast<float>(std::clamp(
                    static_cast<double>(mixBuffer[seg.startSample + i]) + sample, -0.98, 0.98));
            }
        }
    }

    const size_t segEnd = seg.startSample + mixLen;
    if (xfadeSamples > 0 && segEnd < prevEndSample) {
        const size_t clearEnd = std::min(prevEndSample, mixBuffer.size());
        if (segEnd < clearEnd) {
            std::fill(mixBuffer.begin() + static_cast<ptrdiff_t>(segEnd),
                      mixBuffer.begin() + static_cast<ptrdiff_t>(clearEnd), 0.0f);
        }
        prevEndSample = segEnd;
    } else {
        prevEndSample = std::max(prevEndSample, segEnd);
    }
}

ExternalWavtool::ExternalWavtool(std::string executablePath)
    : m_executablePath(std::move(executablePath)) {}

std::string ExternalWavtool::name() const {
    return std::filesystem::path(m_executablePath).filename().string();
}

void ExternalWavtool::appendSegment(std::vector<float>& mixBuffer, size_t& prevEndSample,
                                    int sampleRate, const WavtoolSegment& seg) const {
    namespace fs = std::filesystem;
    if (m_executablePath.empty() || seg.audio.empty()) return;

    const fs::path inWav = core::uniqueTempPath("wt_in_", ".wav");
    const fs::path outWav = core::uniqueTempPath("wt_out_", ".wav");

    if (inWav.empty() || outWav.empty() || !core::saveWavFile16(inWav.string(), sampleRate, seg.audio)) {
        BuiltinWavtool().appendSegment(mixBuffer, prevEndSample, sampleRate, seg);
        return;
    }

    // Classic UTAU wavtool CLI:
    // <out_wav> <in_wav> <stp> <length> <p1> <p2> <p3> <v1> <v2> <v3> <v4> <overlap> <p4> <p5> <v5>
    const std::vector<std::string> args = {
        outWav.string(),
        inWav.string(),
        std::to_string(seg.stpMs),
        std::to_string(seg.durationSec * 1000.0),
        std::to_string(seg.envelope.p1),
        std::to_string(seg.envelope.p2),
        std::to_string(seg.envelope.p3),
        std::to_string(seg.envelope.v1),
        std::to_string(seg.envelope.v2),
        std::to_string(seg.envelope.v3),
        std::to_string(seg.envelope.v4),
        std::to_string(seg.overlapSec * 1000.0),
        std::to_string(seg.envelope.p4),
        std::to_string(seg.envelope.p5),
        std::to_string(seg.envelope.v5)
    };

    core::WavData processed;
    const bool ok = runExternalTool(m_executablePath, args) && fs::exists(outWav) &&
                    core::loadWavFile(outWav.string(), processed) && !processed.samples.empty();

    std::error_code ec;
    fs::remove(inWav, ec);
    fs::remove(outWav, ec);

    if (ok) {
        WavtoolSegment directSeg = seg;
        directSeg.audio = std::move(processed.samples);
        directSeg.envelope = core::Envelope{}; // External wavtool already shaped envelope
        YawuWavtool().appendSegment(mixBuffer, prevEndSample, sampleRate, directSeg);
    } else {
        YawuWavtool().appendSegment(mixBuffer, prevEndSample, sampleRate, seg);
    }
}

} // namespace utau::audio
