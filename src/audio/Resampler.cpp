#include "audio/DspUtils.hpp"
#include "core/TempFiles.hpp"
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

/// Modulation automation in the renderer's timeline (ms from the request start), 0..100.
std::vector<lt_curve_point> modulationCurveForRender(const ResampleRequest& req) {
    std::vector<lt_curve_point> out;
    for (const auto& pt : req.modulationCurve) {
        const double t = pt.offsetMs - req.curveOffsetMs;
        if (!out.empty() && t <= out.back().time_ms) continue;
        out.push_back(lt_curve_point{t, std::clamp(pt.value, 0.0, 100.0)});
    }
    return out;
}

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
    const std::vector<lt_curve_point> modCurve = modulationCurveForRender(req);
    if (!modCurve.empty()) {
        opts.modulation_curve = modCurve.data();
        opts.modulation_curve_count = static_cast<uint32_t>(modCurve.size());
    }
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
        // Fall back to PSOLA without the stretch ceiling: with it, PSOLA would delegate straight
        // back to this function and recurse forever (BuiltinResampler -> Tainah -> BuiltinResampler).
        ResampleRequest unlimited = req;
        unlimited.maxStretch = 0.0;
        return BuiltinResampler().resample(unlimited);
    }

    IntensityGain intensity(req);
    std::vector<float> out;
    if (static_cast<int>(pcm.sample_rate) == req.outSampleRate || pcm.sample_rate == 0) {
        out.resize(static_cast<size_t>(pcm.length));
        for (size_t i = 0; i < out.size(); ++i) {
            out[i] = static_cast<float>(std::clamp(pcm.samples[i] * intensity.at(i, req.outSampleRate), -0.98, 0.98));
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
            out[i] = static_cast<float>(std::clamp(s * intensity.at(i, req.outSampleRate), -0.98, 0.98));
        }
    }

    lt_pcm_free(&pcm);
    return out;
}

std::vector<float> BuiltinResampler::resample(const ResampleRequest& req) const {
    if (!req.wav || req.wav->samples.size() < 64 || req.wav->sampleRate <= 0 || req.outSampleRate <= 0) return {};

    // Pitch-synchronous TD-PSOLA. Grains are cut around glottal pitch marks of the source
    // (two source periods long) and re-spaced at the target period, so the pitch changes
    // while the spectral envelope (formants) stays put. Unvoiced parts are copied with
    // plain 50%-overlap grains taken at the mapped source position.
    const core::WavData& wav = *req.wav;
    const std::vector<float>& x = wav.samples;
    const int sr = wav.sampleRate;
    const long long totalIn = static_cast<long long>(x.size());
    const core::ParsedFlags flags = core::parseFlags("", req.flags);
    const EffectiveOtoParams eff = computeEffectiveOto(req.oto, req.stpMs, x.size(), sr);

    const double offsetIdx = std::clamp(eff.effOffsetMs * sr / 1000.0, 0.0, double(totalIn - 1));
    const double consonantEnd = std::clamp((eff.effOffsetMs + eff.effConsonantMs) * sr / 1000.0, offsetIdx, double(totalIn));
    double cutoffD = double(totalIn);
    if (eff.effCutoffMs < 0.0) cutoffD = (eff.effOffsetMs - eff.effCutoffMs) * sr / 1000.0;
    else if (eff.effCutoffMs > 0.0) cutoffD = double(totalIn) - eff.effCutoffMs * sr / 1000.0;
    const double cutoffIdx = std::clamp(cutoffD, consonantEnd, double(totalIn));

    // --- Source F0 per sample (0 = unvoiced), from the .frq table.
    const core::FrqData* frq = req.frq.get();
    auto srcF0At = [&](double pos) -> double {
        if (!frq || frq->f0.empty()) return 0.0;
        const double spf = std::max(1, frq->samplesPerFrq);
        const size_t frame = std::min(frq->f0.size() - 1, static_cast<size_t>(std::max(0.0, pos) / spf));
        const double f = frq->f0[frame];
        return (f >= 50.0 && f <= 1200.0) ? f : 0.0;
    };

    // --- Pitch marks over the usable region: aligned to the positive peak of each period.
    const long long regionStart = static_cast<long long>(offsetIdx);
    const long long regionEnd = static_cast<long long>(cutoffIdx);
    std::vector<long long> marks;      // voiced marks only
    {
        long long pos = regionStart;
        while (pos < regionEnd) {
            const double f0 = srcF0At(static_cast<double>(pos));
            if (f0 <= 0.0) { pos += std::max(1, sr / 400); continue; }
            const double period = sr / f0;
            long long lo, hi;
            if (marks.empty() || pos - marks.back() > 2 * period) {
                lo = pos; hi = pos + static_cast<long long>(period);
            } else {
                const long long pred = marks.back() + static_cast<long long>(std::llround(period));
                lo = pred - static_cast<long long>(period * 0.25);
                hi = pred + static_cast<long long>(period * 0.25);
            }
            lo = std::max(lo, regionStart); hi = std::min(hi, regionEnd - 1);
            if (hi <= lo) break;
            long long best = lo;
            for (long long i = lo; i <= hi; ++i) if (x[static_cast<size_t>(i)] > x[static_cast<size_t>(best)]) best = i;
            if (!marks.empty() && best <= marks.back()) best = marks.back() + static_cast<long long>(period);
            marks.push_back(best);
            pos = best + static_cast<long long>(period * 0.75);
        }
    }

    // --- Output time -> source position map (computed at the source rate).
    const double durSec = std::max(10.0, req.durationMs) / 1000.0;
    const long long outLenSrc = std::max<long long>(1, std::llround(durSec * sr));
    const double velScale = std::pow(2.0, (100.0 - std::clamp(req.velocity, 0, 200)) / 100.0);
    const double consLenOut = std::min(double(outLenSrc), (consonantEnd - offsetIdx) * velScale);
    const double vowelAvail = cutoffIdx - consonantEnd;
    const double vowelNeeded = std::max(1.0, double(outLenSrc) - consLenOut);
    const double vowelRate = (vowelAvail > 0.0) ? std::min(1.0, vowelAvail / vowelNeeded) : 0.0; // stretch only when needed
    // Heavy stretch makes PSOLA re-read the same grains, which is audible as graininess.
    if (req.maxStretch > 0.0 && vowelRate * req.maxStretch < 1.0) {
        TainahResampler tainah;
        return tainah.resample(req);
    }
    auto srcPosAt = [&](double t) -> double {
        if (t < consLenOut) return offsetIdx + t / velScale;
        return std::min(cutoffIdx - 1.0, consonantEnd + (t - consLenOut) * vowelRate);
    };

    // Formant shift (g flag): positive g reads grains slower -> lower formants.
    const double formantRead = std::pow(2.0, -std::clamp(flags.gender, -100.0, 100.0) / 200.0);
    const double samplesPerMsOut = sr / 1000.0;
    const double hop = std::max(16.0, 0.005 * sr);

    std::vector<double> y(static_cast<size_t>(outLenSrc), 0.0);
    std::vector<double> wsum(static_cast<size_t>(outLenSrc), 0.0);
    auto addGrain = [&](double center, double srcCenter, double halfIn, double gain, bool normalize) {
        // halfIn: half window length in source samples; the grain occupies halfIn/formantRead output samples.
        const double halfOut = halfIn / formantRead;
        const long long k0 = static_cast<long long>(std::floor(center - halfOut));
        const long long k1 = static_cast<long long>(std::ceil(center + halfOut));
        for (long long n = std::max(0LL, k0); n <= std::min(outLenSrc - 1, k1); ++n) {
            const double d = (double(n) - center) / halfOut;
            if (d <= -1.0 || d >= 1.0) continue;
            const double w = 0.5 * (1.0 + std::cos(kPi * d));
            const double si = srcCenter + (double(n) - center) * formantRead;
            if (si < 0.0 || si >= double(totalIn - 1)) continue;
            const size_t i0 = static_cast<size_t>(si);
            const double fr = si - double(i0);
            const double s = x[i0] * (1.0 - fr) + x[i0 + 1] * fr;
            y[static_cast<size_t>(n)] += s * w * gain;
            if (normalize) wsum[static_cast<size_t>(n)] += w;
        }
    };

    double t = 0.0;
    while (t < double(outLenSrc)) {
        const double s = srcPosAt(t);
        const double srcF0 = srcF0At(s);
        // Nearest voiced mark to the mapped position (only if it is really close).
        const long long* nearest = nullptr;
        if (srcF0 > 0.0 && !marks.empty()) {
            auto it = std::lower_bound(marks.begin(), marks.end(), static_cast<long long>(s));
            const long long* cand = nullptr;
            double bestD = 1e18;
            for (auto c : {it, it == marks.begin() ? it : it - 1}) {
                if (c == marks.end()) continue;
                const double dd = std::abs(double(*c) - s);
                if (dd < bestD) { bestD = dd; cand = &*c; }
            }
            if (cand && bestD <= 1.5 * sr / srcF0) nearest = cand;
        }
        if (nearest) {
            const double srcPeriod = sr / srcF0;
            const double cents = samplePitchCurveCents(req.pitchCurveCents, t / samplesPerMsOut);
            const double dstF0 = std::clamp(midiToFreq(req.targetNoteNum + cents / 100.0), 40.0, 2000.0);
            const double dstPeriod = sr / dstF0;
            // Grain density changes the output power by srcPeriod/dstPeriod; compensate in power
            // terms so loudness does not follow pitch.
            const double gain = std::sqrt(std::clamp(dstPeriod / (srcPeriod / formantRead), 0.25, 4.0));
            addGrain(t, double(*nearest), srcPeriod, gain, false);
            t += dstPeriod;
        } else {
            addGrain(t, s, hop, 1.0, true);
            t += hop;
        }
    }
    // Unvoiced grains are hop-spaced Hann windows (sum ~1); normalize only where they dominate.
    for (size_t i = 0; i < y.size(); ++i) {
        if (wsum[i] > 1.0) y[i] /= wsum[i];
    }

    // --- Convert to the output rate if needed.
    const size_t outCount = static_cast<size_t>(std::max<long long>(1, std::llround(durSec * req.outSampleRate)));
    std::vector<float> out(outCount, 0.0f);
    const double ratio = double(sr) / req.outSampleRate;
    for (size_t i = 0; i < outCount; ++i) {
        const double si = i * ratio;
        const size_t i0 = std::min(y.size() - 1, static_cast<size_t>(si));
        const size_t i1 = std::min(y.size() - 1, i0 + 1);
        const double fr = std::clamp(si - double(i0), 0.0, 1.0);
        out[i] = static_cast<float>(y[i0] * (1.0 - fr) + y[i1] * fr);
    }

    IntensityGain intensity(req);
    const double breathMix = std::clamp(flags.breathiness / 100.0, 0.0, 1.0) * 0.15;
    uint32_t rng = 0x9E3779B9u;
    for (size_t i = 0; i < outCount; ++i) {
        const double sample = out[i] + nextNoise(rng) * breathMix * std::abs(out[i]);
        out[i] = static_cast<float>(std::clamp(sample * intensity.at(i, req.outSampleRate), -0.98, 0.98));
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
    const fs::path tempOut = core::uniqueTempPath("resamp_", ".wav");
    if (tempOut.empty()) return {};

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
