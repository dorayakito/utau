// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
// Adapters for the classic engines in src/classic (world4utau and macres).
#include "audio/DspUtils.hpp"
#include "audio/RateConverter.hpp"
#include "audio/Resampler.hpp"
#include "audio/ResamplerInternal.hpp"
#include "classic/macres.hpp"
#include "classic/w4u.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <list>
#include <mutex>
#include <optional>
#include <string>

namespace utau::audio {

/// Analyses by recording and key, most recently used first. An analysis is made once even when
/// several notes ask for it at the same time.
template <typename Analysis>
class AnalysisCache {
public:
    struct Entry {
        std::weak_ptr<const core::WavData> wav;
        std::string key;
        std::once_flag once;
        Analysis analysis;
        int sampleRate = 0;
        std::vector<float> converted; ///< Only when the engine cannot use the recording's own rate

        std::span<const float> samples(const core::WavData& original) const {
            return converted.empty() ? std::span<const float>(original.samples) : std::span<const float>(converted);
        }
    };

    template <typename Analyze>
    std::shared_ptr<const Entry> get(const std::shared_ptr<const core::WavData>& wav, const std::string& key,
                                     Analyze&& analyze) {
        std::shared_ptr<Entry> entry = find(wav, key);
        std::call_once(entry->once, [&] {
            entry->sampleRate = wav->sampleRate;
            if (wav->sampleRate < 16000 || wav->sampleRate > 48000) {
                entry->sampleRate = 44100;
                entry->converted = convertRate(std::span<const float>(wav->samples), wav->sampleRate, 44100);
            }
            entry->analysis = analyze(entry->samples(*wav), entry->sampleRate);
        });
        return entry;
    }

private:
    static constexpr size_t kMaxEntries = 256;

    std::shared_ptr<Entry> find(const std::shared_ptr<const core::WavData>& wav, const std::string& key) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_entries.remove_if([](const std::shared_ptr<Entry>& e) { return e->wav.expired(); });
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if ((*it)->key == key && (*it)->wav.lock() == wav) {
                m_entries.splice(m_entries.begin(), m_entries, it);
                return m_entries.front();
            }
        }
        auto entry = std::make_shared<Entry>();
        entry->wav = wav;
        entry->key = key;
        m_entries.push_front(entry);
        if (m_entries.size() > kMaxEntries) m_entries.pop_back();
        return entry;
    }

    std::mutex m_mutex;
    std::list<std::shared_ptr<Entry>> m_entries;
};

namespace {

/// Value of a flag, or nullopt when absent. "M" + letter belongs to Moresampler and is skipped.
/// A flag without a number reads as 0.
std::optional<double> classicFlag(const std::string& flags, char key) {
    for (size_t i = 0; i < flags.size(); ++i) {
        if (flags[i] == key && (i == 0 || flags[i - 1] != 'M')) {
            return std::strtod(flags.c_str() + i + 1, nullptr);
        }
    }
    return std::nullopt;
}

double flagOr(const std::string& flags, char key, double fallback, double low, double high) {
    return std::clamp(classicFlag(flags, key).value_or(fallback), low, high);
}

double targetHz(const ResampleRequest& req) {
    const double tenCents = flagOr(req.flags, 't', 0.0, -1200.0, 1200.0);
    return midiToFreq(req.targetNoteNum) * std::pow(2.0, tenCents / 120.0);
}

double modulationAt(const ResampleRequest& req, double ms) {
    const auto& points = req.modulationCurve;
    if (points.empty()) return std::clamp(req.modulation, 0, 200);
    const double at = ms + req.curveOffsetMs;
    const auto next = std::find_if(points.begin(), points.end(), [at](const auto& p) { return p.offsetMs > at; });
    if (next == points.begin()) return std::clamp(points.front().value, 0.0, 100.0);
    if (next == points.end()) return std::clamp(points.back().value, 0.0, 100.0);
    const auto& a = *(next - 1);
    const double f = (at - a.offsetMs) / std::max(1e-6, next->offsetMs - a.offsetMs);
    return std::clamp(a.value + (next->value - a.value) * f, 0.0, 100.0);
}

bool usable(const ResampleRequest& req) {
    return req.wav && req.wav->samples.size() >= 64 && req.wav->sampleRate > 0 && req.outSampleRate > 0;
}

/// Converts to the output rate and applies the note's intensity.
std::vector<float> finish(const ResampleRequest& req, const std::vector<double>& y, int sampleRate, double durationMs) {
    const size_t length = std::max<size_t>(1, static_cast<size_t>(std::llround(durationMs * req.outSampleRate / 1000.0)));
    std::vector<float> out = convertRate(std::span<const double>(y), sampleRate, req.outSampleRate, length);
    IntensityGain intensity(req);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<float>(std::clamp(out[i] * intensity.at(i, req.outSampleRate), -0.98, 0.98));
    }
    return out;
}

} // namespace

W4uResampler::W4uResampler() : m_cache(std::make_unique<AnalysisCache<classic::w4u::Analysis>>()) {}
W4uResampler::~W4uResampler() = default;

std::vector<float> W4uResampler::resample(const ResampleRequest& req) const {
    if (!usable(req)) return {};
    const EffectiveOtoParams eff = computeEffectiveOto(req.oto, req.stpMs, req.wav->samples.size(), req.wav->sampleRate);
    const auto source = m_cache->get(req.wav, {}, [](std::span<const float> x, int sampleRate) {
        return classic::w4u::analyze(x, sampleRate);
    });

    classic::w4u::Options o;
    o.offsetMs = eff.effOffsetMs;
    o.consonantMs = eff.effConsonantMs;
    o.cutoffMs = eff.effCutoffMs;
    o.durationMs = std::max(10.0, req.durationMs);
    o.velocity = std::clamp(req.velocity, 0, 200);
    o.targetHz = targetHz(req);
    o.gender = flagOr(req.flags, 'g', 0.0, -100.0, 100.0);
    o.peakCompressor = flagOr(req.flags, 'P', 86.0, 0.0, 100.0);
    o.pitchCents = [&req](double ms) { return samplePitchCurveCents(req.pitchCurveCents, ms); };
    o.modulation = [&req](double ms) { return modulationAt(req, ms); };
    const std::vector<double> y = classic::w4u::render(source->analysis, source->samples(*req.wav), o);
    if (y.empty()) return TainahResampler().resample(req);
    return finish(req, y, source->sampleRate, o.durationMs);
}

MacresResampler::MacresResampler() : m_cache(std::make_unique<AnalysisCache<classic::macres::Analysis>>()) {}
MacresResampler::~MacresResampler() = default;

std::vector<float> MacresResampler::resample(const ResampleRequest& req) const {
    if (!usable(req)) return {};
    const EffectiveOtoParams eff = computeEffectiveOto(req.oto, req.stpMs, req.wav->samples.size(), req.wav->sampleRate);

    using classic::macres::F0Source;
    classic::macres::AnalysisOptions ao;
    ao.offsetMs = eff.effOffsetMs;
    ao.cutoffMs = eff.effCutoffMs;
    // W: below 0 = unvoiced, 50 to 1000 = that frequency; the program ignores 1 to 49.
    const double forced = flagOr(req.flags, 'W', 0.0, -1.0, 1000.0);
    if (forced < 0.0 || forced >= 50.0) {
        ao.f0Source = F0Source::Constant;
        ao.constantF0 = std::max(0.0, forced);
    } else if (classicFlag(req.flags, 'f') && req.frq && !req.frq->f0.empty()) {
        ao.f0Source = F0Source::Given;
        ao.givenF0 = [&frq = *req.frq, rate = req.wav->sampleRate](double ms) {
            const double frame = std::max(0.0, ms) * rate / 1000.0 / std::max(1, frq.samplesPerFrq);
            return frq.f0[std::min(frq.f0.size() - 1, static_cast<size_t>(frame + 0.5))];
        };
    } else if (classicFlag(req.flags, 'm').value_or(0.0) == 1.0) {
        ao.f0Source = F0Source::Dio;
    }
    const std::string key = std::to_string(ao.offsetMs) + "|" + std::to_string(ao.cutoffMs) + "|" +
                            std::to_string(static_cast<int>(ao.f0Source)) + "|" + std::to_string(ao.constantF0);
    const auto source = m_cache->get(req.wav, key, [&ao](std::span<const float> x, int sampleRate) {
        return classic::macres::analyze(x, sampleRate, ao);
    });

    classic::macres::Options o;
    o.consonantMs = eff.effConsonantMs;
    o.durationMs = std::max(10.0, req.durationMs);
    o.velocity = std::clamp(req.velocity, 0, 200);
    o.targetHz = targetHz(req);
    o.gender = flagOr(req.flags, 'g', 0.0, -100.0, 100.0);
    o.breath = flagOr(req.flags, 'B', 50.0, 0.0, 100.0);
    o.consonantGain = flagOr(req.flags, 'b', 0.0, 0.0, 100.0);
    o.pitchVolume = flagOr(req.flags, 'A', 0.0, 0.0, 100.0);
    o.strength = flagOr(req.flags, 'O', 0.0, -100.0, 100.0);
    o.stretch = classicFlag(req.flags, 'e').has_value();
    o.pitchCents = [&req](double ms) { return samplePitchCurveCents(req.pitchCurveCents, ms); };
    o.modulation = [&req](double ms) { return modulationAt(req, ms); };
    const std::vector<double> y = classic::macres::render(source->analysis, source->samples(*req.wav), o);
    if (y.empty()) {
        ResampleRequest same = req;
        same.levelVoice = false; // macres does not even out the volume either
        return TainahResampler().resample(same);
    }
    return finish(req, y, source->sampleRate, o.durationMs);
}

} // namespace utau::audio
