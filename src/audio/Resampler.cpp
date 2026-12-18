#include "audio/Resampler.hpp"
#include "audio/Wavtool.hpp"
#include "core/PitchCurve.hpp"
#include "core/UtauPitchCodec.hpp"
#include "tainah.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <unistd.h>

namespace utau::audio {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct EffectiveOtoParams {
    double effStpMs = 0.0;
    double effOffsetMs = 0.0;
    double effConsonantMs = 0.0;
    double effCutoffMs = 0.0;
};

EffectiveOtoParams computeEffectiveOto(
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

double midiToFreq(double noteNum) {
    return 440.0 * std::pow(2.0, (noteNum - 69.0) / 12.0);
}

float nextNoise(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return (static_cast<float>(state >> 8) / 8388608.0f) - 1.0f;
}

double lookupFrqAtSample(const core::FrqData* frq, size_t sampleIdx) {
    if (!frq || frq->f0.empty()) return 220.0;
    const size_t frame = std::min(frq->f0.size() - 1, sampleIdx / static_cast<size_t>(std::max(1, frq->samplesPerFrq)));
    const double f = frq->f0[frame];
    if (f > 50.0) return f;
    return (frq->averageF0 > 50.0) ? frq->averageF0 : 220.0;
}

double samplePitchCurveCents(const std::vector<int>& curve, double timeMs) {
    if (curve.empty() || timeMs < 0.0) return 0.0;
    const double idxD = timeMs / 5.0;
    const size_t i0 = std::min(curve.size() - 1, static_cast<size_t>(idxD));
    const size_t i1 = std::min(curve.size() - 1, i0 + 1);
    const double frac = std::clamp(idxD - static_cast<double>(i0), 0.0, 1.0);
    return curve[i0] * (1.0 - frac) + curve[i1] * frac;
}

} // namespace

std::vector<float> TainahResampler::resample(const ResampleRequest& req) const {
    if (!req.wav || req.wav->samples.empty() || req.wav->sampleRate <= 0 || req.outSampleRate <= 0) return {};

    const EffectiveOtoParams eff = computeEffectiveOto(
        req.oto, req.stpMs, req.wav->samples.size(), req.wav->sampleRate);

    const core::ParsedFlags flags = core::parseFlags("", req.flags);
    std::vector<lt_pitch_point> pts;
    pts.reserve(req.pitchCurveCents.size());
    for (size_t i = 0; i < req.pitchCurveCents.size(); ++i) {
        lt_pitch_point pt{};
        pt.time_ms = static_cast<double>(i) * 5.0;
        pt.cents = static_cast<double>(req.pitchCurveCents[i]);
        pt.shape = 1; // linear between 5ms steps
        pts.push_back(pt);
    }

    const double speed = std::pow(2.0, std::clamp(req.velocity, 0, 200) / 100.0 - 1.0);

    lt_render_options opts{};
    opts.struct_size = sizeof(lt_render_options);
    opts.sample_rate = static_cast<uint32_t>(req.wav->sampleRate);
    opts.input = req.wav->samples.data();
    opts.input_length = static_cast<uint64_t>(req.wav->samples.size());
    opts.duration_ms = std::max(10.0, req.durationMs);
    opts.offset_ms = eff.effOffsetMs;
    opts.consonant_ms = eff.effConsonantMs;
    opts.cutoff_ms = eff.effCutoffMs;
    opts.pitch_hz = midiToFreq(req.targetNoteNum);
    opts.pitch_points = pts.empty() ? nullptr : pts.data();
    opts.pitch_point_count = static_cast<uint32_t>(pts.size());
    opts.gender = std::clamp(core::getFlagValue(req.flags, 'g', flags.gender), -100.0, 100.0);
    opts.pitch_cents = std::clamp(core::getFlagValue(req.flags, 't', 0.0), -100.0, 100.0) * 10.0;
    opts.breathiness = std::clamp(core::getFlagValue(req.flags, 'B', flags.breathiness), 0.0, 100.0);
    const double hfc = std::clamp(std::max(core::getFlagValue(req.flags, 'H', 0.0),
                                           core::getFlagValue(req.flags, 'Q', 0.0)), 0.0, 99.0);
    if (hfc > 0.0) {
        opts.high_frequency_cutoff = (1.0 - hfc / 100.0) * (req.wav->sampleRate * 0.5);
    }
    opts.frame_period_ms = 5.0;
    opts.f0_floor = 70.0;
    opts.f0_ceiling = 800.0;
    opts.f0_method = (req.f0Method == 1) ? 1u : 2u; // 1 = Harvest, 2 = DIO
    opts.loop_start_ms = std::numeric_limits<double>::quiet_NaN();
    opts.loop_end_ms = std::numeric_limits<double>::quiet_NaN();
    opts.tail_start_ms = std::numeric_limits<double>::quiet_NaN();

    // Extended Tainah ABI v2 parameters (from Tainah.yaml)
    const double formantShift = (req.flags.find('F') != std::string::npos)
        ? core::getFlagValue(req.flags, 'F', 0.0)
        : core::getFlagValue(req.flags, 'P', 0.0);
    opts.formant_shift = std::clamp(formantShift, -100.0, 100.0);
    opts.consonant_adjustment = std::clamp(core::getFlagValue(req.flags, 'C', 0.0), -100.0, 100.0);
    opts.target_consonant_ms = eff.effConsonantMs / speed;
    opts.has_target_consonant = 1;

    const double vop = core::getFlagValue(req.flags, 'V', 0.0);
    const double vfr = core::getFlagValue(req.flags, 'D', 0.0);
    if (vop != 0.0 || vfr != 0.0) {
        opts.has_vowel_formant = 1u;
        opts.f1_ratio = std::clamp(std::pow(2.0, vop / 100.0), 0.5, 2.0);
        opts.f2_ratio = std::clamp(std::pow(2.0, vfr / 100.0), 0.5, 2.0);
    }
    const double rho = std::clamp(core::getFlagValue(req.flags, 'R', 0.0), 0.0, 100.0);
    if (rho > 0.0) {
        opts.f3_ratio = 1.0 - 0.30 * (rho / 100.0);
    }
    opts.nasality = std::clamp(core::getFlagValue(req.flags, 'N', 0.0) / 100.0, 0.0, 1.0);
    opts.singers_formant = std::clamp(core::getFlagValue(req.flags, 'S', 0.0) / 100.0, -1.0, 1.0);
    opts.tension = std::clamp(core::getFlagValue(req.flags, 'T', 0.0), -100.0, 100.0);
    opts.airiness = std::clamp(core::getFlagValue(req.flags, 'A', 0.0), 0.0, 100.0);
    opts.warmth = std::clamp(core::getFlagValue(req.flags, 'W', 0.0), -100.0, 100.0);
    opts.attack_edge = std::clamp(core::getFlagValue(req.flags, 'E', 0.0), -100.0, 100.0);
    const double modDepth = (req.flags.find('M') != std::string::npos)
        ? core::getFlagValue(req.flags, 'M', static_cast<double>(req.modulation))
        : static_cast<double>(req.modulation);
    opts.modulation_depth = std::clamp(modDepth, 0.0, 100.0);
    opts.deesser = std::clamp(core::getFlagValue(req.flags, 's', 0.0), 0.0, 100.0);
    opts.growl = std::clamp(core::getFlagValue(req.flags, 'G', 0.0), 0.0, 100.0);
    opts.saturation = std::clamp(core::getFlagValue(req.flags, 'U', 0.0), -100.0, 100.0);
    opts.humanize = std::clamp(core::getFlagValue(req.flags, 'J', 0.0), 0.0, 100.0);
    opts.adaptive_larynx = std::clamp(core::getFlagValue(req.flags, 'K', 0.0), -100.0, 100.0);

    lt_pcm pcm{};
    pcm.struct_size = sizeof(lt_pcm);
    lt_error err{};
    err.struct_size = sizeof(lt_error);

    if (lt_render(&opts, &pcm, &err) != 0 || !pcm.samples || pcm.length == 0) {
        lt_pcm_free(&pcm);
        return BuiltinResampler().resample(req);
    }

    const double gain = std::clamp(req.intensity / 100.0, 0.0, 2.0);
    std::vector<float> out;
    if (static_cast<int>(pcm.sample_rate) == req.outSampleRate || pcm.sample_rate == 0) {
        out.resize(static_cast<size_t>(pcm.length));
        for (size_t i = 0; i < out.size(); ++i) {
            out[i] = static_cast<float>(std::clamp(pcm.samples[i] * gain, -0.98, 0.98));
        }
    } else {
        const double ratio = static_cast<double>(pcm.sample_rate) / req.outSampleRate;
        const size_t targetLen = std::max<size_t>(
            1, static_cast<size_t>(std::llround(static_cast<double>(pcm.length) / ratio)));
        out.resize(targetLen);
        for (size_t i = 0; i < targetLen; ++i) {
            const double src = i * ratio;
            const size_t i0 = std::min(static_cast<size_t>(pcm.length - 1), static_cast<size_t>(src));
            const size_t i1 = std::min(static_cast<size_t>(pcm.length - 1), i0 + 1);
            const double f = src - i0;
            const double s = pcm.samples[i0] * (1.0 - f) + pcm.samples[i1] * f;
            out[i] = static_cast<float>(std::clamp(s * gain, -0.98, 0.98));
        }
    }

    lt_pcm_free(&pcm);
    return out;
}

std::vector<float> BuiltinResampler::resample(const ResampleRequest& req) const {
    if (!req.wav || req.wav->samples.empty() || req.wav->sampleRate <= 0 || req.outSampleRate <= 0) return {};

    const core::WavData& wav = *req.wav;
    const int sr = wav.sampleRate;
    const size_t totalIn = wav.samples.size();
    const core::ParsedFlags flags = core::parseFlags("", req.flags);
    const EffectiveOtoParams eff = computeEffectiveOto(req.oto, req.stpMs, totalIn, sr);

    const size_t offsetIdx = static_cast<size_t>(std::clamp(
        eff.effOffsetMs * sr / 1000.0, 0.0, static_cast<double>(totalIn - 1)));
    const size_t consonantEnd = static_cast<size_t>(std::clamp(
        (eff.effOffsetMs + eff.effConsonantMs) * sr / 1000.0,
        static_cast<double>(offsetIdx), static_cast<double>(totalIn)));

    double cutoffSampleD = static_cast<double>(totalIn);
    if (eff.effCutoffMs < 0.0) {
        cutoffSampleD = (eff.effOffsetMs - eff.effCutoffMs) * sr / 1000.0;
    } else if (eff.effCutoffMs > 0.0) {
        cutoffSampleD = static_cast<double>(totalIn) - (eff.effCutoffMs * sr / 1000.0);
    }
    const size_t cutoffIdx = static_cast<size_t>(std::clamp(
        cutoffSampleD, static_cast<double>(consonantEnd), static_cast<double>(totalIn)));

    const size_t outSamplesCount = static_cast<size_t>(std::max<long long>(
        1, std::llround((std::max(10.0, req.durationMs) / 1000.0) * req.outSampleRate)));
    std::vector<float> out(outSamplesCount, 0.0f);

    const double velScale = std::clamp(100.0 / std::max(20, req.velocity), 0.35, 2.5);
    const size_t rawConsonantLen = (consonantEnd > offsetIdx) ? (consonantEnd - offsetIdx) : 0;
    const size_t outConsonantLen = std::min(outSamplesCount,
        static_cast<size_t>(rawConsonantLen * velScale * (static_cast<double>(req.outSampleRate) / sr)));

    for (size_t i = 0; i < outConsonantLen; ++i) {
        const double srcPos = offsetIdx + (static_cast<double>(i) / std::max<size_t>(1, outConsonantLen)) * rawConsonantLen;
        const size_t idx0 = std::min(totalIn - 1, static_cast<size_t>(srcPos));
        const size_t idx1 = std::min(totalIn - 1, idx0 + 1);
        const double frac = srcPos - idx0;
        out[i] = static_cast<float>(wav.samples[idx0] * (1.0 - frac) + wav.samples[idx1] * frac);
    }

    const size_t vowelStart = consonantEnd;
    const size_t vowelLen = (cutoffIdx > vowelStart) ? (cutoffIdx - vowelStart) : 0;
    if (vowelLen > 64 && outConsonantLen < outSamplesCount) {
        const size_t xfadeLen = (outConsonantLen > 0)
            ? std::min({outConsonantLen, outSamplesCount - outConsonantLen,
                        static_cast<size_t>(std::max<long long>(1, std::llround(0.005 * req.outSampleRate)))})
            : 0;
        const size_t psolaStartIdx = outConsonantLen - xfadeLen;

        std::vector<float> vowelBuf(outSamplesCount, 0.0f);
        std::vector<float> winSum(outSamplesCount, 0.0f);

        const double grainScale = std::pow(2.0, flags.gender / 60.0);
        const double loopStart = std::min(static_cast<double>(vowelLen) * 0.1, 0.015 * sr);
        const double loopEnd = std::max(
            loopStart + 1.0,
            static_cast<double>(vowelLen) - std::min(static_cast<double>(vowelLen) * 0.15, 0.020 * sr));
        const double loopSpan = std::max(1.0, loopEnd - loopStart);

        double dstPos = static_cast<double>(psolaStartIdx);
        double srcCursor = 0.0;

        while (dstPos < static_cast<double>(outSamplesCount)) {
            const size_t centerOut = static_cast<size_t>(dstPos);
            const double centerIn = static_cast<double>(vowelStart) + srcCursor;
            const double srcF0 = lookupFrqAtSample(req.frq.get(), static_cast<size_t>(centerIn));
            const double srcPeriodOut = req.outSampleRate / std::max(50.0, srcF0);

            const double timeMs = (dstPos / req.outSampleRate) * 1000.0;
            const double centsOffset = samplePitchCurveCents(req.pitchCurveCents, timeMs);
            const double dstF0 = midiToFreq(req.targetNoteNum + centsOffset / 100.0);
            const double dstPeriod = req.outSampleRate / std::max(50.0, dstF0);

            const double halfWin = std::max(srcPeriodOut * grainScale, dstPeriod * 1.1);
            const int winRadius = static_cast<int>(std::floor(halfWin));
            for (int k = -winRadius; k <= winRadius; ++k) {
                const int outIdx = static_cast<int>(centerOut) + k;
                if (outIdx < static_cast<int>(psolaStartIdx) || outIdx >= static_cast<int>(outSamplesCount)) continue;

                const double inIdxD = centerIn + k * (static_cast<double>(sr) / req.outSampleRate);
                if (inIdxD < static_cast<double>(offsetIdx) || inIdxD >= static_cast<double>(cutoffIdx - 1)) continue;

                const size_t i0 = static_cast<size_t>(inIdxD);
                const double frac = inIdxD - i0;
                const double s = wav.samples[i0] * (1.0 - frac) + wav.samples[i0 + 1] * frac;
                const double w = 0.5 * (1.0 + std::cos(kPi * k / std::max(1.0, halfWin)));
                vowelBuf[static_cast<size_t>(outIdx)] += static_cast<float>(s * w);
                winSum[static_cast<size_t>(outIdx)] += static_cast<float>(w);
            }

            dstPos += dstPeriod;
            const double stepIn = dstPeriod * (static_cast<double>(sr) / req.outSampleRate) * 0.65;
            srcCursor += stepIn;
            if (srcCursor >= loopEnd) {
                srcCursor = loopStart + std::fmod(srcCursor - loopStart, loopSpan);
            }
        }

        for (size_t i = psolaStartIdx; i < outSamplesCount; ++i) {
            const float v = (winSum[i] > 1e-4f) ? (vowelBuf[i] / winSum[i]) : 0.0f;
            if (i < outConsonantLen && xfadeLen > 0) {
                const double t = static_cast<double>(i - psolaStartIdx + 0.5) / static_cast<double>(xfadeLen);
                const double alpha = 0.5 * (1.0 - std::cos(kPi * t));
                out[i] = static_cast<float>((1.0 - alpha) * out[i] + alpha * v);
            } else {
                out[i] = v;
            }
        }
    }

    const double gain = std::clamp(req.intensity / 100.0, 0.0, 2.0);
    const double breathMix = std::clamp(flags.breathiness / 100.0, 0.0, 1.0) * 0.15;
    uint32_t rng = 0x9E3779B9u;
    for (size_t i = 0; i < outSamplesCount; ++i) {
        const double sample = out[i] + nextNoise(rng) * breathMix * std::abs(out[i]);
        out[i] = static_cast<float>(std::clamp(sample * gain, -0.98, 0.98));
    }

    return out;
}

ExternalResampler::ExternalResampler(std::string executablePath)
    : m_executablePath(std::move(executablePath)) {}

std::string ExternalResampler::name() const {
    return std::filesystem::path(m_executablePath).filename().string();
}

std::vector<float> ExternalResampler::resample(const ResampleRequest& req) const {
    if (m_executablePath.empty() || req.wavPath.empty()) return {};

    namespace fs = std::filesystem;
    const fs::path tempOut = fs::temp_directory_path() /
        ("utau_rt_resamp_" + std::to_string(getpid()) + "_" + std::to_string(req.targetNoteNum) + ".wav");

    EffectiveOtoParams eff{};
    if (req.wav && !req.wav->samples.empty() && req.wav->sampleRate > 0) {
        eff = computeEffectiveOto(req.oto, req.stpMs, req.wav->samples.size(), req.wav->sampleRate);
    } else {
        double effStpMs = std::max(0.0, req.stpMs);
        if (req.oto.cutoffMs < 0.0 && -req.oto.cutoffMs > 5.0) {
            effStpMs = std::min(effStpMs, -req.oto.cutoffMs - 5.0);
        }
        eff.effStpMs = effStpMs;
        eff.effOffsetMs = std::max(0.0, req.oto.offsetMs) + effStpMs;
        eff.effConsonantMs = std::max(0.0, req.oto.consonantMs - effStpMs);
        eff.effCutoffMs = (req.oto.cutoffMs < 0.0)
            ? std::min(-5.0, req.oto.cutoffMs + effStpMs)
            : req.oto.cutoffMs;
    }

    // Round required length up to 50ms boundary (classic UTAU resampler convention)
    const int reqLenMs = static_cast<int>(std::ceil((req.durationMs + 50.0) / 50.0) * 50.0);
    const std::string pitchStr = core::midiToUtauNoteName(req.targetNoteNum);
    const std::string tempoStr = "!" + std::to_string(static_cast<int>(std::round(req.tempo)));
    const std::string pbStr = core::encodeUtauPitchBend(req.pitchCurveCents);
    const std::string flagsStr = req.flags.empty() ? " " : req.flags;

    const std::vector<std::string> args = {
        req.wavPath,
        tempOut.string(),
        pitchStr,
        std::to_string(req.velocity),
        flagsStr,
        std::to_string(eff.effOffsetMs),
        std::to_string(reqLenMs),
        std::to_string(eff.effConsonantMs),
        std::to_string(eff.effCutoffMs),
        std::to_string(req.intensity),
        std::to_string(req.modulation),
        tempoStr,
        pbStr
    };

    std::vector<float> result;
    core::WavData outWav;
    if (runExternalTool(m_executablePath, args) && fs::exists(tempOut) &&
        core::loadWavFile(tempOut.string(), outWav)) {
        result = std::move(outWav.samples);
    }
    std::error_code ec;
    fs::remove(tempOut, ec);
    return result;
}

} // namespace utau::audio
