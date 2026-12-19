// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Note vibrato: pitch and volume of the vibrato curve, following OpenUtau's UVibrato so that
// values carry over between the two programs. All "pct" fields are percentages as in the UI.
#include "core/Models.hpp"

#include <algorithm>
#include <cmath>

namespace utau::core {

constexpr double kVibPi = 3.14159265358979323846;

struct VibratoSample {
    double pitchCents = 0.0; ///< Offset added to the note's pitch
    double gain = 1.0;       ///< Linear volume multiplier (1 = unchanged)
};

/// Vibrato at `noteRelSec` seconds from the note's nominal start, for a note `noteDurSec` long.
/// Outside the vibrato span (the note's tail) the result is neutral.
inline VibratoSample evaluateVibrato(const Note& note, double noteRelSec, double noteDurSec) {
    VibratoSample out;
    if (note.vibratoLengthPct <= 0.0 || noteDurSec <= 0.0 ||
        noteRelSec < 0.0 || noteRelSec > noteDurSec) return out;

    const double length = std::clamp(note.vibratoLengthPct, 0.0, 100.0) / 100.0;
    const double nStart = 1.0 - length;
    const double nIn = length * std::clamp(note.vbrFadeInPct, 0.0, 100.0) / 100.0;
    const double nOut = length * std::clamp(note.vbrFadeOutPct, 0.0, 100.0) / 100.0;
    const double nPos = noteRelSec / noteDurSec;
    if (nPos < nStart) return out;
    const double nPeriod = std::max(1e-6, note.vibratoPeriodMs / (noteDurSec * 1000.0));
    const double shift = note.vbrPhasePct / 100.0;

    // Both fades may be longer than half the span. Follow the lower gain where they
    // overlap so the pitch and volume stay continuous at the meeting point.
    double envelope = 1.0;
    if (nIn > 1e-9) envelope = std::min(envelope, (nPos - nStart) / nIn);
    if (nOut > 1e-9) envelope = std::min(envelope, (1.0 - nPos) / nOut);
    if (envelope <= 0.0) return out;

    const double t = (nPos - nStart) / nPeriod + shift;
    const double wave = std::sin(2.0 * kVibPi * t);
    out.pitchCents = (wave * note.vibratoDepthCents + note.vibratoDepthCents * note.vbrPitchOffsetPct / 100.0) * envelope;

    // Volume link: a positive value dips the volume with the wave; a negative one inverts it,
    // shifted by half a period, as OpenUtau does.
    if (note.vibratoVolLinkPct != 0.0) {
        const double volWave = note.vibratoVolLinkPct < 0.0 ? -wave : wave;
        const double link = std::min(std::abs(note.vibratoVolLinkPct), 100.0) / 100.0;
        out.gain = std::clamp(1.0 - (0.3 - volWave * 0.5) * link * envelope, 0.0, 2.0);
    }
    return out;
}

/// Vibrato pitch (cents) of `note` at `tSec` seconds on the project timeline, the time base used
/// by evaluatePitchAtTime. The synth and the piano roll both use this, so what is drawn is what
/// is rendered. Zero outside the note's vibrato span.
inline double vibratoCentsAtTime(const Note& note, double tSec, double tempo) {
    if (note.vibratoLengthPct <= 0.0) return 0.0;
    const double noteTempo = std::max(20.0, note.tempoOverride.value_or(tempo));
    const double startSec = (static_cast<double>(note.startTick) / kTicksPerBeat) * (60.0 / std::max(20.0, tempo));
    const double durSec = (static_cast<double>(note.lengthTicks) / static_cast<double>(kTicksPerBeat)) * (60.0 / noteTempo);
    return evaluateVibrato(note, tSec - startSec, durSec).pitchCents;
}

} // namespace utau::core
