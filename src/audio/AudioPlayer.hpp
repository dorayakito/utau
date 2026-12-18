#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace utau::audio {

/// Low-latency Linux audio playback device using miniaudio (PulseAudio/PipeWire/ALSA).
class AudioPlayer {
public:
    AudioPlayer();
    ~AudioPlayer();

    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    bool playBuffer(std::vector<float> samples, int sampleRate, int channels = 1);
    bool startStream(int sampleRate, int channels = 1);
    void pushStreamSamples(const std::vector<float>& samples);
    void finishStream();
    void stop();

    bool isPlaying() const { return m_playing.load(std::memory_order_acquire); }
    size_t currentSample() const { return m_cursor.load(std::memory_order_acquire); }
    int sampleRate() const { return m_sampleRate; }
    int channels() const { return m_channels; }

private:
    bool ensureDevice(int sampleRate, int channels);

    struct Impl;
    std::unique_ptr<Impl> m_impl;

    std::mutex m_mutex;
    std::shared_ptr<const std::vector<float>> m_buffer;
    std::vector<float> m_streamBuffer;
    std::atomic<size_t> m_cursor{0};
    std::atomic<bool> m_playing{false};
    std::atomic<bool> m_streaming{false};
    std::atomic<bool> m_streamOpen{false};
    /// Streaming holds silence and does not advance the cursor until `m_primeFrames` are
    /// rendered, and again after each underrun, so the audio never loses its timing.
    static constexpr double kStreamPrimeSec = 1.5; ///< Rendered audio required before playback starts
    std::atomic<bool> m_primed{false};
    size_t m_primeFrames = 0;
    int m_sampleRate = 44100;
    int m_channels = 1;

    friend void audioCallback(void*, void*, const void*, unsigned int);
};

} // namespace utau::audio
