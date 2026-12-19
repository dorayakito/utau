// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/FrqFile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace utau::core {

namespace {

int32_t readI32(const uint8_t* p) {
    uint32_t u = static_cast<uint32_t>(p[0]) |
                 (static_cast<uint32_t>(p[1]) << 8) |
                 (static_cast<uint32_t>(p[2]) << 16) |
                 (static_cast<uint32_t>(p[3]) << 24);
    int32_t v = 0;
    std::memcpy(&v, &u, sizeof(v));
    return v;
}

double readF64(const uint8_t* p) {
    double v = 0.0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void writeI32(std::ostream& os, int32_t v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    const uint8_t b[4] = {
        static_cast<uint8_t>(u & 0xFF),
        static_cast<uint8_t>((u >> 8) & 0xFF),
        static_cast<uint8_t>((u >> 16) & 0xFF),
        static_cast<uint8_t>((u >> 24) & 0xFF)
    };
    os.write(reinterpret_cast<const char*>(b), 4);
}

void writeF64(std::ostream& os, double v) {
    os.write(reinterpret_cast<const char*>(&v), sizeof(v));
}

double estimateFrameF0(const float* samples, size_t total, size_t center, int sampleRate, double& outRms) {
    const size_t winSize = static_cast<size_t>(sampleRate / 30); // ~33ms
    const size_t halfWin = winSize / 2;
    const size_t start = (center > halfWin) ? (center - halfWin) : 0;
    const size_t end = std::min(total, start + winSize);
    const size_t count = (end > start) ? (end - start) : 0;

    if (count < 256) {
        outRms = 0.0;
        return 0.0;
    }

    double sumSq = 0.0;
    for (size_t i = start; i < end; ++i) {
        sumSq += static_cast<double>(samples[i]) * samples[i];
    }
    outRms = std::sqrt(sumSq / static_cast<double>(count));
    if (outRms < 0.005) {
        return 0.0;
    }

    const size_t minLag = static_cast<size_t>(std::max(16, sampleRate / 650));
    const size_t maxLag = std::min<size_t>(count / 2, static_cast<size_t>(sampleRate / 70));
    if (maxLag <= minLag) return 0.0;

    double bestCorr = -1.0;
    size_t bestLag = 0;
    const size_t corrWin = count - maxLag;
    std::vector<double> corrs(maxLag + 1, 0.0);

    for (size_t lag = minLag; lag <= maxLag; ++lag) {
        double num = 0.0, denA = 0.0, denB = 0.0;
        for (size_t i = 0; i < corrWin; ++i) {
            const double a = samples[start + i];
            const double b = samples[start + i + lag];
            num += a * b;
            denA += a * a;
            denB += b * b;
        }
        const double corr = num / (std::sqrt(denA * denB) + 1e-12);
        corrs[lag] = corr;
        if (corr > bestCorr) {
            bestCorr = corr;
            bestLag = lag;
        }
    }

    if (bestCorr < 0.40 || bestLag == 0) {
        return 0.0;
    }

    // Pick the first peak close to bestCorr to avoid subharmonic (octave-down) errors
    const double peakThreshold = bestCorr * 0.92;
    for (size_t lag = minLag + 1; lag < maxLag; ++lag) {
        if (corrs[lag] >= peakThreshold && corrs[lag] >= corrs[lag - 1] && corrs[lag] >= corrs[lag + 1]) {
            bestLag = lag;
            break;
        }
    }

    return static_cast<double>(sampleRate) / static_cast<double>(bestLag);
}

} // namespace

std::string frqPathForWav(const std::string& wavPath) {
    namespace fs = std::filesystem;
    const fs::path p(wavPath);
    const std::string stem = p.stem().string();
    return (p.parent_path() / (stem + "_wav.frq")).string();
}

bool loadFrqFile(const std::string& filePath, FrqData& out) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file) return false;

    file.seekg(0, std::ios::end);
    const std::streamsize sz = file.tellg();
    file.seekg(0, std::ios::beg);
    if (sz < 40) return false;

    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), sz)) return false;

    if (std::memcmp(bytes.data(), "FREQ0003", 8) != 0) {
        return false;
    }

    out.samplesPerFrq = std::max(1, readI32(bytes.data() + 8));
    out.averageF0 = readF64(bytes.data() + 12);
    // bytes 20..35 are 16-byte reserved comment/empty block
    const int32_t frameCount = readI32(bytes.data() + 36);
    // 64-bit arithmetic: a hostile frame count would overflow int32 and slip past the size check.
    if (frameCount < 0 || 40 + static_cast<int64_t>(frameCount) * 16 > static_cast<int64_t>(bytes.size())) {
        return false;
    }

    out.f0.resize(static_cast<size_t>(frameCount));
    out.amp.resize(static_cast<size_t>(frameCount));
    for (int32_t i = 0; i < frameCount; ++i) {
        const size_t off = 40 + static_cast<size_t>(i) * 16;
        out.f0[static_cast<size_t>(i)] = readF64(bytes.data() + off);
        out.amp[static_cast<size_t>(i)] = readF64(bytes.data() + off + 8);
    }
    return true;
}

bool saveFrqFile(const std::string& filePath, const FrqData& data) {
    std::ofstream file(filePath, std::ios::binary);
    if (!file) return false;

    file.write("FREQ0003", 8);
    writeI32(file, data.samplesPerFrq);
    writeF64(file, data.averageF0);
    const char reserved[16] = {};
    file.write(reserved, 16);

    const int32_t count = static_cast<int32_t>(std::min(data.f0.size(), data.amp.size()));
    writeI32(file, count);
    for (int32_t i = 0; i < count; ++i) {
        writeF64(file, data.f0[static_cast<size_t>(i)]);
        writeF64(file, data.amp[static_cast<size_t>(i)]);
    }
    return static_cast<bool>(file);
}

FrqData generateFrq(const WavData& wav, int samplesPerFrq) {
    FrqData frq;
    frq.samplesPerFrq = std::max(64, samplesPerFrq);
    if (wav.samples.empty() || wav.sampleRate <= 0) {
        return frq;
    }

    const size_t numFrames = (wav.samples.size() + frq.samplesPerFrq - 1) / frq.samplesPerFrq;
    frq.f0.resize(numFrames, 0.0);
    frq.amp.resize(numFrames, 0.0);

    double weightedSum = 0.0;
    double weightTotal = 0.0;

    for (size_t i = 0; i < numFrames; ++i) {
        const size_t center = i * static_cast<size_t>(frq.samplesPerFrq);
        double rms = 0.0;
        const double f0 = estimateFrameF0(wav.samples.data(), wav.samples.size(), center, wav.sampleRate, rms);
        frq.f0[i] = f0;
        frq.amp[i] = rms;
        if (f0 > 0.0) {
            weightedSum += f0 * rms;
            weightTotal += rms;
        }
    }

    frq.averageF0 = (weightTotal > 0.0) ? (weightedSum / weightTotal) : 220.0;
    return frq;
}

} // namespace utau::core
