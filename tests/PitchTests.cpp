// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/PitchCurve.hpp"
#include "core/Vibrato.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace utau::core;

namespace {

void check(double actual, double expected, const char* what, double tolerance = 1e-8) {
    if (std::abs(actual - expected) <= tolerance) return;
    std::cerr << what << ": got " << actual << ", expected " << expected << '\n';
    std::exit(EXIT_FAILURE);
}

void testTakeover() {
    std::vector<Note> notes(2);
    auto& a = notes[0];
    auto& b = notes[1];
    b.startTick = 480; // 500 ms
    b.noteNum = 64;
    a.pitchBend.assign(101, 50.0);
    a.pitchPoints.push_back({100.0, 1.0, PitchCurveType::Linear});
    a.vibratoLengthPct = 100.0;
    a.vibratoPeriodMs = 80.0;
    a.vibratoDepthCents = 30.0;
    a.vbrFadeOutPct = 0.0;
    // At 460 ms the previous note ends its ownership on 60 + 1 + .5 - .3.
    for (bool explicitCurve : {false, true}) {
        if (explicitCurve) ensureDefaultMode2Points(b, &a);
        for (size_t source : {0, 1}) {
            PitchCursor cursor(notes, source, 120.0, true);
            check(cursor.at(0.459999), 61.2, "preutterance", 1e-5);
            check(cursor.at(0.460), 61.2, "join");
            check(cursor.at(0.500), 62.6, "centred S glide with carried bend and vibrato");
            check(cursor.at(0.540), 64.0, "glide end");
        }
    }
    b.pitchPoints.front().widthMs = 10.0;
    check(pitchLineAtTime(notes, 1, 0.470, 120.0, true), 64.0, "short explicit PBW endpoint");
    b.pbsPitchSemis = -2.0;
    check(pitchLineAtTime(notes, 1, 0.460, 120.0, true), 62.0, "deliberate PBS jump");
    b.pitchPoints.clear();
    b.startTick += 60;
    check(pitchLineAtTime(notes, 1, 0.5625, 120.0, true), 64.0, "no glide over a rest");
}

void testSegmentsAndSeeks() {
    std::vector<Note> notes(3);
    notes[0].pbStartMs = -5.0;
    notes[0].pitchBend = {-100.0, 50.0, 100.0};
    notes[1].lyric = "+";
    notes[1].startTick = 480;
    notes[1].noteNum = 62;
    notes[2].lyric = "+~";
    notes[2].startTick = 960;
    notes[2].noteNum = 64;
    PitchCursor plain(notes, 0, 120.0, false);
    check(plain.at(0.0025), 60.75, "Mode1 sample interpolation");
    check(plain.at(0.499), 60.0, "Mode1 holds before tie");
    check(plain.at(1.0), 64.0, "Mode1 tie chain");
    check(plain.at(0.5), 62.0, "Mode1 rewind");

    auto& first = notes[0];
    first.pbsTimeMs = 0.0;
    first.pitchPoints = {{80.0, 2.0, PitchCurveType::Linear}, {80.0, 3.0, PitchCurveType::R},
                         {80.0, 4.0, PitchCurveType::J}, {80.0, 0.0, PitchCurveType::S}};
    PitchCursor line(notes, 0, 120.0, true);
    check(line.at(0.040), 61.0, "linear");
    check(line.at(0.120), 62.0 + std::sqrt(0.5), "R");
    check(line.at(0.200), 64.0 - std::sqrt(0.5), "J");
    check(line.at(0.280), 62.0, "S");
    for (int ms = -10; ms <= 1500; ++ms) {
        const size_t owner = ms < 460 ? 0 : (ms < 960 ? 1 : 2);
        const double sec = ms * 0.001;
        check(line.at(sec), evaluatePitchAtTime(notes, owner, sec, 120.0, true), "editor/render parity");
    }
    check(line.at(0.04), 61.0, "rewind after tie");
}

void testVibrato() {
    Note n;
    n.startTick = 480;
    n.tempoOverride = 60.0;
    n.vibratoLengthPct = 100.0;
    n.vibratoPeriodMs = 1000.0;
    n.vibratoDepthCents = 80.0;
    n.vbrFadeInPct = n.vbrFadeOutPct = 80.0;
    n.vibratoVolLinkPct = -100.0;
    check(vibratoCentsAtTime(n, 0.750, 120.0), 25.0, "tempo override retains scheduled start");
    check(evaluateVibrato(n, 0.750, 1.0).pitchCents, -25.0, "overlapping fades");
    check(evaluateVibrato(n, 0.750, 1.0).gain, 1.0625, "inverted volume link");
    n.vbrFadeOutPct = 0.0;
    check(evaluateVibrato(n, 1.250, 1.0).pitchCents, 0.0, "no vibrato leaking past end");
    check(evaluateVibrato(n, 1.250, 1.0).gain, 1.0, "no volume link leaking past end");
}

void testLongPhrase() {
    // The overlapping glides used to recurse through the entire prefix.
    std::vector<Note> notes(32000);
    for (size_t i = 0; i < notes.size(); ++i) {
        notes[i].startTick = static_cast<int>(i) * 15;
        notes[i].lengthTicks = 15;
    }
    const double lastTakeover = notes.back().startTick / 960.0 - 0.04;
    check(pitchLineAtTime(notes, notes.size() - 1, lastTakeover, 120.0, true), 60.0, "long phrase");
}

} // namespace

int main() {
    testTakeover();
    testSegmentsAndSeeks();
    testVibrato();
    testLongPhrase();
}
