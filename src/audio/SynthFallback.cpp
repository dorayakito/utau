// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/DspUtils.hpp"
#include "audio/SynthInternal.hpp"
#include "core/JapanesePhonemizer.hpp"
#include "core/PitchCurve.hpp"
#include "core/Vibrato.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace utau::audio::detail {

namespace {

constexpr double kPi = 3.14159265358979323846;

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

} // namespace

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
        const double midiPitch = core::pitchLineAtTime(sortedNotes, noteIndex, absTimeSec, tempo, mode2);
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

} // namespace utau::audio::detail
