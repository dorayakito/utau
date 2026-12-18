#pragma once

#include "audio/Resampler.hpp"
#include "audio/VoicebankCache.hpp"
#include "audio/Wavtool.hpp"
#include "core/Models.hpp"

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace utau::audio {

struct RenderResult {
    int sampleRate = 44100;
    int channels = 1;
    std::vector<float> samples;
};

/// Offline/pre-buffer UTAU synthesizer with OpenUTAU-style timing scaling,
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

    void clearCache();

    /// Renders an entire project (or from `startTick` onward) into a mono/stereo float buffer.
    RenderResult renderProject(const core::Project& project, VoicebankCache& cache,
                               int startTick = 0) const;

    /// Progressively renders a project in chunks for low-latency streaming playback.
    /// Returns false if cancelled before completion.
    bool renderProjectStreaming(
        const core::Project& project, VoicebankCache& cache, int startTick,
        const std::atomic<bool>& cancelFlag,
        const std::function<void(std::vector<float>&& stereoSamples)>& onChunk) const;

    /// Renders a short preview of a single note for interactive Piano Roll auditioning.
    RenderResult renderNotePreview(const core::Note& note, const core::Project& project,
                                   VoicebankCache& cache, double maxDurationMs = 280.0) const;

    /// Renders a single oto.ini slice for auditioning in the Oto Editor.
    RenderResult renderOtoPreview(const core::OtoEntry& oto, const core::WavData& wav,
                                  int targetNoteNum = 60, double durationMs = 650.0) const;

private:
    RenderResult renderTrack(
        const core::Project& project, const std::vector<core::Note>& trackNotes,
        const std::string& trackFlags, VoicebankCache& cache, int startTick,
        const std::atomic<bool>* cancelFlag = nullptr,
        const std::function<void(size_t safeFrames, const std::vector<float>& monoBuf)>* onSafeFrames = nullptr) const;

    std::shared_ptr<IResampler> m_resampler;
    std::shared_ptr<IWavtool> m_wavtool;
    int m_f0Method = 2;

    mutable std::mutex m_cacheMutex;
    mutable std::unordered_map<std::string, std::vector<float>> m_noteCache;
    mutable std::deque<std::string> m_noteCacheOrder;
};

} // namespace utau::audio
