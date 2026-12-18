#include "audio/SynthEngine.hpp"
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

namespace {

constexpr double kPi = 3.14159265358979323846;

double midiToFreq(double noteNum) {
    return 440.0 * std::pow(2.0, (noteNum - 69.0) / 12.0);
}

double ticksToSeconds(int ticks, double tempo) {
    const double beats = static_cast<double>(ticks) / static_cast<double>(core::kTicksPerBeat);
    return beats * (60.0 / std::max(20.0, tempo));
}

float nextNoise(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return (static_cast<float>(state >> 8) / 8388608.0f) - 1.0f;
}

struct FormantSet {
    double f1, f2, f3;
};

FormantSet formantsForLyric(const std::string& lyric) {
    if (lyric.find('i') != std::string::npos || lyric.find("い") != std::string::npos) {
        return {280.0, 2250.0, 2900.0};
    }
    if (lyric.find('u') != std::string::npos || lyric.find("う") != std::string::npos) {
        return {320.0, 880.0, 2250.0};
    }
    if (lyric.find('e') != std::string::npos || lyric.find("え") != std::string::npos) {
        return {500.0, 1850.0, 2550.0};
    }
    if (lyric.find('o') != std::string::npos || lyric.find("お") != std::string::npos) {
        return {480.0, 820.0, 2400.0};
    }
    return {730.0, 1180.0, 2550.0};
}

struct Resonator {
    double a1 = 0.0, a2 = 0.0, b0 = 0.0;
    double y1 = 0.0, y2 = 0.0;

    void configure(double freqHz, double bandwidthHz, int sampleRate) {
        const double r = std::exp(-kPi * bandwidthHz / sampleRate);
        const double w = 2.0 * kPi * std::clamp(freqHz, 60.0, sampleRate * 0.45) / sampleRate;
        a1 = -2.0 * r * std::cos(w);
        a2 = r * r;
        b0 = 1.0 - r;
    }

    double process(double x) {
        const double y = b0 * x - a1 * y1 - a2 * y2;
        y2 = y1;
        y1 = y;
        return y;
    }
};

std::vector<float> synthFallbackVowel(const std::vector<core::Note>& sortedNotes, size_t noteIndex,
                                      double durationSec, double tempo, bool mode2,
                                      const core::ParsedFlags& flags, int sampleRate) {
    const core::Note& note = sortedNotes[noteIndex];
    const double noteTempo = note.tempoOverride.value_or(tempo);
    const double noteStartSec = ticksToSeconds(note.startTick, noteTempo);
    const size_t numSamples = static_cast<size_t>(std::max(1.0, durationSec * sampleRate));
    std::vector<float> out(numSamples, 0.0f);

    const FormantSet fmt = formantsForLyric(note.lyric);
    const double formantScale = std::pow(2.0, -flags.gender / 60.0);
    Resonator r1, r2, r3;
    r1.configure(fmt.f1 * formantScale, 70.0, sampleRate);
    r2.configure(fmt.f2 * formantScale, 100.0, sampleRate);
    r3.configure(fmt.f3 * formantScale, 140.0, sampleRate);

    const double gain = std::clamp(note.intensity / 100.0, 0.0, 2.0) * 0.28;
    const double breathMix = std::clamp(flags.breathiness / 100.0, 0.0, 1.0) * 0.35;

    double phase = 0.0;
    uint32_t rng = 0x12345678u + static_cast<uint32_t>(note.id);
    for (size_t i = 0; i < numSamples; ++i) {
        const double localSec = static_cast<double>(i) / sampleRate;
        const double absTimeSec = noteStartSec + localSec;
        const double midiPitch = core::evaluatePitchAtTime(sortedNotes, noteIndex, absTimeSec, tempo, mode2);
        const double freq = midiToFreq(midiPitch);

        phase += freq / sampleRate;
        if (phase >= 1.0) phase -= 1.0;

        const double glottal = (1.0 - 2.0 * phase) * 0.6 + std::sin(2.0 * kPi * phase) * 0.4;
        const double excited = glottal * (1.0 - breathMix) + nextNoise(rng) * breathMix;
        const double s = r1.process(excited) * 0.60 + r2.process(excited) * 0.30 + r3.process(excited) * 0.12;
        const double env = core::evaluateEnvelopeAtTime(note.envelope, localSec, durationSec);
        out[i] = static_cast<float>(std::clamp(s * gain * env, -0.95, 0.95));
    }
    return out;
}

std::vector<int> buildPitchCurveCents(const std::vector<core::Note>& sortedNotes, size_t noteIndex,
                                      double startSec, double durationSec, double tempo, bool mode2) {
    const core::Note& note = sortedNotes[noteIndex];

    // The pitch a note draws before its own start (portamento in, control points before PBS) is
    // part of the NEXT note, and it lies inside this note's span. Once that next note's window
    // begins, its curve is what sounds, as the piano roll shows it. Rests are skipped.
    size_t nextIdx = noteIndex + 1;
    while (nextIdx < sortedNotes.size() &&
           (sortedNotes[nextIdx].lyric == "R" || sortedNotes[nextIdx].lyric == "r")) {
        ++nextIdx;
    }
    const bool hasNext = mode2 && nextIdx < sortedNotes.size();
    double nextWindowStartSec = std::numeric_limits<double>::infinity();
    if (hasNext) {
        double minMs = 0.0, maxMs = 0.0;
        core::pitchCurveExtentMs(sortedNotes, nextIdx, tempo, mode2, minMs, maxMs);
        const core::Note& nn = sortedNotes[nextIdx];
        nextWindowStartSec = ticksToSeconds(nn.startTick, nn.tempoOverride.value_or(tempo)) + minMs / 1000.0;
    }

    const size_t steps = static_cast<size_t>(std::max(1.0, std::ceil((durationSec * 1000.0) / 5.0)));
    std::vector<int> curve(steps, 0);
    for (size_t i = 0; i < steps; ++i) {
        const double tSec = startSec + static_cast<double>(i) * 0.005;
        const size_t owner = (hasNext && tSec >= nextWindowStartSec) ? nextIdx : noteIndex;
        const double pitch = core::evaluatePitchAtTime(sortedNotes, owner, tSec, tempo, mode2);
        curve[i] = static_cast<int>(std::round((pitch - note.noteNum) * 100.0));
    }
    return curve;
}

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
    std::ostringstream os;
    os << resamplerName << "|" << req.wavPath << "|" << req.oto.alias << "|"
       << req.oto.offsetMs << "|" << req.oto.consonantMs << "|" << req.oto.cutoffMs << "|"
       << req.targetNoteNum << "|" << req.outSampleRate << "|"
       << static_cast<int64_t>(std::llround(req.durationMs * 10.0)) << "|"
       << static_cast<int>(std::round(req.tempo * 10.0)) << "|"
       << req.velocity << "|" << req.intensity << "|" << req.modulation << "|"
       << req.flags << "|" << req.stpMs << "|" << req.f0Method << "|" << pitchHash;
    return os.str();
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

namespace {

struct ScheduledNote {
    size_t origIdx = 0;
    double noteTempo = 120.0;
    double nominalStartSec = 0.0;
    double durSec = 0.0;
    double nominalEndSec = 0.0;
    double preutterSec = 0.0;
    double overlapSec = 0.0;
    double effOverlapSec = 0.0;
    double stpExtraMs = 0.0;
    double actualStartSec = 0.0;
    double actualEndSec = 0.0;
    bool hasNextOverlap = false;
    const core::OtoEntry* oto = nullptr;
    std::shared_ptr<const core::WavData> wav;
    bool isFallback = false;
    bool overlapExplicit = false; ///< VoiceOverlap set on the note (user-defined crossfade)
};


/// "+" and "-" continue the previous phoneme (OpenUTAU / Synthesizer V convention): the
/// note sustains the previous sample, starting past its consonant, with no new attack.
bool isContinuationLyric(const std::string& lyric) {
    return lyric == "+" || lyric == "-";
}

/// Crossfade length wanted at the head of `nxt`. An explicit VoiceOverlap is honoured
/// (5 ms anti-click floor). Otherwise very short oto overlaps are lengthened up to
/// kMinAutoCrossfadeSec, capped at 80% of the preutterance so the previous note never
/// sounds past the incoming vowel onset (keeps plosives like "k" crisp).
double desiredCrossfadeSec(const ScheduledNote& nxt) {
    constexpr double kAntiClickSec = 0.005;
    constexpr double kMinAutoCrossfadeSec = 0.030;
    if (nxt.overlapExplicit) return std::max(kAntiClickSec, nxt.overlapSec);
    const double autoFloor = std::min(kMinAutoCrossfadeSec, 0.8 * nxt.preutterSec);
    return std::max({kAntiClickSec, nxt.overlapSec, autoFloor});
}

/// CV-VC banks: a syllable's consonant is preceded by a VC transition ("a k") that carries the
/// previous vowel into it. The transition is inserted as its own item right before the CV note,
/// landing its consonant on the note start. Pitch comes from the CV note (same origIdx). When
/// no transition exists (e.g. VCV or CV banks) the schedule is left unchanged.
void insertVcTransitions(std::vector<ScheduledNote>& sched, const std::vector<core::Note>& sorted,
                         VoicebankCache& cache, double projectTempo) {
    if (sched.size() < 1) return;
    std::vector<ScheduledNote> out;
    out.reserve(sched.size() * 2);

    for (size_t k = 0; k < sched.size(); ++k) {
        ScheduledNote& cur = sched[k];
        const core::Note& curNote = sorted[cur.origIdx];
        const bool canHaveVc = !cur.isFallback && cur.oto && cur.wav && !isContinuationLyric(curNote.lyric);
        const std::string consonant = canHaveVc ? core::syllableConsonant(curNote.lyric) : std::string();

        if (!consonant.empty()) {
            // Adjacent to the previous note with a vowel: "<vowel> <consonant>". Otherwise a
            // phrase start: "- <consonant>" (silence into the syllable).
            std::string key;
            if (k > 0) {
                const core::Note& prevNote = sorted[sched[k - 1].origIdx];
                const int gapTicks = curNote.startTick - (prevNote.startTick + prevNote.lengthTicks);
                const double gapSec = (gapTicks > 0) ? ticksToSeconds(gapTicks, projectTempo) : 0.0;
                if (gapTicks >= -20 && gapSec <= 0.025) {
                    const std::string vowel = core::extractTrailingVowel(prevNote.lyric);
                    if (!vowel.empty()) key = vowel + " " + consonant;
                }
            }
            if (key.empty()) key = "- " + consonant;

            const core::OtoEntry* vo = cache.findAlias(key, curNote.noteNum);
            std::shared_ptr<const core::WavData> vwav = vo ? cache.getWav(vo->wavFile) : nullptr;
            if (vo && vwav) {
                ScheduledNote vc;
                vc.origIdx = cur.origIdx;
                vc.noteTempo = cur.noteTempo;
                vc.nominalStartSec = cur.nominalStartSec;
                vc.oto = vo;
                vc.wav = vwav;
                // The transition's head must not start before the previous note's own start.
                const double headroom = (k > 0) ? std::max(0.0, cur.nominalStartSec - (sched[k - 1].actualStartSec + 0.01))
                                                : std::max(0.0, cur.nominalStartSec);
                // The transition must start no later than the CV it leads into, or the CV's head would
                // be written before already-emitted audio (streaming assumes item starts never decrease).
                // Prefer a longer transition head, up to the room the previous note leaves, and only
                // then shorten the CV's own preutter.
                vc.preutterSec = std::min(std::max(std::max(0.0, vo->preutteranceMs / 1000.0), cur.preutterSec),
                                          headroom);
                if (cur.nominalStartSec - cur.preutterSec < vc.nominalStartSec - vc.preutterSec) {
                    cur.preutterSec = std::max(0.0, vc.preutterSec);
                    cur.actualStartSec = cur.nominalStartSec - cur.preutterSec;
                }
                vc.overlapSec = std::max(0.0, vo->overlapMs / 1000.0);
                vc.durSec = std::max(0.05, cur.preutterSec + 0.02);
                vc.nominalEndSec = vc.nominalStartSec + vc.durSec;
                vc.actualStartSec = vc.nominalStartSec - vc.preutterSec;
                vc.effOverlapSec = vc.overlapSec;
                out.push_back(std::move(vc));
            }
        }
        out.push_back(sched[k]);
    }
    sched = std::move(out);
}

/// Pass 1 + 2 of rendering: resolves aliases, preutterance/overlap and the actual
/// start/end of every audible note. Shared by rendering and the UI's transition view.
std::vector<ScheduledNote> buildSchedule(const core::Project& project, const std::vector<core::Note>& sorted,
                                         VoicebankCache& cache, int startTick, double originSec) {
    // Pass 1: Note filtering, alias resolution, & timeline scheduling
    std::vector<ScheduledNote> sched;
    sched.reserve(sorted.size());

    for (size_t origIdx = 0; origIdx < sorted.size(); ++origIdx) {
        const auto& note = sorted[origIdx];
        if (note.lyric == "R" || note.lyric == "r" || note.lyric.empty()) {
            continue;
        }
        if (note.startTick + note.lengthTicks <= startTick) {
            continue;
        }

        ScheduledNote item;
        item.origIdx = origIdx;
        item.noteTempo = note.tempoOverride.value_or(project.tempo);
        item.nominalStartSec = ticksToSeconds(note.startTick, project.tempo) - originSec;
        item.durSec = std::max(0.01, ticksToSeconds(note.lengthTicks, item.noteTempo));
        item.nominalEndSec = item.nominalStartSec + item.durSec;

        const size_t k = sched.size();
        std::string prevLyric;
        int gapTicks = 0;
        double gapSec = 0.0;
        if (k > 0) {
            const auto& prev = sorted[sched[k - 1].origIdx];
            gapTicks = note.startTick - (prev.startTick + prev.lengthTicks);
            gapSec = (gapTicks > 0) ? ticksToSeconds(gapTicks, project.tempo) : 0.0;
            if (gapTicks >= -20 && gapSec <= 0.025) {
                prevLyric = prev.lyric;
            }
        }

        item.oto = cache.findOto(note.lyric, note.noteNum, prevLyric);
        if (item.oto) {
            item.wav = cache.getWav(item.oto->wavFile);
        }
        item.isFallback = !(item.oto && item.wav);

        if (!item.isFallback) {
            item.preutterSec = note.preUtteranceOverrideMs.has_value()
                ? std::max(0.0, *note.preUtteranceOverrideMs / 1000.0)
                : std::max(0.0, item.oto->preutteranceMs / 1000.0);
            item.overlapExplicit = note.voiceOverlapOverrideMs.has_value();
        item.overlapSec = note.voiceOverlapOverrideMs.has_value()
                ? std::max(0.0, *note.voiceOverlapOverrideMs / 1000.0)
                : std::max(0.0, item.oto->overlapMs / 1000.0);
        } else {
            item.preutterSec = 0.0;
            item.overlapSec = 0.0;
        }

        if (k > 0) {
            const auto& prev = sorted[sched[k - 1].origIdx];
            double availPrevSec = 0.0;
            if (gapTicks < 0) {
                const double prevTempo = prev.tempoOverride.value_or(project.tempo);
                const double prevDurSec = std::max(0.01, ticksToSeconds(prev.lengthTicks, prevTempo));
                const double prevFloorSec = std::max(
                    sched[k - 1].actualStartSec + 0.01,
                    sched[k - 1].nominalStartSec + prevDurSec * 0.5);
                availPrevSec = std::max(0.0, item.nominalStartSec - prevFloorSec);
            } else if (gapSec > 0.025) {
                availPrevSec = gapSec;
            } else {
                const double prevTempo = prev.tempoOverride.value_or(project.tempo);
                const double prevDurSec = std::max(0.01, ticksToSeconds(prev.lengthTicks, prevTempo));
                availPrevSec = gapSec + prevDurSec * 0.5;
            }

            if (item.preutterSec > availPrevSec && item.preutterSec > 1e-4) {
                const double scale = availPrevSec / item.preutterSec;
                item.stpExtraMs = (item.preutterSec - availPrevSec) * 1000.0;
                // The skipped head (stp) keeps the sample's own timing: the lead-in becomes what fits,
                // and the crossfade with the previous note is limited to that lead-in instead of
                // being squeezed. The previous note then keeps sounding until this note starts.
                item.preutterSec *= scale;
                item.overlapSec = std::min(item.overlapSec, item.preutterSec);
            }
            if (gapTicks < 0 && item.nominalStartSec - item.preutterSec < sched[k - 1].actualStartSec + 0.01) {
                item.preutterSec = std::max(0.0, item.nominalStartSec - (sched[k - 1].actualStartSec + 0.01));
                if (item.preutterSec == 0.0 && item.nominalStartSec <= sched[k - 1].actualStartSec + 0.01) {
                    item.overlapSec = 0.0;
                }
            }
        }

        // Continuation: reuse the previous note's sample, skipping its consonant (stp), with a
        // short crossfade lead-in, so the vowel sustains without a new attack.
        if (isContinuationLyric(note.lyric) && k > 0 && !sched[k - 1].isFallback &&
            sched[k - 1].oto && sched[k - 1].wav) {
            const auto& prevNote = sched[k - 1];
            item.oto = prevNote.oto;
            item.wav = prevNote.wav;
            item.isFallback = false;
            // A short lead-in equal to the crossfade gives the legato join; there is no consonant.
            // Never shorter than the 5 ms anti-click floor, even when the previous oto has no overlap.
            item.overlapSec = std::clamp(prevNote.overlapSec, 0.005, 0.010);
            item.preutterSec = item.overlapSec;
            item.overlapExplicit = false;
            item.stpExtraMs = prevNote.oto->consonantMs;
        }

        item.actualStartSec = item.nominalStartSec - item.preutterSec;
        item.effOverlapSec = item.overlapSec;
        sched.push_back(std::move(item));
    }

    insertVcTransitions(sched, sorted, cache, project.tempo);

    // Right-to-left resolution of actualEndSec[k], effOverlapSec[k+1], and hasNextOverlap[k]
    bool pruned = true;
    while (pruned && !sched.empty()) {
        pruned = false;
        const size_t n = sched.size();
        for (auto& s : sched) {
            s.effOverlapSec = s.overlapSec;
        }
        sched[n - 1].actualEndSec = sched[n - 1].nominalEndSec;
        sched[n - 1].hasNextOverlap = false;
        for (size_t k = n - 1; k-- > 0;) {
            auto& cur = sched[k];
            auto& nxt = sched[k + 1];
            if (nxt.actualStartSec < cur.nominalEndSec && nxt.actualStartSec > cur.actualStartSec) {
                const double resolvedNextDur = std::max(0.01, nxt.actualEndSec - nxt.actualStartSec);
                double effOvl = std::min(desiredCrossfadeSec(nxt), 0.75 * resolvedNextDur);
                cur.actualEndSec = std::max(cur.actualStartSec + 0.01, nxt.actualStartSec + effOvl);
                effOvl = std::clamp(cur.actualEndSec - nxt.actualStartSec, 0.0, resolvedNextDur);
                nxt.effOverlapSec = effOvl;
                cur.hasNextOverlap = (effOvl > 0.0);
            } else {
                cur.actualEndSec = cur.nominalEndSec;
                cur.hasNextOverlap = false;
            }
        }

        for (size_t k = 0; k < sched.size();) {
            if (sched[k].actualEndSec <= 0.0) {
                sched.erase(sched.begin() + static_cast<ptrdiff_t>(k));
                pruned = true;
            } else {
                ++k;
            }
        }
    }

    return sched;
}

} // namespace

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

    std::vector<ScheduledNote> sched = buildSchedule(project, sorted, cache, startTick, originSec);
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
        req.flags = trackFlags + note.flags;
        req.tempo = s.noteTempo;
        req.stpMs = note.stpMs + s.stpExtraMs;
        req.outSampleRate = res.sampleRate;
        req.f0Method = m_f0Method;
        req.pitchCurveCents = buildPitchCurveCents(
            sorted, s.origIdx, originSec + s.actualStartSec,
            neededDurSec + phaseMarginMs / 1000.0, s.noteTempo, project.mode2);
        return req;
    };
    auto cachedNote = [&](const std::string& key, std::vector<float>& out) {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (const auto it = m_noteCache.find(key); it != m_noteCache.end()) { out = it->second; return true; }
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
            const std::string cacheKey = makeCacheKey(resamplerName(), req);
            const bool wasCached = cachedNote(cacheKey, noteAudio);
            if (noteAudio.empty() && k < prefetch.size() && prefetch[k].key == cacheKey) {
                noteAudio = prefetch[k].result.get();
            }
            if (noteAudio.empty()) noteAudio = m_resampler->resample(req);
            if (!wasCached) {
                if (!noteAudio.empty()) {
                    std::lock_guard<std::mutex> lock(m_cacheMutex);
                    constexpr size_t kMaxCachedNotes = 512;
                    if (m_noteCache.find(cacheKey) == m_noteCache.end()) {
                        while (m_noteCache.size() >= kMaxCachedNotes && !m_noteCacheOrder.empty()) {
                            m_noteCache.erase(m_noteCacheOrder.front());
                            m_noteCacheOrder.pop_front();
                        }
                        m_noteCacheOrder.push_back(cacheKey);
                    }
                    m_noteCache[cacheKey] = noteAudio;
                }
            }
        }

        if (noteAudio.empty()) {
            noteAudio = synthFallbackVowel(sorted, s.origIdx, neededDurSec, s.noteTempo, project.mode2, flags, res.sampleRate);
        }

        const double overlapPitch = core::evaluatePitchAtTime(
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
        seg.envelope = note.envelope;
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
    const std::vector<ScheduledNote> sched = buildSchedule(project, sorted, cache, 0, 0.0);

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
        if (k > 0 && sched[k - 1].hasNextOverlap) {
            t.crossfadeInSec = s.effOverlapSec;
            t.prevNoteId = sorted[sched[k - 1].origIdx].id;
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
            req.flags = project.globalFlags + note.flags;
            req.tempo = project.tempo;
            req.outSampleRate = res.sampleRate;
            req.f0Method = m_f0Method;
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
