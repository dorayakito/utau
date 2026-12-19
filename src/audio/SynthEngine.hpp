// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "audio/NoteRenderQueue.hpp"
#include "audio/VoicebankCache.hpp"
#include "audio/Wavtool.hpp"
#include "core/Models.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace utau::audio {

/// Thread-safe render progress, polled by the UI while a render thread runs.
struct RenderProgress {
    std::atomic<int> done{0};
    std::atomic<int> total{0};

    void reset() {
        done.store(0, std::memory_order_relaxed);
        total.store(0, std::memory_order_relaxed);
        setCurrentAlias("");
    }
    /// Alias (oto alias, or the lyric) of the note being resampled, for the UI.
    void setCurrentAlias(const std::string& alias) {
        std::lock_guard<std::mutex> lock(m_aliasMutex);
        m_currentAlias = alias;
    }
    std::string currentAlias() const {
        std::lock_guard<std::mutex> lock(m_aliasMutex);
        return m_currentAlias;
    }
    mutable std::mutex m_aliasMutex;
    std::string m_currentAlias;
    /// 0..1, or -1 when nothing is being tracked.
    double fraction() const {
        const int t = total.load(std::memory_order_relaxed);
        if (t <= 0) return -1.0;
        return std::clamp(static_cast<double>(done.load(std::memory_order_relaxed)) / t, 0.0, 1.0);
    }
};

/// Where a note really sounds once preutterance and overlap are resolved (project seconds).
struct NoteTiming {
    int noteId = 0;
    double nominalStartSec = 0.0; ///< Grid position of the note
    double actualStartSec = 0.0;  ///< Audio start (nominal - preutterance)
    double actualEndSec = 0.0;    ///< Audio end (extends into the next note's crossfade)
    double preutterSec = 0.0;
    double crossfadeInSec = 0.0;  ///< Crossfade with the previous note (0 = none)
    int prevNoteId = -1;          ///< Note it crossfades from (-1 = none)
    bool explicitOverlap = false; ///< Crossfade length set by the user (VoiceOverlap)
    double overlapSec = 0.0;      ///< Overlap asked for, whether or not there is a note to fade from
    double stpExtraMs = 0.0;      ///< Head of the sample skipped because the preutterance did not fit
    bool sampled = false;         ///< Sung from a voicebank sample (not the built-in vowel)
    std::string alias;            ///< oto.ini entry used. A note with a VC transition has two timings
    std::string wavFile;          ///< Sample of that entry
    std::vector<int> tiedNoteIds; ///< "+" notes that hold this one
};

struct RenderResult {
    int sampleRate = 44100;
    int channels = 1;
    std::vector<float> samples;
};

/// Offline/pre-buffer UTAU synthesizer with proportional timing scaling,
/// pluggable IResampler (Tainah / TD-PSOLA / External), IWavtool, and note-level render cache.
class SynthEngine {
public:
    static constexpr int kDefaultSampleRate = 44100;

    SynthEngine();

    void setResampler(std::shared_ptr<IResampler> resampler);
    std::string resamplerName() const;

    void setWavtool(std::shared_ptr<IWavtool> wavtool);
    std::string wavtoolName() const;

    void setF0Method(int method) { m_f0Method = (method == 1) ? 1 : 2; }
    int f0Method() const { return m_f0Method; }

    /// PSOLA stretch ceiling passed to every note request (0 = no limit). See ResampleRequest::maxStretch.
    void setMaxPsolaStretch(double stretch) { m_maxPsolaStretch = stretch > 0.0 ? stretch : 0.0; }
    double maxPsolaStretch() const { return m_maxPsolaStretch; }
    /// Automatic crossfades follow the overlap of the oto.ini. Above 0, shorter ones are lengthened
    /// up to this many milliseconds.
    void setMinCrossfadeMs(double ms) { m_minCrossfadeSec = std::max(0.0, ms) / 1000.0; }
    double minCrossfadeMs() const { return m_minCrossfadeSec * 1000.0; }

    /// Byte budget of the rendered-note cache (least recently used notes are evicted first).
    void setNoteCacheLimitMb(int mb) { m_noteCache.setLimit(size_t(std::max(16, mb)) * 1024 * 1024); }

    void clearCache();
    /// Approximate memory held by the rendered-note cache, in bytes.
    size_t cacheMemoryBytes() const;

    /// Renders an entire project (or from `startTick` onward) into a mono/stereo float buffer.
    RenderResult renderProject(const core::Project& project, VoicebankCache& cache,
                               int startTick = 0, RenderProgress* progress = nullptr) const;

    /// Progressively renders a project in chunks for low-latency streaming playback.
    /// Returns false if cancelled before completion.
    bool renderProjectStreaming(
        const core::Project& project, VoicebankCache& cache, int startTick,
        const std::atomic<bool>& cancelFlag,
        const std::function<void(std::vector<float>&& stereoSamples)>& onChunk,
        RenderProgress* progress = nullptr) const;

    /// Resolved timing of every audible note of a track, using exactly the same rules as
    /// rendering. Used by the UI to draw crossfades.
    std::vector<NoteTiming> computeNoteTimings(const core::Project& project,
                                               const std::vector<core::Note>& trackNotes,
                                               VoicebankCache& cache) const;

    /// Renders a short preview of a single note for interactive Piano Roll auditioning.
    RenderResult renderNotePreview(const core::Note& note, const core::Project& project,
                                   VoicebankCache& cache, double maxDurationMs = 280.0) const;

    /// Renders a single oto.ini slice for auditioning in the Oto Editor.
    RenderResult renderOtoPreview(const core::OtoEntry& oto, const core::WavData& wav,
                                  int targetNoteNum = 60, double durationMs = 650.0) const;

private:
    RenderResult renderMix(const core::Project& project, VoicebankCache& cache, int startTick,
                           const std::vector<const core::Track*>& tracks, RenderProgress* progress,
                           const std::atomic<bool>* cancel = nullptr) const;
    RenderResult renderTrack(
        const core::Project& project, const std::vector<core::Note>& trackNotes,
        const std::string& trackFlags, VoicebankCache& cache, int startTick,
        const std::atomic<bool>* cancelFlag = nullptr,
        const std::function<void(size_t safeFrames, const std::vector<float>& monoBuf)>* onSafeFrames = nullptr,
        RenderProgress* progress = nullptr) const;

    std::shared_ptr<IResampler> m_resampler;
    std::shared_ptr<IWavtool> m_wavtool;
    int m_f0Method = 2;
    double m_maxPsolaStretch = 1.5;
    double m_minCrossfadeSec = 0.0;

    mutable detail::NoteCache m_noteCache;
};

} // namespace utau::audio
