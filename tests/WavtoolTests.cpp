// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/Wavtool.hpp"
#include "core/WavFile.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>

using namespace utau::audio;

namespace {

void check(bool pass, const char* label) {
    if (!pass) {
        std::cerr << "Wavtool test failed: " << label << '\n';
        std::exit(1);
    }
}

bool near(double a, double b) { return std::abs(a - b) < 1e-6; }

void classicEnvelopes() {
    // At 1 kHz the time marks in milliseconds are also the sample indices.
    ClassicWavtool tool;
    WavtoolSegment seg;
    seg.audio.assign(201, 0.5f);
    seg.envelope = {10, 10, 20, 20, 80, 60, 40, 10, 40, 120};
    std::vector<float> mix;
    size_t end = 0;
    tool.appendSegment(mix, end, 1000, seg);
    check(end == 201 && mix.size() == end, "classic length");
    check(near(mix.front(), 0) && near(mix.back(), 0), "outer endpoints");
    check(near(mix[5], .05) && near(mix[15], .25), "P1 and P2");
    check(near(mix[60], .60) && near(mix[115], .45), "P5 relative to P2");
    check(near(mix[170], .30) && near(mix[190], .20) && near(mix[195], .10), "P3 and P4");

    // The 30 ms attack and release cross on a 41-sample note. The reversed
    // line between P5 and P3 wins over the two ramps in their intersection.
    seg.startSample = 40;
    seg.targetSamples = 41;
    seg.envelope = {0, 30, 30};
    tool.appendSegment(mix, end, 1000, seg);
    check(near(mix[60], 1) && near(mix[50], 1), "additive overlap, maximum gain and clipping");
    check(near(mix[115], .45) && end == 201, "nested note preserves the previous tail");
}

void smoothJoins() {
    constexpr int rate = 16000;
    constexpr size_t length = 1600, overlap = 320;
    const auto tone = [](size_t i) { return 0.3 * std::sin(i * 2 * std::numbers::pi / 80.0); };
    std::vector<float> mix(overlap);
    for (size_t i = 0; i < overlap; ++i) mix[i] = tone(i);
    WavtoolSegment seg;
    seg.targetSamples = length;
    seg.overlapSec = 0.020;
    seg.targetF0Hz = 200;
    seg.fadeOutTail = false;
    seg.audio.resize(length + 80);
    for (size_t i = 0; i < seg.audio.size(); ++i) seg.audio[i] = -tone(i);
    size_t end = overlap;
    YawuWavtool tool;
    tool.appendSegment(mix, end, rate, seg);
    check(end == length && mix.size() == length, "phase alignment does not shorten notes");
    for (size_t i = 0; i < length; ++i) check(near(mix[i], tone(i)), "opposite phases realigned");

    // A deliberate silent onset and an internal dip are part of the envelope.
    mix.assign(overlap, 0);
    end = overlap;
    seg.audio.assign(length, .25f);
    seg.envelope = {6, 2, 10, 0, 100, 100, 0, 0, 3, 0};
    tool.appendSegment(mix, end, rate, seg);
    check(near(mix[80], 0) && mix[128] > 0.05f && near(mix[176], 0), "preserve P1 delay and P5 dip");
}

void invalidInputs() {
    std::vector<float> mix;
    size_t end = 0;
    WavtoolSegment seg;
    seg.audio.assign(300, .2f);
    seg.audio[120] = std::numeric_limits<float>::quiet_NaN();
    seg.envelope.p5 = 1e100;
    seg.overlapSec = std::numeric_limits<double>::infinity();
    YawuWavtool smooth;
    ClassicWavtool classic;
    for (IWavtool* tool : {static_cast<IWavtool*>(&classic), static_cast<IWavtool*>(&smooth)}) {
        tool->appendSegment(mix, end, 8000, seg);
        check(end == 300 && mix[120] == 0, "non-finite samples silenced");
        for (float value : mix) check(std::isfinite(value), "finite mix");
        seg.startSample = std::numeric_limits<size_t>::max();
        tool->appendSegment(mix, end, 8000, seg);
        check(mix.size() == 300 && end == 300, "reject position overflow");
        seg.startSample = 0;
    }
}

// Re-enter this executable as the external tool to verify the actual CLI and
// WAV files. A distinctive output distinguishes success from a native fallback.
int mockWavtool(int argc, char** argv) {
    utau::core::WavData input, previous;
    if (argc != 16 || std::stod(argv[3]) != 0 || std::stod(argv[4]) != 100 ||
        std::stod(argv[12]) != 10 || !utau::core::loadWavFile(argv[1], previous) ||
        !utau::core::loadWavFile(argv[2], input) || previous.samples.size() != 80 ||
        !near(previous.samples[0], .125) || input.samples.size() != 800 || !near(input.samples[0], .25)) {
        return 1;
    }
    const int rate = std::stod(argv[7]) == 99 ? 16000 : 8000;
    return utau::core::saveWavFile16(argv[1], rate, std::vector<float>(std::stod(argv[7]) == 98 ? 797 : 800, .375f)) ? 0 : 1;
}

void externalJoin(const char* path) {
    std::vector<float> mix(800, .125f);
    size_t end = mix.size();
    WavtoolSegment seg;
    seg.audio.assign(800, .25f);
    seg.startSample = 720;
    ExternalWavtool tool(path);
    tool.appendSegment(mix, end, 8000, seg);
    check(end == 1520 && near(mix[719], .125), "only overlap and new frames replaced");
    check(near(mix[720], .375) && near(mix.back(), .375), "external output not enveloped twice");
    end = 800;
    mix.assign(end, .125f);
    seg.envelope.p3 = 98;
    tool.appendSegment(mix, end, 8000, seg);
    check(end == 1520 && near(mix[1516], .375) && near(mix[1517], 0), "length rounded by the tool is accepted");
    end = 800;
    mix.assign(end, .125f);
    seg.envelope.p3 = 99;
    tool.appendSegment(mix, end, 8000, seg);
    check(end == 1520 && near(mix.back(), 0), "wrong-rate output falls back to native envelopes");
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1) return mockWavtool(argc, argv);
    classicEnvelopes();
    smoothJoins();
    invalidInputs();
    externalJoin(argv[0]);
}
