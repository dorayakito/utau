// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/WavFile.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace utau::core {

namespace {

uint16_t readU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t readU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

int32_t readS24(const uint8_t* p) {
    int32_t v = static_cast<int32_t>(p[0]) |
                (static_cast<int32_t>(p[1]) << 8) |
                (static_cast<int32_t>(p[2]) << 16);
    if (v & 0x800000) {
        v |= ~0xFFFFFF;
    }
    return v;
}

void writeU16(std::ostream& os, uint16_t v) {
    const uint8_t b[2] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF)
    };
    os.write(reinterpret_cast<const char*>(b), 2);
}

void writeU32(std::ostream& os, uint32_t v) {
    const uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 24) & 0xFF)
    };
    os.write(reinterpret_cast<const char*>(b), 4);
}

} // namespace

bool loadWavFile(const std::string& filePath, WavData& out, std::string* errorMsg) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file) {
        if (errorMsg) *errorMsg = "Não foi possível abrir o arquivo WAV.";
        return false;
    }

    file.seekg(0, std::ios::end);
    const std::streamsize fileSize = file.tellg();
    file.seekg(0, std::ios::beg);
    if (fileSize < 44) {
        if (errorMsg) *errorMsg = "Arquivo WAV muito pequeno ou inválido.";
        return false;
    }

    std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), fileSize)) {
        if (errorMsg) *errorMsg = "Erro ao ler arquivo WAV.";
        return false;
    }

    if (std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
        std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        if (errorMsg) *errorMsg = "Cabeçalho RIFF/WAVE inválido.";
        return false;
    }

    uint16_t audioFormat = 0;
    uint16_t numChannels = 0;
    uint32_t sampleRate = 44100;
    uint16_t bitsPerSample = 0;
    const uint8_t* dataPtr = nullptr;
    uint32_t dataSize = 0;
    bool hasFmt = false;

    size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        const uint8_t* chunkHdr = bytes.data() + pos;
        const uint32_t chunkSize = readU32(chunkHdr + 4);
        const size_t payloadPos = pos + 8;
        if (payloadPos + chunkSize > bytes.size()) {
            break;
        }

        if (std::memcmp(chunkHdr, "fmt ", 4) == 0 && chunkSize >= 16) {
            const uint8_t* fmt = bytes.data() + payloadPos;
            audioFormat = readU16(fmt);
            numChannels = readU16(fmt + 2);
            sampleRate = readU32(fmt + 4);
            bitsPerSample = readU16(fmt + 14);
            hasFmt = true;
        } else if (std::memcmp(chunkHdr, "data", 4) == 0) {
            dataPtr = bytes.data() + payloadPos;
            dataSize = chunkSize;
        }

        pos = payloadPos + chunkSize + (chunkSize & 1u);
    }

    if (!hasFmt || !dataPtr || numChannels == 0) {
        if (errorMsg) *errorMsg = "Chunks fmt/data ausentes no WAV.";
        return false;
    }

    const int bytesPerSample = bitsPerSample / 8;
    if (bytesPerSample <= 0) {
        if (errorMsg) *errorMsg = "Profundidade de bits inválida.";
        return false;
    }

    const size_t frameSize = static_cast<size_t>(numChannels) * static_cast<size_t>(bytesPerSample);
    const size_t numFrames = dataSize / frameSize;

    out.sampleRate = static_cast<int>(sampleRate);
    out.samples.resize(numFrames);

    for (size_t i = 0; i < numFrames; ++i) {
        double sum = 0.0;
        for (uint16_t ch = 0; ch < numChannels; ++ch) {
            const uint8_t* sp = dataPtr + i * frameSize + ch * bytesPerSample;
            double v = 0.0;
            if (audioFormat == 1 && bitsPerSample == 8) {
                v = (static_cast<int>(sp[0]) - 128) / 128.0;
            } else if (audioFormat == 1 && bitsPerSample == 16) {
                const int16_t s = static_cast<int16_t>(readU16(sp));
                v = s / 32768.0;
            } else if (audioFormat == 1 && bitsPerSample == 24) {
                v = readS24(sp) / 8388608.0;
            } else if (audioFormat == 1 && bitsPerSample == 32) {
                const int32_t s = static_cast<int32_t>(readU32(sp));
                v = s / 2147483648.0;
            } else if (audioFormat == 3 && bitsPerSample == 32) {
                float f = 0.0f;
                std::memcpy(&f, sp, sizeof(float));
                v = static_cast<double>(f);
            } else {
                if (errorMsg) *errorMsg = "Formato WAV não suportado.";
                return false;
            }
            sum += v;
        }
        out.samples[i] = static_cast<float>(sum / numChannels);
    }

    return true;
}

bool saveWavFile16(const std::string& filePath, int sampleRate, const std::vector<float>& samples,
                   std::string* errorMsg, int channels) {
    const int ch = std::clamp(channels, 1, 2);
    std::ofstream file(filePath, std::ios::binary);
    if (!file) {
        if (errorMsg) *errorMsg = "Não foi possível criar o arquivo WAV.";
        return false;
    }

    const uint32_t dataSize = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    const uint32_t riffSize = 36 + dataSize;

    file.write("RIFF", 4);
    writeU32(file, riffSize);
    file.write("WAVE", 4);

    file.write("fmt ", 4);
    writeU32(file, 16);
    writeU16(file, 1); // PCM
    writeU16(file, static_cast<uint16_t>(ch));
    writeU32(file, static_cast<uint32_t>(sampleRate));
    writeU32(file, static_cast<uint32_t>(sampleRate * ch * 2));
    writeU16(file, static_cast<uint16_t>(ch * 2));
    writeU16(file, 16);

    file.write("data", 4);
    writeU32(file, dataSize);

    for (float s : samples) {
        const float clamped = std::clamp(s, -1.0f, 1.0f);
        const int16_t pcm = static_cast<int16_t>(std::lrint(clamped * 32767.0f));
        writeU16(file, static_cast<uint16_t>(pcm));
    }

    return static_cast<bool>(file);
}

} // namespace utau::core
