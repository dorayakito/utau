#include "audio/AudioPlayer.hpp"
#include "miniaudio/miniaudio.h"

#include <algorithm>
#include <cstring>

namespace utau::audio {

struct AudioPlayer::Impl {
    ma_device device{};
    bool initialized = false;
};

void audioCallback(void* pDeviceRaw, void* pOutput, const void* /*pInput*/, unsigned int frameCount) {
    auto* pDevice = static_cast<ma_device*>(pDeviceRaw);
    auto* self = static_cast<AudioPlayer*>(pDevice->pUserData);
    auto* out = static_cast<float*>(pOutput);
    const size_t ch = static_cast<size_t>(std::clamp(self ? self->m_channels : 1, 1, 2));

    if (!self || !self->m_playing.load(std::memory_order_acquire)) {
        std::memset(out, 0, frameCount * ch * sizeof(float));
        return;
    }

    if (self->m_streaming.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(self->m_mutex);
        const bool open = self->m_streamOpen.load(std::memory_order_acquire);
        size_t cursor = self->m_cursor.load(std::memory_order_acquire);
        const size_t totalFrames = self->m_streamBuffer.size() / ch;
        const size_t remaining = (cursor < totalFrames) ? (totalFrames - cursor) : 0;

        // Pre-roll (and re-roll after an underrun): wait for a cushion of rendered audio.
        if (!self->m_primed.load(std::memory_order_acquire)) {
            if (remaining >= self->m_primeFrames || !open) {
                self->m_primed.store(true, std::memory_order_release);
            } else {
                std::memset(out, 0, frameCount * ch * sizeof(float));
                return;
            }
        }

        const size_t toCopy = std::min<size_t>(frameCount, remaining);
        if (toCopy > 0) {
            std::memcpy(out, self->m_streamBuffer.data() + cursor * ch, toCopy * ch * sizeof(float));
        }
        if (toCopy < frameCount) {
            std::memset(out + toCopy * ch, 0, (frameCount - toCopy) * ch * sizeof(float));
            if (!open) {
                // Stream finished: play out what is left, then stop.
                self->m_cursor.store(cursor + toCopy, std::memory_order_release);
                self->m_playing.store(false, std::memory_order_release);
                return;
            }
            // Underrun: the renderer is behind. Keep the cursor at the last sample played and
            // re-prime, so the audio pauses in sync instead of skipping ahead.
            self->m_cursor.store(cursor + toCopy, std::memory_order_release);
            self->m_primed.store(false, std::memory_order_release);
            return;
        }
        self->m_cursor.store(cursor + toCopy, std::memory_order_release);
        return;
    }

    std::shared_ptr<const std::vector<float>> buf;
    {
        std::lock_guard<std::mutex> lock(self->m_mutex);
        buf = self->m_buffer;
    }

    if (!buf || buf->empty()) {
        std::memset(out, 0, frameCount * ch * sizeof(float));
        self->m_playing.store(false, std::memory_order_release);
        return;
    }

    size_t cursor = self->m_cursor.load(std::memory_order_acquire);
    const size_t totalFrames = buf->size() / ch;
    const size_t remaining = (cursor < totalFrames) ? (totalFrames - cursor) : 0;
    const size_t toCopy = std::min<size_t>(frameCount, remaining);

    if (toCopy > 0) {
        std::memcpy(out, buf->data() + cursor * ch, toCopy * ch * sizeof(float));
    }
    if (toCopy < frameCount) {
        std::memset(out + toCopy * ch, 0, (frameCount - toCopy) * ch * sizeof(float));
        self->m_playing.store(false, std::memory_order_release);
    }
    self->m_cursor.store(cursor + toCopy, std::memory_order_release);
}

AudioPlayer::AudioPlayer() : m_impl(std::make_unique<Impl>()) {}

AudioPlayer::~AudioPlayer() {
    stop();
    if (m_impl && m_impl->initialized) {
        ma_device_uninit(&m_impl->device);
        m_impl->initialized = false;
    }
}

bool AudioPlayer::ensureDevice(int sampleRate, int channels) {
    const int ch = std::clamp(channels, 1, 2);
    if (!m_impl->initialized || m_sampleRate != sampleRate || m_channels != ch) {
        if (m_impl->initialized) {
            ma_device_uninit(&m_impl->device);
            m_impl->initialized = false;
        }
        ma_device_config config = ma_device_config_init(ma_device_type_playback);
        config.playback.format = ma_format_f32;
        config.playback.channels = static_cast<ma_uint32>(ch);
        config.sampleRate = static_cast<ma_uint32>(sampleRate);
        config.dataCallback = reinterpret_cast<ma_device_data_proc>(audioCallback);
        config.pUserData = this;

        if (ma_device_init(nullptr, &config, &m_impl->device) != MA_SUCCESS) {
            return false;
        }
        m_impl->initialized = true;
        m_sampleRate = sampleRate;
        m_channels = ch;
    }
    return true;
}

bool AudioPlayer::playBuffer(std::vector<float> samples, int sampleRate, int channels) {
    if (samples.empty()) return false;
    if (!ensureDevice(sampleRate, channels)) return false;

    m_streaming.store(false, std::memory_order_release);
    m_streamOpen.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_buffer = std::make_shared<const std::vector<float>>(std::move(samples));
    }
    m_cursor.store(0, std::memory_order_release);
    m_playing.store(true, std::memory_order_release);

    if (ma_device_is_started(&m_impl->device) == MA_FALSE) {
        if (ma_device_start(&m_impl->device) != MA_SUCCESS) {
            m_playing.store(false, std::memory_order_release);
            return false;
        }
    }
    return true;
}

bool AudioPlayer::startStream(int sampleRate, int channels) {
    if (!ensureDevice(sampleRate, channels)) return false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_streamBuffer.clear();
    }
    m_primeFrames = static_cast<size_t>(kStreamPrimeSec * sampleRate);
    m_primed.store(false, std::memory_order_release);
    m_streaming.store(true, std::memory_order_release);
    m_streamOpen.store(true, std::memory_order_release);
    m_cursor.store(0, std::memory_order_release);
    m_playing.store(true, std::memory_order_release);

    if (ma_device_is_started(&m_impl->device) == MA_FALSE) {
        if (ma_device_start(&m_impl->device) != MA_SUCCESS) {
            m_playing.store(false, std::memory_order_release);
            m_streamOpen.store(false, std::memory_order_release);
            return false;
        }
    }
    return true;
}

void AudioPlayer::pushStreamSamples(const std::vector<float>& samples) {
    if (samples.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_streamBuffer.insert(m_streamBuffer.end(), samples.begin(), samples.end());
}

void AudioPlayer::finishStream() {
    m_streamOpen.store(false, std::memory_order_release);
}

void AudioPlayer::stop() {
    m_playing.store(false, std::memory_order_release);
    m_streamOpen.store(false, std::memory_order_release);
    m_cursor.store(0, std::memory_order_release);
}

} // namespace utau::audio
