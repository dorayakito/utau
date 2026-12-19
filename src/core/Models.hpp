// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace utau::core {

/// Classic UTAU note resolution: 480 ticks per quarter note.
inline constexpr int kTicksPerBeat = 480;

/// Mode2 pitch segment curve shape.
enum class PitchCurveType {
    S,      ///< S-curve (default, "")
    Linear, ///< Linear ("s")
    R,      ///< Ease-out R-curve ("r")
    J       ///< Ease-in J-curve ("j")
};

/// Single Mode2 pitch control point.
struct PitchControlPoint {
    double widthMs = 40.0;
    double pitchOffsetSemis = 0.0; ///< Relative to note's target pitch (in semitones)
    PitchCurveType curveType = PitchCurveType::S;

    bool operator==(const PitchControlPoint&) const = default;
};

/// Classic UTAU volume envelope (p1..p5 in ms, v1..v5 in %).
struct Envelope {
    double p1 = 0.0;
    double p2 = 5.0;
    double p3 = 35.0;
    double v1 = 0.0;
    double v2 = 100.0;
    double v3 = 100.0;
    double v4 = 0.0;
    double p4 = 0.0;
    double p5 = 0.0;
    double v5 = 100.0;

    bool operator==(const Envelope&) const = default;
};

/// Single entry from a voicebank's oto.ini configuration.
struct OtoEntry {
    std::string wavFile;      ///< Relative WAV filename (e.g. "a.wav")
    std::string alias;        ///< Display/lookup alias (falls back to wav stem if empty)
    double offsetMs = 0.0;    ///< Left blank / start offset (ms)
    double consonantMs = 0.0; ///< Fixed consonant region from offset (ms)
    double cutoffMs = 0.0;    ///< Right blank (negative = from offset, positive = from end)
    double preutteranceMs = 0.0;
    double overlapMs = 0.0;
};

/// One point of an automation curve inside a note.
struct ValuePoint {
    double offsetMs = 0.0; ///< From the note start (ms)
    double value = 0.0;    ///< 0..200
    bool operator==(const ValuePoint&) const = default;
};

/// A single note (or rest "R") in a track.
struct Note {
    int id = 0;
    int startTick = 0;
    int lengthTicks = kTicksPerBeat;
    int noteNum = 60;         ///< MIDI note number (60 = C4)
    std::string lyric = "a";  ///< Phoneme / alias, or "R" for rest
    int intensity = 100;      ///< 0..200 (base value; the curve below takes over when present)
    int modulation = 0;       ///< 0..200 (base value; the curve below takes over when present)
    int velocity = 100;       ///< Consonant velocity (0..200)
    std::string flags;        ///< Note-level resampler flags

    // Mode1 freehand pitchbend (values in cents, ~5ms step from pbStartMs)
    double pbStartMs = 0.0;
    std::vector<double> pitchBend;

    // Mode2 pitch control points (PBS, PBW, PBY, PBM)
    double pbsTimeMs = -40.0;
    double pbsPitchSemis = 0.0;
    std::vector<PitchControlPoint> pitchPoints;
    double portamentoMs = 80.0; ///< Fallback auto-portamento when pitchPoints is empty

    // Vibrato (VBR)
    double vibratoLengthPct = 0.0;  ///< % of note tail with vibrato (0..100)
    double vibratoPeriodMs = 180.0; ///< Vibrato cycle period (ms)
    double vibratoDepthCents = 35.0;///< Vibrato amplitude (+/- cents)
    double vbrFadeInPct = 20.0;
    double vbrFadeOutPct = 20.0;
    double vbrPhasePct = 0.0;
    double vbrPitchOffsetPct = 0.0;
    double vibratoVolLinkPct = 0.0; ///< Volume dip linked to the vibrato wave (-100..100; OpenUtau "volLink")

    // Volume envelope & timing overrides
    Envelope envelope;
    double stpMs = 0.0;
    std::optional<double> preUtteranceOverrideMs;
    std::optional<double> voiceOverlapOverrideMs;
    std::optional<double> tempoOverride;

    bool operator==(const Note&) const = default;
    /// Optional automation inside the note: value (0..200) at `offsetMs` from the note start,
    /// sorted by offset and linearly interpolated. Empty = the scalar above is used everywhere.
    std::vector<ValuePoint> intensityCurve;
    std::vector<ValuePoint> modulationCurve;
};

/// Voicebank metadata and oto.ini entries.
struct Voicebank {
    std::string name = "Default";
    std::string author;
    std::string imagePath;
    std::string web;
    std::string sampleWav;
    std::vector<std::string> characterLines;
    std::string readmeText;
    std::string rootDir;
    std::vector<OtoEntry> entries;
};

/// A single arrangement layer / track (multitrack support).
struct Track {
    int id = 1;
    std::string name = "Layer 1";
    std::string globalFlags;
    std::vector<Note> notes;
    double volume = 1.0;
    double pan = 0.0;              ///< -1.0 (Left) .. 0.0 (Center) .. +1.0 (Right)
    std::string color = "#00A5E1"; ///< Hex color for layer notes and swatch
    double opacity = 1.0;          ///< 0.1 .. 1.0 visual opacity in piano roll
    bool muted = false;
    bool solo = false;
    bool visible = true;

    bool operator==(const Track&) const = default;
};

/// Top-level UTAU-RT project.
///
/// Notes live exclusively inside `tracks` (single source of truth). A project
/// always holds at least one track; use `activeTrack()` to reach the layer
/// currently being edited.
struct Project {
    std::string name = "Untitled";
    double tempo = 120.0;
    std::string globalFlags;
    std::string voiceDir;
    std::vector<Track> tracks{Track{}};
    int activeTrackIndex = 0;
    bool mode2 = true;

    /// Guarantees the "at least one track" invariant and a valid active index.
    void normalizeTracks() {
        if (tracks.empty()) tracks.emplace_back();
        if (activeTrackIndex < 0 || activeTrackIndex >= static_cast<int>(tracks.size())) {
            activeTrackIndex = 0;
        }
    }

    Track& activeTrack() {
        normalizeTracks();
        return tracks[static_cast<size_t>(activeTrackIndex)];
    }

    const Track& activeTrack() const {
        static const Track kEmpty{};
        if (tracks.empty()) return kEmpty;
        const int idx = (activeTrackIndex >= 0 && activeTrackIndex < static_cast<int>(tracks.size()))
            ? activeTrackIndex : 0;
        return tracks[static_cast<size_t>(idx)];
    }

    bool operator==(const Project&) const = default;
};

} // namespace utau::core
