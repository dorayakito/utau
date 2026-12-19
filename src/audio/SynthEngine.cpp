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
#include <span>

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

// Most tracks are already ordered. Retain rests and all neighbors for portamento.
const std::vector<core::Note>& orderedNotes(const std::vector<core::Note>& notes, std::vector<core::Note>& copy) {
    const auto byTime = [](const auto& a, const auto& b) { return a.startTick < b.startTick; };
    if (std::is_sorted(notes.begin(), notes.end(), byTime)) return notes;
    copy = notes;
    std::stable_sort(copy.begin(), copy.end(), byTime);
    return copy;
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
    m_noteCache.clear();
}

size_t SynthEngine::cacheMemoryBytes() const {
    return m_noteCache.bytes();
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

// Only limit the final sum. Clipping each layer in turn changes the sound when
// a project is reordered and discards cancellations between voices.
void mixStereo(std::span<float> dst, std::span<const float> mono, const core::Track& track, bool last) {
    const float vol = static_cast<float>(std::clamp(track.volume, 0.0, 2.0));
    const double pan = std::clamp(track.pan, -1.0, 1.0);
    const float left = vol * static_cast<float>(std::min(1.0, 1.0 - pan));
    const float right = vol * static_cast<float>(std::min(1.0, 1.0 + pan));
    for (size_t i = 0; i < mono.size(); ++i) {
        dst[i * 2] += mono[i] * left;
        dst[i * 2 + 1] += mono[i] * right;
    }
    if (last) {
        for (float& sample : dst) sample = std::isfinite(sample) ? std::clamp(sample, -0.98f, 0.98f) : 0.0f;
    }
}

} // namespace

RenderResult SynthEngine::renderMix(const core::Project& project, VoicebankCache& cache, int startTick,
                                    const std::vector<const core::Track*>& tracks, RenderProgress* progress,
                                    const std::atomic<bool>* cancel) const {
    RenderResult master;
    master.channels = 2;
    for (const auto* track : tracks) {
        if (cancel && cancel->load()) return {};
        const auto& flags = track->globalFlags.empty() ? project.globalFlags : track->globalFlags;
        const auto sub = renderTrack(project, track->notes, flags, cache, startTick, cancel, nullptr, progress);
        if (cancel && cancel->load()) return {};
        if (sub.samples.size() * 2 > master.samples.size()) master.samples.resize(sub.samples.size() * 2);
        mixStereo(master.samples, sub.samples, *track, track == tracks.back());
    }
    finishProgress(progress);
    return master;
}

RenderResult SynthEngine::renderProject(const core::Project& project, VoicebankCache& cache, int startTick,
                                        RenderProgress* progress) const {
    const auto tracks = audibleTracks(project);
    beginProgress(progress, tracks, startTick);
    return renderMix(project, cache, startTick, tracks, progress);
}

bool SynthEngine::renderProjectStreaming(
    const core::Project& project, VoicebankCache& cache, int startTick,
    const std::atomic<bool>& cancelFlag,
    const std::function<void(std::vector<float>&& stereoSamples)>& onChunk,
    RenderProgress* progress) const {
    if (!onChunk || cancelFlag.load()) return false;
    const auto activeTracks = audibleTracks(project);
    beginProgress(progress, activeTracks, startTick);

    // Fast streaming path for a single active track
    if (activeTracks.size() == 1) {
        const auto& notes = activeTracks[0]->notes;
        const std::string flags = activeTracks[0]->globalFlags.empty()
            ? project.globalFlags : activeTracks[0]->globalFlags;
        size_t emittedFrames = 0;
        const std::function<void(size_t, const std::vector<float>&)> safeCb =
            [&](size_t safe, const std::vector<float>& mono) {
                safe = std::min(safe, mono.size());
                if (cancelFlag.load() || safe <= emittedFrames) return;
                const auto slice = std::span(mono).subspan(emittedFrames, safe - emittedFrames);
                std::vector<float> stereo(slice.size() * 2);
                mixStereo(stereo, slice, *activeTracks.front(), true);
                onChunk(std::move(stereo));
                emittedFrames = safe;
            };

        const auto tr = renderTrack(project, notes, flags, cache, startTick, &cancelFlag, &safeCb, progress);
        safeCb(tr.samples.size(), tr.samples);
        if (cancelFlag.load()) return false;
        finishProgress(progress);
        return true;
    }

    auto master = renderMix(project, cache, startTick, activeTracks, progress, &cancelFlag);
    if (!cancelFlag.load() && !master.samples.empty()) onChunk(std::move(master.samples));
    return !cancelFlag.load();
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
    std::vector<core::Note> copy;
    const auto& sorted = orderedNotes(trackNotes, copy);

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
            neededDurSec + phaseMarginMs / 1000.0, project.tempo, project.mode2);
        return req;
    };
    // Keep a small, ordered window, including on long scores. Predict the phase
    // margin from the schedule and correct only if a resampler returned short audio.
    NoteRenderQueue queue(*m_resampler, m_noteCache, sched.size(), cancelFlag);
    size_t prepared = 0;
    const double marginMs = m_wavtool->needsPhaseMargin() ? 22.0 : 0.0;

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
        const double neededDurSec = std::max(0.01, s.actualEndSec - s.actualStartSec);
        size_t startSample = (s.actualStartSec < 0.0)
            ? 0
            : static_cast<size_t>(std::llround(s.actualStartSec * res.sampleRate));
        const bool overlapsPrev = (prevEndSample > startSample);
        std::vector<float> noteAudio;

        if (!s.isFallback) {
            while (prepared < std::min(sched.size(), k + queue.window())) {
                if (cancelFlag && cancelFlag->load()) return res;
                const size_t index = prepared++;
                const auto& next = sched[index];
                if (next.isFallback || next.actualEndSec <= 0.0) continue;
                const bool overlap = index > 0 && sched[index - 1].actualEndSec > std::max(0.0, next.actualStartSec);
                const double margin = overlap ? marginMs : 0.0;
                queue.prepare(index, makeRequest(next, margin), margin);
            }
            const double margin = overlapsPrev ? marginMs : 0.0;
            auto [req, audio] = queue.take(k, margin);
            if (!req) {
                req = std::make_shared<const ResampleRequest>(makeRequest(s, margin));
                audio = queue.render(*req);
            }
            if (cancelFlag && cancelFlag->load()) return res;
            if (audio) noteAudio = *audio;

            // A "+" with flags of its own: the same sound rendered with those flags, faded in where
            // that note starts. Both versions share timing and pitch, so the voice never breaks.
            const std::string* activeFlags = &note.flags;
            const size_t half = static_cast<size_t>(0.015 * res.sampleRate);
            for (const TiedPart& t : s.tied) {
                const std::string& partFlags = sorted[t.origIdx].flags;
                if (partFlags == *activeFlags || noteAudio.empty()) continue;
                activeFlags = &partFlags;
                ResampleRequest partReq = *req;
                partReq.flags = trackFlags + partFlags;
                const auto variant = queue.render(partReq);
                if (!variant) continue;
                const size_t join = static_cast<size_t>(std::max(0.0, t.nominalStartSec - s.actualStartSec) * res.sampleRate);
                const size_t from = join > half ? join - half : 0;
                for (size_t i = from; i < std::min(noteAudio.size(), variant->size()); ++i) {
                    const float w = std::min(1.0f, static_cast<float>(i - from) / static_cast<float>(2 * half));
                    noteAudio[i] += ((*variant)[i] - noteAudio[i]) * w;
                }
            }
        }

        if (noteAudio.empty()) {
            const auto flags = core::parseFlags(trackFlags, note.flags);
            noteAudio = synthFallbackVowel(sorted, s.origIdx, neededDurSec, project.tempo, project.mode2, flags, res.sampleRate);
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
            project.tempo, project.mode2);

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
        } else {
            seg.audio = std::move(noteAudio);
            const size_t targetSamples = static_cast<size_t>(std::llround(neededDurSec * res.sampleRate));
            seg.targetSamples = std::min(seg.audio.size(), targetSamples);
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
    std::vector<core::Note> copy;
    const auto& sorted = orderedNotes(trackNotes, copy);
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
        if (s.oto) {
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
            req.tempo = note.tempoOverride.value_or(project.tempo);
            req.stpMs = note.stpMs;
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
