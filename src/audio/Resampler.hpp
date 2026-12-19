// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/FrqFile.hpp"
#include "core/Models.hpp"
#include "core/WavFile.hpp"

#include <memory>
#include <string>
#include <vector>

namespace utau::classic::w4u { struct Analysis; }
namespace utau::classic::macres { struct Analysis; }

namespace utau::audio {

struct ResampleRequest {
    std::string wavPath;
    std::shared_ptr<const core::WavData> wav;
    std::shared_ptr<const core::FrqData> frq;
    core::OtoEntry oto;
    int targetNoteNum = 60;
    double durationMs = 500.0;
    int velocity = 100;
    int intensity = 100;
    int modulation = 0;
    /// Automation from the note: points are on the note timeline. `curveOffsetMs` maps the
    /// request's time 0 onto it (request time + curveOffsetMs = note time).
    std::vector<core::ValuePoint> intensityCurve;
    std::vector<core::ValuePoint> modulationCurve;
    double curveOffsetMs = 0.0;
    std::string flags;
    double tempo = 120.0;
    double stpMs = 0.0;
    std::vector<int> pitchCurveCents; ///< 5ms step pitch offsets relative to targetNoteNum
    int outSampleRate = 44100;
    int f0Method = 2; ///< 1 = Harvest (accurate), 2 = DIO (fast)
    /// Largest stretch the PSOLA resampler may apply to a vowel (1.5 = 1.5x slower than recorded).
    /// Beyond it, BuiltinResampler delegates to Tainah. 0 = no limit.
    double maxStretch = 0.0;
    bool levelVoice = true; ///< Tainah: even out the volume between samples (P flag)
};

class IResampler {
public:
    virtual ~IResampler() = default;
    virtual std::string name() const = 0;
    virtual std::vector<float> resample(const ResampleRequest& req) const = 0;
    /// True if resample() may run concurrently on several threads (notes rendered in parallel).
    virtual bool supportsParallel() const { return false; }
};

/// Tainah engine, built in-tree (src/tainah) and called in-process through its C ABI.
class TainahResampler final : public IResampler {
public:
    std::string name() const override { return "Tainah (Native WORLD)"; }
    std::vector<float> resample(const ResampleRequest& req) const override;
    bool supportsParallel() const override { return true; }
};

/// Built-in fallback TD-PSOLA resampler using .frq frequency tables.
class BuiltinResampler final : public IResampler {
public:
    std::string name() const override { return "UTAU-RT Built-in (TD-PSOLA)"; }
    std::vector<float> resample(const ResampleRequest& req) const override;
    bool supportsParallel() const override { return true; }
};

/// Recordings already analyzed by a classic engine, shared by the notes that use them.
template <typename Analysis>
class AnalysisCache;

/// world4utau (Ameya), ported in-tree from WORLD 0.0.4 (src/classic). Flags: g, t, P.
class W4uResampler final : public IResampler {
public:
    W4uResampler();
    ~W4uResampler() override;
    std::string name() const override { return "world4utau (Native)"; }
    std::vector<float> resample(const ResampleRequest& req) const override;
    bool supportsParallel() const override { return true; }

private:
    std::unique_ptr<AnalysisCache<classic::w4u::Analysis>> m_cache;
};

/// macres (titinko, from tn_fnds), ported in-tree (src/classic).
/// Flags: g, t, B, b, A, O, W, e, f (use the .frq table), m1 (DIO instead of pYIN).
class MacresResampler final : public IResampler {
public:
    MacresResampler();
    ~MacresResampler() override;
    std::string name() const override { return "macres (Native)"; }
    std::vector<float> resample(const ResampleRequest& req) const override;
    bool supportsParallel() const override { return true; }

private:
    std::unique_ptr<AnalysisCache<classic::macres::Analysis>> m_cache;
};

/// Invokes any classic 13-argument UTAU external resampler (native ELF or .exe via Wine).
class ExternalResampler final : public IResampler {
public:
    explicit ExternalResampler(std::string executablePath);

    std::string name() const override;
    const std::string& executablePath() const { return m_executablePath; }
    std::vector<float> resample(const ResampleRequest& req) const override;

private:
    std::string m_executablePath;
};

} // namespace utau::audio
