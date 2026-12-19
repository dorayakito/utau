// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later AND LGPL-3.0-or-later
#pragma once

#include "core/Models.hpp"

#include <string>
#include <vector>

namespace utau::audio {

struct WavtoolSegment {
    std::vector<float> audio;
    size_t startSample = 0;
    double durationSec = 0.0;
    double overlapSec = 0.015;
    double stpMs = 0.0;
    double targetF0Hz = 220.0;
    core::Envelope envelope;
    double overlapF0Hz = 0.0;  ///< Actual F0 at overlap window (0 -> use targetF0Hz)
    size_t targetSamples = 0;  ///< Exact output length to mix after headSkip (0 -> audio.size() - headSkip)
    bool fadeOutTail = true;   ///< Apply 5ms end anti-click fade (false if next note crossfades tail)
};

class IWavtool {
public:
    virtual ~IWavtool() = default;
    virtual std::string name() const = 0;
    virtual void appendSegment(std::vector<float>& mixBuffer, size_t& prevEndSample,
                               int sampleRate, const WavtoolSegment& seg) const = 0;
};

/// Native wavtool based on wavtool-yawu (Copyright (C) 2015 StarBrilliant, LGPL-3.0)
/// with NCC phase-aligned overlap crossfading.
class YawuWavtool final : public IWavtool {
public:
    std::string name() const override { return "wavtool-yawu (Native LGPL-3.0)"; }
    void appendSegment(std::vector<float>& mixBuffer, size_t& prevEndSample,
                       int sampleRate, const WavtoolSegment& seg) const override;
};

using BuiltinWavtool = YawuWavtool;

/// External classic UTAU wavtool CLI wrapper (native ELF or .exe via Wine).
class ExternalWavtool final : public IWavtool {
public:
    explicit ExternalWavtool(std::string executablePath);

    std::string name() const override;
    const std::string& executablePath() const { return m_executablePath; }
    void appendSegment(std::vector<float>& mixBuffer, size_t& prevEndSample,
                       int sampleRate, const WavtoolSegment& seg) const override;

private:
    std::string m_executablePath;
};

/// Shared POSIX process runner (automatically prepends "wine" for .exe binaries).
bool runExternalTool(const std::string& executablePath, const std::vector<std::string>& args);

} // namespace utau::audio
