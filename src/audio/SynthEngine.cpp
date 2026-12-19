// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/DspUtils.hpp"
#include "audio/SynthEngine.hpp"
#include "audio/SynthInternal.hpp"
#include "core/Vibrato.hpp"
#include "core/JapanesePhonemizer.hpp"
#include "core/PitchCurve.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <future>
#include <sstream>
#include <thread>

namespace utau::audio {

using namespace detail;

namespace {

void applyEdgeFades(std::vector<float>& samples, int sampleRate, double fadeMs = 3.0) {
    if (samples.size() <= 64 || sampleRate <= 0) return;
    const size_t fadeSamples = std::min(
        samples.size() / 4,
        static_cast<size_t>(std::max<int64_t>(1, std::llround((fadeMs / 1000.0) * sampleRate))));
    for (size_t i = 0; i < fadeSamples; ++i) {
        const float g = static_cast<float>(i) / static_cast<float>(fadeSamples);
        samples[i] *= g;
        samples[samples.size() - 1 - i] *= g;
    }
}

std::string makeCacheKey(const std::string& resamplerName, const ResampleRequest& req) {
    uint64_t pitchHash = 14695981039346656037ULL;
    for (int c : req.pitchCurveCents) {
        pitchHash ^= static_cast<uint64_t>(c + 4096);
        pitchHash *= 1099511628211ULL;
    }
    uint64_t curveHash = 14695981039346656037ULL;
    for (const auto* curve : {&req.intensityCurve, &req.modulationCurve}) {
        for (const auto& pt : *curve) {
            curveHash ^= static_cast<uint64_t>(std::llround(pt.offsetMs * 10.0) + 1000000007LL);
            curveHash *= 1099511628211ULL;
            curveHash ^= static_cast<uint64_t>(std::llround(pt.value * 100.0) + 1000000007LL);
            curveHash *= 1099511628211ULL;
        }
        curveHash ^= 0xffULL;
        curveHash *= 1099511628211ULL;
    }
    std::ostringstream os;
    os << resamplerName << "|" << req.wavPath << "|" << req.oto.alias << "|"
       << req.oto.offsetMs << "|" << req.oto.consonantMs << "|" << req.oto.cutoffMs << "|"
       << req.targetNoteNum << "|" << req.outSampleRate << "|"
       << static_cast<int64_t>(std::llround(req.durationMs * 10.0)) << "|"
       << static_cast<int>(std::round(req.tempo * 10.0)) << "|"
       << req.velocity << "|" << req.intensity << "|" << req.modulation << "|"
       << req.flags << "|" << req.stpMs << "|" << req.f0Method << "|" << req.maxStretch << "|" << pitchHash << "|"
       << curveHash << "|" << std::llround(req.curveOffsetMs * 100.0);
    return os.str();
}

/// Automation curve of an item, on its first note's timeline: that note's own curve, or, when "+"
/// notes extend it with other values, all of them in sequence with short ramps in between.
std::vector<core::ValuePoint> itemCurve(const std::vector<core::Note>& sorted, const ScheduledNote& s,
                                        std::vector<core::ValuePoint> core::Note::*curve, int core::Note::*value) {
    const core::Note& head = sorted[s.origIdx];
    const bool uniform = std::all_of(s.tied.begin(), s.tied.end(), [&](const TiedPart& t) {
        return (head.*curve).empty() && (sorted[t.origIdx].*curve).empty() && sorted[t.origIdx].*value == head.*value;
    });
    if (uniform) return head.*curve;

    constexpr double kHalfRampMs = 10.0;
    std::vector<core::ValuePoint> out;
    for (size_t j = 0; j <= s.tied.size(); ++j) {
        const core::Note& n = j == 0 ? head : sorted[s.tied[j - 1].origIdx];
        const double begin = j == 0 ? 0.0 : (s.tied[j - 1].nominalStartSec - s.nominalStartSec) * 1000.0;
        const double end = j < s.tied.size() ? (s.tied[j].nominalStartSec - s.nominalStartSec) * 1000.0 : s.durSec * 1000.0;
        const double ramp = std::clamp((end - begin) / 4.0, 0.0, kHalfRampMs);
        const double lo = begin + (j > 0 ? ramp : 0.0);
        const double hi = std::max(lo, end - (j < s.tied.size() ? ramp : 0.0));
        const auto& pts = n.*curve;
        out.push_back({lo, pts.empty() ? static_cast<double>(n.*value) : pts.front().value});
        for (const auto& pt : pts) out.push_back({std::clamp(begin + pt.offsetMs, lo, hi), pt.value});
        out.push_back({hi, pts.empty() ? static_cast<double>(n.*value) : pts.back().value});
    }
    return out;
}

/// Envelope of an item: the attack of its first note and the release of its last one.
core::Envelope itemEnvelope(const std::vector<core::Note>& sorted, const ScheduledNote& s) {
    core::Envelope env = sorted[s.origIdx].envelope;
    if (!s.tied.empty()) {
        const core::Envelope& last = sorted[s.tied.back().origIdx].envelope;
        env.p3 = last.p3;
        env.v3 = last.v3;
        env.p4 = last.p4;
        env.v4 = last.v4;
    }
    return env;
}

} // namespace

SynthEngine::SynthEngine()
    : m_resampler(std::make_shared<TainahResampler>()),
      m_wavtool(std::make_shared<BuiltinWavtool>()) {}

void SynthEngine::setResampler(std::shared_ptr<IResampler> resampler) {
    m_resampler = resampler ? std::move(resampler) : std::make_shared<TainahResampler>();
    clearCache();
}

std::string SynthEngine::resamplerName() const {
    return m_resampler ? m_resampler->name() : "None";
}

void SynthEngine::setWavtool(std::shared_ptr<IWavtool> wavtool) {
    m_wavtool = wavtool ? std::move(wavtool) : std::make_shared<BuiltinWavtool>();
}

std::string SynthEngine::wavtoolName() const {
    return m_wavtool ? m_wavtool->name() : "None";
}

void SynthEngine::clearCache() {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    m_noteCache.clear();
    m_noteCacheOrder.clear();
    m_noteCacheBytes = 0;
}

size_t SynthEngine::cacheMemoryBytes() const {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    size_t total = 0;
    for (const auto& [key, samples] : m_noteCache) total += key.size() + samples.capacity() * sizeof(float);
    return total;
}

namespace {

/// Notes the resampler will process for these tracks (rests excluded, notes ending before
/// `startTick` skipped). Precomputed so multitrack progress never moves backwards.
int countRenderableNotes(const std::vector<const core::Track*>& tracks, int startTick) {
    int count = 0;
    for (const auto* t : tracks) {
        for (const auto& n : t->notes) {
            if (n.lyric == "R" || n.lyric == "r") continue;
            if (n.startTick + n.lengthTicks <= startTick) continue;
            ++count;
        }
    }
    return count;
}

std::vector<const core::Track*> audibleTracks(const core::Project& project) {
    bool anySolo = false;
    for (const auto& t : project.tracks) anySolo = anySolo || t.solo;
    std::vector<const core::Track*> out;
    for (const auto& t : project.tracks) {
        if (t.muted || (anySolo && !t.solo) || t.notes.empty()) continue;
        out.push_back(&t);
    }
    return out;
}

void beginProgress(RenderProgress* progress, const std::vector<const core::Track*>& tracks, int startTick) {
    if (!progress) return;
    progress->done.store(0, std::memory_order_relaxed);
    progress->setCurrentAlias("");
    progress->total.store(countRenderableNotes(tracks, startTick), std::memory_order_relaxed);
}

void finishProgress(RenderProgress* progress) {
    if (progress) progress->done.store(progress->total.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

} // namespace

RenderResult SynthEngine::renderProject(const core::Project& project, VoicebankCache& cache, int startTick,
                                        RenderProgress* progress) const {
    beginProgress(progress, audibleTracks(project), startTick);
    RenderResult master;
    master.sampleRate = kDefaultSampleRate;
    master.channels = 2;

    bool anySolo = false;
    for (const auto& t : project.tracks) {
        if (t.solo) {
            anySolo = true;
            break;
        }
    }

    for (const auto& t : project.tracks) {
        if (t.muted || (anySolo && !t.solo) || t.notes.empty()) continue;
        const std::string flags = t.globalFlags.empty() ? project.globalFlags : t.globalFlags;
        const RenderResult sub = renderTrack(project, t.notes, flags, cache, startTick, nullptr, nullptr, progress);
        if (sub.samples.size() * 2 > master.samples.size()) {
            master.samples.resize(sub.samples.size() * 2, 0.0f);
        }
        const float vol = static_cast<float>(std::clamp(t.volume, 0.0, 2.0));
        const double pan = std::clamp(t.pan, -1.0, 1.0);
        const float gainL = vol * static_cast<float>(pan <= 0.0 ? 1.0 : (1.0 - pan));
        const float gainR = vol * static_cast<float>(pan >= 0.0 ? 1.0 : (1.0 + pan));
        for (size_t i = 0; i < sub.samples.size(); ++i) {
            const float s = sub.samples[i];
            master.samples[i * 2] = std::clamp(master.samples[i * 2] + s * gainL, -0.98f, 0.98f);
            master.samples[i * 2 + 1] = std::clamp(master.samples[i * 2 + 1] + s * gainR, -0.98f, 0.98f);
        }
    }
    finishProgress(progress);
    return master;
}

bool SynthEngine::renderProjectStreaming(
    const core::Project& project, VoicebankCache& cache, int startTick,
    const std::atomic<bool>& cancelFlag,
    const std::function<void(std::vector<float>&& stereoSamples)>& onChunk,
    RenderProgress* progress) const {
    if (!onChunk) return false;
    beginProgress(progress, audibleTracks(project), startTick);

    std::vector<const core::Track*> activeTracks;
    bool anySolo = false;
    for (const auto& t : project.tracks) {
        if (t.solo) {
            anySolo = true;
            break;
        }
    }
    for (const auto& t : project.tracks) {
        if (t.muted || (anySolo && !t.solo) || t.notes.empty()) continue;
        activeTracks.push_back(&t);
    }

    auto emitStereoSlice = [&](const std::vector<float>& mono, size_t fromFrame, size_t toFrame,
                               double volume, double pan) {
        if (toFrame <= fromFrame) return;
        const float vol = static_cast<float>(std::clamp(volume, 0.0, 2.0));
        const double clampedPan = std::clamp(pan, -1.0, 1.0);
        const float gainL = vol * static_cast<float>(clampedPan <= 0.0 ? 1.0 : (1.0 - clampedPan));
        const float gainR = vol * static_cast<float>(clampedPan >= 0.0 ? 1.0 : (1.0 + clampedPan));

        std::vector<float> stereo((toFrame - fromFrame) * 2);
        for (size_t i = fromFrame; i < toFrame; ++i) {
            const float s = mono[i];
            const size_t outIdx = (i - fromFrame) * 2;
            stereo[outIdx] = std::clamp(s * gainL, -0.98f, 0.98f);
            stereo[outIdx + 1] = std::clamp(s * gainR, -0.98f, 0.98f);
        }
        onChunk(std::move(stereo));
    };

    // Fast streaming path for a single active track
    if (activeTracks.size() == 1) {
        const auto& notes = activeTracks[0]->notes;
        const std::string flags = activeTracks[0]->globalFlags.empty()
            ? project.globalFlags : activeTracks[0]->globalFlags;
        const double volume = activeTracks[0]->volume;
        const double pan = activeTracks[0]->pan;

        size_t emittedFrames = 0;
        const std::function<void(size_t, const std::vector<float>&)> safeCb =
            [&](size_t safeFrames, const std::vector<float>& monoBuf) {
                if (cancelFlag.load(std::memory_order_acquire)) return;
                const size_t clampedSafe = std::min(safeFrames, monoBuf.size());
                if (clampedSafe > emittedFrames) {
                    emitStereoSlice(monoBuf, emittedFrames, clampedSafe, volume, pan);
                    emittedFrames = clampedSafe;
                }
            };

        const RenderResult tr = renderTrack(project, notes, flags, cache, startTick, &cancelFlag, &safeCb, progress);
        if (cancelFlag.load(std::memory_order_acquire)) return false;
        if (tr.samples.size() > emittedFrames) {
            emitStereoSlice(tr.samples, emittedFrames, tr.samples.size(), volume, pan);
        }
        finishProgress(progress);
        return true;
    }

    // Multitrack path: render tracks with cancellation checks, then stream stereo mix in chunks
    if (activeTracks.empty()) {
        finishProgress(progress);
        return true;
    }
    std::vector<float> master;
    for (const auto* t : activeTracks) {
        if (cancelFlag.load(std::memory_order_acquire)) return false;
        const std::string flags = t->globalFlags.empty() ? project.globalFlags : t->globalFlags;
        const RenderResult sub = renderTrack(project, t->notes, flags, cache, startTick, &cancelFlag, nullptr, progress);
        if (cancelFlag.load(std::memory_order_acquire)) return false;
        if (sub.samples.size() * 2 > master.size()) {
            master.resize(sub.samples.size() * 2, 0.0f);
        }
        const float vol = static_cast<float>(std::clamp(t->volume, 0.0, 2.0));
        const double p = std::clamp(t->pan, -1.0, 1.0);
        const float gainL = vol * static_cast<float>(p <= 0.0 ? 1.0 : (1.0 - p));
        const float gainR = vol * static_cast<float>(p >= 0.0 ? 1.0 : (1.0 + p));
        for (size_t i = 0; i < sub.samples.size(); ++i) {
            const float s = sub.samples[i];
            master[i * 2] = std::clamp(master[i * 2] + s * gainL, -0.98f, 0.98f);
            master[i * 2 + 1] = std::clamp(master[i * 2 + 1] + s * gainR, -0.98f, 0.98f);
        }
    }
    if (!master.empty()) {
        onChunk(std::move(master));
    }
    finishProgress(progress);
    return true;
}


RenderResult SynthEngine::renderTrack(
    const core::Project& project, const std::vector<core::Note>& trackNotes,
    const std::string& trackFlags, VoicebankCache& cache, int startTick,
    const std::atomic<bool>* cancelFlag,
    const std::function<void(size_t safeFrames, const std::vector<float>& monoBuf)>* onSafeFrames,
    RenderProgress* progress) const {
    RenderResult res;
    res.sampleRate = kDefaultSampleRate;
    if (trackNotes.empty()) return res;

    // Keep sorted unfiltered (retaining "R"/"r" and earlier notes) so Mode2 auto-portamento
    // in core::evaluatePitchAtTime(sorted, origIdx, ...) sees accurate neighbors and rests.
    std::vector<core::Note> sorted = trackNotes;
    std::stable_sort(sorted.begin(), sorted.end(), [](const core::Note& a, const core::Note& b) {
        return a.startTick < b.startTick;
    });

    const double originSec = ticksToSeconds(std::max(0, startTick), project.tempo);

    std::vector<ScheduledNote> sched = buildSchedule(project, sorted, cache, startTick, originSec, m_minCrossfadeSec);
    if (sched.empty()) return res;

    int maxEndTick = 0;
    for (const auto& n : sorted) {
        maxEndTick = std::max(maxEndTick, n.startTick + n.lengthTicks);
    }
    double maxActualEndSec = 0.0;
    for (const auto& s : sched) {
        maxActualEndSec = std::max(maxActualEndSec, s.actualEndSec);
    }
    const double totalSec = std::max(
        0.5,
        std::max(ticksToSeconds(maxEndTick, project.tempo) + 0.5 - originSec, maxActualEndSec + 0.5));
    res.samples.assign(static_cast<size_t>(totalSec * res.sampleRate), 0.0f);

    auto fadeOutPrevTail = [&](size_t endSample) {
        const size_t safeEnd = std::min(endSample, res.samples.size());
        const size_t fadeLen = std::min<size_t>(
            safeEnd,
            static_cast<size_t>(std::max<int64_t>(1, std::llround(0.005 * res.sampleRate))));
        if (fadeLen > 0 && safeEnd >= fadeLen) {
            const size_t fadeStart = safeEnd - fadeLen;
            for (size_t i = 0; i < fadeLen; ++i) {
                const double w = static_cast<double>(fadeLen - 1 - i) / static_cast<double>(fadeLen);
                res.samples[fadeStart + i] = static_cast<float>(res.samples[fadeStart + i] * w);
            }
        }
    };

    auto makeRequest = [&](const ScheduledNote& s, double phaseMarginMs) {
        const auto& note = sorted[s.origIdx];
        const double neededDurSec = std::max(0.01, s.actualEndSec - s.actualStartSec);
        ResampleRequest req;
        req.wavPath = cache.resolveWavPath(s.oto->wavFile);
        req.wav = s.wav;
        req.frq = cache.getFrq(s.oto->wavFile, *s.wav);
        req.oto = *s.oto;
        req.targetNoteNum = note.noteNum;
        req.durationMs = neededDurSec * 1000.0 + phaseMarginMs;
        req.velocity = note.velocity;
        req.intensity = note.intensity;
        req.modulation = note.modulation;
        req.intensityCurve = itemCurve(sorted, s, &core::Note::intensityCurve, &core::Note::intensity);
        req.modulationCurve = itemCurve(sorted, s, &core::Note::modulationCurve, &core::Note::modulation);
        // Request time 0 is the item's actual start; note time 0 is its nominal start.
        req.curveOffsetMs = (s.actualStartSec - s.nominalStartSec) * 1000.0;
        req.flags = trackFlags + note.flags;
        req.tempo = s.noteTempo;
        req.stpMs = note.stpMs + s.stpExtraMs;
        req.outSampleRate = res.sampleRate;
        req.f0Method = m_f0Method;
        req.maxStretch = m_maxPsolaStretch;
        req.pitchCurveCents = buildPitchCurveCents(
            sorted, s.origIdx, originSec + s.actualStartSec,
            neededDurSec + phaseMarginMs / 1000.0, s.noteTempo, project.mode2);
        return req;
    };
    auto cachedNote = [&](const std::string& key, std::vector<float>& out) {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (const auto it = m_noteCache.find(key); it != m_noteCache.end()) {
            out = it->second;
            // Most recently used goes to the back, so eviction takes the stalest note first.
            if (const auto pos = std::find(m_noteCacheOrder.begin(), m_noteCacheOrder.end(), key);
                pos != m_noteCacheOrder.end() && pos + 1 != m_noteCacheOrder.end()) {
                m_noteCacheOrder.erase(pos);
                m_noteCacheOrder.push_back(key);
            }
            return true;
        }
        return false;
    };

    // Parallel prefetch: resample upcoming notes on worker threads (in note order) while the
    // loop below stitches them in sequence. Requests are built here on this thread, since the
    // voicebank cache is not thread-safe. The 22 ms phase margin depends on the stitched result,
    // so it is predicted; a misprediction only means that note is rendered inline instead.
    struct Prefetch { std::string key; ResampleRequest req; std::promise<std::vector<float>> promise; std::future<std::vector<float>> result; };
    std::vector<Prefetch> prefetch;
    std::vector<std::thread> workers;
    std::atomic<size_t> nextPrefetch{0};
    std::atomic<bool> stopPrefetch{false};
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const size_t workerCount = std::min<size_t>(std::min(hw, 8u), sched.size());
    if (m_resampler->supportsParallel() && workerCount > 1) {
        prefetch.resize(sched.size());
        const std::string resName = resamplerName();
        for (size_t k = 0; k < sched.size(); ++k) {
            const auto& s = sched[k];
            if (s.isFallback || s.actualEndSec <= 0.0) continue;
            const bool overlapGuess = k > 0 && sched[k - 1].actualEndSec > std::max(0.0, s.actualStartSec);
            prefetch[k].req = makeRequest(s, overlapGuess ? 22.0 : 0.0);
            prefetch[k].key = makeCacheKey(resName, prefetch[k].req);
            prefetch[k].result = prefetch[k].promise.get_future();
        }
        for (size_t w = 0; w < workerCount; ++w) {
            workers.emplace_back([&]() {
                for (size_t k; (k = nextPrefetch.fetch_add(1)) < prefetch.size();) {
                    auto& p = prefetch[k];
                    if (p.key.empty()) continue;
                    std::vector<float> audio;
                    const bool stop = stopPrefetch.load() || (cancelFlag && cancelFlag->load(std::memory_order_acquire));
                    if (!stop && !cachedNote(p.key, audio)) audio = m_resampler->resample(p.req);
                    p.promise.set_value(std::move(audio));
                }
            });
        }
    }
    struct JoinWorkers {
        std::vector<std::thread>& t; std::atomic<bool>& stop;
        ~JoinWorkers() { stop = true; for (auto& w : t) w.join(); }
    } joinWorkers{workers, stopPrefetch};

    // Audio of one request: from the cache, the prefetch of item `k`, or rendered here.
    auto renderRequest = [&](const ResampleRequest& req, size_t k) {
        std::vector<float> audio;
        const std::string cacheKey = makeCacheKey(resamplerName(), req);
        const bool wasCached = cachedNote(cacheKey, audio);
        if (audio.empty() && k < prefetch.size() && prefetch[k].key == cacheKey) {
            audio = prefetch[k].result.get();
        }
        if (audio.empty()) audio = m_resampler->resample(req);
        if (!wasCached) {
            if (!audio.empty()) {
                std::lock_guard<std::mutex> lock(m_cacheMutex);
                if (const auto old = m_noteCache.find(cacheKey); old != m_noteCache.end()) {
                    m_noteCacheBytes -= old->second.size() * sizeof(float);
                    m_noteCache.erase(old);
                    m_noteCacheOrder.erase(std::find(m_noteCacheOrder.begin(), m_noteCacheOrder.end(), cacheKey));
                }
                m_noteCache.emplace(cacheKey, audio);
                m_noteCacheOrder.push_back(cacheKey);
                m_noteCacheBytes += audio.size() * sizeof(float);
                // Evict least recently used notes until the byte budget holds; the newest note always stays.
                while (m_noteCacheBytes > m_noteCacheLimitBytes && m_noteCacheOrder.size() > 1) {
                    const std::string victim = m_noteCacheOrder.front();
                    m_noteCacheOrder.pop_front();
                    if (const auto v = m_noteCache.find(victim); v != m_noteCache.end()) {
                        m_noteCacheBytes -= v->second.size() * sizeof(float);
                        m_noteCache.erase(v);
                    }
                }
            }
        }
        return audio;
    };

    // Pass 2: Synthesis & Stitching
    size_t prevEndSample = 0;
    bool prevTailUnfaded = false;
    size_t lastNotifiedFrame = 0;
    constexpr size_t kStreamNotifyThreshold = 8192; // ~185 ms at 44.1 kHz

    const int progressBase = progress ? progress->done.load(std::memory_order_relaxed) : 0;
    for (size_t k = 0; k < sched.size(); ++k) {
        if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
            return res;
        }
        const auto& s = sched[k];
        if (progress) {
            progress->done.store(progressBase + static_cast<int>(k), std::memory_order_relaxed);
            progress->setCurrentAlias(s.oto ? s.oto->alias : sorted[s.origIdx].lyric);
        }
        if (s.actualEndSec <= 0.0) {
            if (prevTailUnfaded && prevEndSample > 0) {
                fadeOutPrevTail(prevEndSample);
                prevTailUnfaded = false;
            }
            continue;
        }

        const auto& note = sorted[s.origIdx];
        const core::ParsedFlags flags = core::parseFlags(trackFlags, note.flags);
        const double neededDurSec = std::max(0.01, s.actualEndSec - s.actualStartSec);
        size_t startSample = (s.actualStartSec < 0.0)
            ? 0
            : static_cast<size_t>(std::llround(s.actualStartSec * res.sampleRate));
        const bool overlapsPrev = (prevEndSample > startSample);
        const double phaseMarginMs = (!s.isFallback && overlapsPrev) ? 22.0 : 0.0;
        const double reqStpMs = note.stpMs + s.stpExtraMs;

        std::vector<float> noteAudio;

        if (!s.isFallback) {
            const ResampleRequest req = makeRequest(s, phaseMarginMs);
            noteAudio = renderRequest(req, k);

            // A "+" with flags of its own: the same sound rendered with those flags, faded in where
            // that note starts. Both versions share timing and pitch, so the voice never breaks.
            const std::string* activeFlags = &note.flags;
            std::vector<float> variant;
            const size_t half = static_cast<size_t>(0.015 * res.sampleRate);
            for (const TiedPart& t : s.tied) {
                const std::string& partFlags = sorted[t.origIdx].flags;
                if (partFlags == *activeFlags || noteAudio.empty()) continue;
                activeFlags = &partFlags;
                ResampleRequest partReq = req;
                partReq.flags = trackFlags + partFlags;
                variant = renderRequest(partReq, sched.size());
                const size_t join = static_cast<size_t>(std::max(0.0, t.nominalStartSec - s.actualStartSec) * res.sampleRate);
                const size_t from = join > half ? join - half : 0;
                for (size_t i = from; i < std::min(noteAudio.size(), variant.size()); ++i) {
                    const float w = std::min(1.0f, static_cast<float>(i - from) / static_cast<float>(2 * half));
                    noteAudio[i] += (variant[i] - noteAudio[i]) * w;
                }
            }
        }

        if (noteAudio.empty()) {
            noteAudio = synthFallbackVowel(sorted, s.origIdx, neededDurSec, s.noteTempo, project.mode2, flags, res.sampleRate);
        }

        // Vibrato volume (with volume link) is applied per sample here, after the cache, so the
        // cached render stays valid when only the vibrato settings change.
        for (size_t j = 0; j <= s.tied.size(); ++j) {
            const core::Note& part = j == 0 ? note : sorted[s.tied[j - 1].origIdx];
            if (part.vibratoLengthPct <= 0.0 || part.vibratoVolLinkPct == 0.0) continue;
            const double partStartSec = j == 0 ? s.nominalStartSec : s.tied[j - 1].nominalStartSec;
            const double noteDurSec = ticksToSeconds(part.lengthTicks, part.tempoOverride.value_or(project.tempo));
            const double offsetSec = s.actualStartSec - partStartSec;
            const double rate = static_cast<double>(res.sampleRate);
            const auto indexAt = [&](double sec) {
                return std::min(noteAudio.size(), static_cast<size_t>(std::max(0.0, (sec - s.actualStartSec) * rate)));
            };
            const size_t begin = j == 0 ? 0 : indexAt(partStartSec);
            const size_t end = j < s.tied.size() ? indexAt(s.tied[j].nominalStartSec) : noteAudio.size();
            for (size_t i = begin; i < end; ++i) {
                const double gain = core::evaluateVibrato(part, offsetSec + static_cast<double>(i) / rate, noteDurSec).gain;
                noteAudio[i] = static_cast<float>(noteAudio[i] * gain);
            }
        }

        const double overlapPitch = core::pitchLineAtTime(
            sorted, s.origIdx,
            originSec + std::max(0.0, s.actualStartSec) + 0.5 * s.effOverlapSec,
            s.noteTempo, project.mode2);

        WavtoolSegment seg;
        if (s.actualStartSec < 0.0) {
            const size_t skipSamples = static_cast<size_t>(std::llround(-s.actualStartSec * res.sampleRate));
            if (skipSamples >= noteAudio.size()) {
                if (prevTailUnfaded && prevEndSample > 0) {
                    fadeOutPrevTail(prevEndSample);
                    prevTailUnfaded = false;
                }
                continue;
            }
            startSample = 0;
            seg.audio.assign(noteAudio.begin() + static_cast<ptrdiff_t>(skipSamples), noteAudio.end());
            const size_t targetSamples = static_cast<size_t>(std::llround(s.actualEndSec * res.sampleRate));
            seg.targetSamples = std::min(seg.audio.size(), targetSamples);
            seg.durationSec = static_cast<double>(seg.targetSamples) / static_cast<double>(res.sampleRate);
            seg.stpMs = reqStpMs + static_cast<double>(skipSamples) * 1000.0 / static_cast<double>(res.sampleRate);
        } else {
            seg.audio = std::move(noteAudio);
            const size_t targetSamples = static_cast<size_t>(std::llround(neededDurSec * res.sampleRate));
            seg.targetSamples = std::min(seg.audio.size(), targetSamples);
            seg.durationSec = static_cast<double>(seg.targetSamples) / static_cast<double>(res.sampleRate);
            seg.stpMs = reqStpMs;
        }

        if (seg.targetSamples == 0) {
            if (prevTailUnfaded && prevEndSample > 0) {
                fadeOutPrevTail(prevEndSample);
                prevTailUnfaded = false;
            }
            continue;
        }

        seg.startSample = startSample;
        seg.overlapSec = s.effOverlapSec;
        seg.targetF0Hz = midiToFreq(note.noteNum);
        seg.overlapF0Hz = midiToFreq(overlapPitch);
        seg.envelope = itemEnvelope(sorted, s);
        seg.fadeOutTail = !s.hasNextOverlap;

        m_wavtool->appendSegment(res.samples, prevEndSample, res.sampleRate, seg);
        prevTailUnfaded = !seg.fadeOutTail;

        if (onSafeFrames && *onSafeFrames) {
            const size_t safeFrames = std::min(seg.startSample, res.samples.size());
            if (safeFrames >= lastNotifiedFrame + kStreamNotifyThreshold ||
                (lastNotifiedFrame == 0 && safeFrames > 0)) {
                (*onSafeFrames)(safeFrames, res.samples);
                lastNotifiedFrame = safeFrames;
            }
        }
    }

    if (prevTailUnfaded && prevEndSample > 0) {
        fadeOutPrevTail(prevEndSample);
    }
    if (progress) progress->done.store(progressBase + static_cast<int>(sched.size()), std::memory_order_relaxed);

    return res;
}

std::vector<NoteTiming> SynthEngine::computeNoteTimings(const core::Project& project,
                                                        const std::vector<core::Note>& trackNotes,
                                                        VoicebankCache& cache) const {
    std::vector<core::Note> sorted = trackNotes;
    std::stable_sort(sorted.begin(), sorted.end(), [](const core::Note& a, const core::Note& b) {
        return a.startTick < b.startTick;
    });
    const std::vector<ScheduledNote> sched = buildSchedule(project, sorted, cache, 0, 0.0, m_minCrossfadeSec);

    std::vector<NoteTiming> out;
    out.reserve(sched.size());
    for (size_t k = 0; k < sched.size(); ++k) {
        const auto& s = sched[k];
        NoteTiming t;
        t.noteId = sorted[s.origIdx].id;
        t.nominalStartSec = s.nominalStartSec;
        t.actualStartSec = s.actualStartSec;
        t.actualEndSec = s.actualEndSec;
        t.preutterSec = s.preutterSec;
        t.explicitOverlap = s.overlapExplicit;
        t.overlapSec = s.overlapSec;
        t.stpExtraMs = s.stpExtraMs;
        t.sampled = !s.isFallback;
        if (t.sampled) {
            t.alias = s.oto->alias;
            t.wavFile = s.oto->wavFile;
        }
        for (const TiedPart& part : s.tied) t.tiedNoteIds.push_back(sorted[part.origIdx].id);
        if (k > 0 && sched[k - 1].hasNextOverlap) {
            t.crossfadeInSec = s.effOverlapSec;
            // With "+" notes the fade-out belongs to the last of them.
            const ScheduledNote& p = sched[k - 1];
            t.prevNoteId = sorted[p.tied.empty() ? p.origIdx : p.tied.back().origIdx].id;
        }
        out.push_back(t);
    }
    return out;
}

RenderResult SynthEngine::renderNotePreview(const core::Note& note, const core::Project& project,
                                            VoicebankCache& cache, double maxDurationMs) const {
    RenderResult res;
    res.sampleRate = kDefaultSampleRate;

    core::Note previewNote = note;
    previewNote.startTick = 0;
    const double durSec = std::min(maxDurationMs / 1000.0,
                                   std::max(0.12, ticksToSeconds(note.lengthTicks, project.tempo)));
    const std::vector<core::Note> single{previewNote};
    const core::ParsedFlags flags = core::parseFlags(project.globalFlags, note.flags);

    if (const auto* oto = cache.findOto(note.lyric, note.noteNum)) {
        if (const auto wav = cache.getWav(oto->wavFile)) {
            ResampleRequest req;
            req.wavPath = cache.resolveWavPath(oto->wavFile);
            req.wav = wav;
            req.frq = cache.getFrq(oto->wavFile, *wav);
            req.oto = *oto;
            req.targetNoteNum = note.noteNum;
            req.durationMs = durSec * 1000.0;
            req.velocity = note.velocity;
            req.intensity = note.intensity;
            req.modulation = note.modulation;
            req.intensityCurve = note.intensityCurve;
            req.modulationCurve = note.modulationCurve;
            req.flags = project.globalFlags + note.flags;
            req.tempo = project.tempo;
            req.outSampleRate = res.sampleRate;
            req.f0Method = m_f0Method;
        req.maxStretch = m_maxPsolaStretch;
            res.samples = m_resampler->resample(req);
            applyEdgeFades(res.samples, res.sampleRate);
            return res;
        }
    }

    res.samples = synthFallbackVowel(single, 0, durSec, project.tempo, false, flags, res.sampleRate);
    applyEdgeFades(res.samples, res.sampleRate);
    return res;
}

RenderResult SynthEngine::renderOtoPreview(const core::OtoEntry& oto, const core::WavData& wav,
                                           int targetNoteNum, double durationMs) const {
    RenderResult res;
    res.sampleRate = kDefaultSampleRate;

    ResampleRequest req;
    req.wav = std::make_shared<core::WavData>(wav);
    req.frq = std::make_shared<core::FrqData>(core::generateFrq(wav));
    req.oto = oto;
    req.targetNoteNum = targetNoteNum;
    req.durationMs = durationMs;
    req.outSampleRate = res.sampleRate;

    TainahResampler tainah;
    res.samples = tainah.resample(req);
    applyEdgeFades(res.samples, res.sampleRate);
    return res;
}

} // namespace utau::audio
