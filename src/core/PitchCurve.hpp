// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Models.hpp"

#include <array>
#include <limits>
#include <string>
#include <vector>

namespace utau::core {

/// Parsed classic UTAU resampler flags (subset: g, B/BRE).
struct ParsedFlags {
    double gender = 0.0;     ///< g-50..+50 (formant/brightness tilt)
    double breathiness = 0.0;///< B0..100 (noise mix %)
};

ParsedFlags parseFlags(const std::string& globalFlags, const std::string& noteFlags);

/// Reads a numeric flag value (e.g. 'g' in "g-10B25") or returns `fallback`.
double getFlagValue(const std::string& flags, char key, double fallback = 0.0);

/// Sets or updates a numeric flag in a UTAU flag string (removes it if value == 0).
std::string setFlagValue(const std::string& flags, char key, int value);

/// Evaluates one note's own pitch in MIDI note units (fractional) at `timeSec`, within a sorted
/// list of notes at `tempo` BPM. In Mode2 it starts where an adjacent previous note leaves off
/// (bend, control points and vibrato included). The note's own vibrato is not included.
double evaluatePitchAtTime(const std::vector<Note>& sortedNotes, size_t noteIndex,
                           double timeSec, double tempo, bool mode2);

/// One vertex of the classic UTAU volume envelope.
struct EnvelopePoint {
    double timeMs = 0.0; ///< From the start of the note's audio
    double value = 0.0;  ///< Gain (1.0 = 100%)
};

/// The 7 envelope vertices in UTAU / wavtool-yawu order:
/// start(0) · p1/v1 · p1+p2/v2 · p1+p2+p5/v5 · end-p4-p3/v3 · end-p4/v4 · end(0).
/// p1, p2 and p5 count from the start; p4 counts back from the end and p3 back from p4.
std::array<EnvelopePoint, 7> envelopePoints(const Envelope& env, double noteDurMs);

/// Envelope gain at `localSec`, identical to the wavtool's curve (piecewise linear,
/// taking the maximum where segments overlap).
double evaluateEnvelopeAtTime(const Envelope& env, double localSec, double noteDurSec);

/// Ensures a note has default Mode2 control points initialized from its previous neighbor.
void ensureDefaultMode2Points(Note& note, const Note* prevNote);

/// True when `prev` (the note just before `cur` in time) is close enough for an automatic Mode2
/// portamento into `cur`. Evaluation and the editor both use this, so they always agree.
bool isAutoPortamentoNeighbor(const Note& cur, const Note& prev, double tempo);

/// Time span (ms, relative to the note start) that the note's Mode2 curve and Mode1 pitch bend
/// occupy, including the portamento that starts before the note and control points past its end.
/// The piano roll draws the whole span so nothing outside the note is lost.
void pitchCurveExtentMs(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo,
                        bool mode2, double& minMs, double& maxMs);

/// True when the note and the one right before it are sung as one line: neither is a rest and
/// there is no real gap between them.
bool arePitchNeighbors(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo);

/// True for the lyrics that extend the note before them ("+", "-", and OpenUtau's "+~" and "+*").
bool isContinuationLyric(const std::string& lyric);

/// True when the note extends the one right before it: the two are sung as a single sound, with
/// the phoneme of the first. Chains ("a" "+" "+") are tied link by link.
bool isTiedToPrevious(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo);

/// Classic UTAU ignores the height of a note's first Mode2 point (PBS) when another note is sung
/// right before it: the curve starts at that note's pitch. Files therefore leave it out or at 0.
/// Fills it in for `count` notes from `first`; any other height is a deliberate jump and is kept.
void snapMode2Starts(std::vector<Note>& sortedNotes, double tempo, size_t first = 0,
                     size_t count = static_cast<size_t>(-1));

/// The pitch that sounds at `timeSec` while `noteIndex` is being rendered, vibrato included: that
/// of the note that owns the instant. In Mode2 a note takes over where its curve starts (before
/// its own start), so this can be the previous or the next note. Same line the piano roll draws.
double pitchLineAtTime(const std::vector<Note>& sortedNotes, size_t noteIndex,
                       double timeSec, double tempo, bool mode2);

/// A sequence of pitchLineAtTime queries on one immutable track. Retains the active
/// note and Mode2 segment between samples. Seeking backwards restarts at the source.
class PitchCursor {
public:
    PitchCursor(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo, bool mode2)
        : m_notes(sortedNotes), m_source(noteIndex), m_tempo(tempo), m_mode2(mode2) {}
    double at(double timeSec);

private:
    const std::vector<Note>& m_notes;
    const size_t m_source;
    const double m_tempo;
    const bool m_mode2;

    size_t m_owner = 0;
    double m_lastSec = std::numeric_limits<double>::infinity();
    double m_nextSec = 0.0;
    double m_startMs = 0.0;
    size_t m_point = 0;
    double m_segmentMs = 0.0;
    double m_takeoverMs = 0.0;
    double m_carryCents = 0.0;
};

/// Like pitchCurveExtentMs, but ending where an adjacent next note takes over: the part of the
/// line that belongs to this note.
void pitchSpanMs(const std::vector<Note>& sortedNotes, size_t noteIndex, double tempo,
                 bool mode2, double& minMs, double& maxMs);

/// The note's Mode1 bend (cents) at `localMs`, plus what it carries over from the previous note.
double effectiveBendCents(const std::vector<Note>& sortedNotes, size_t noteIndex,
                          double localMs, double tempo, bool mode2);

/// A freehand pitch stroke, written as Mode1 bend into whichever notes own the time it covers.
/// Notes must be sorted by start. Times are ms on the project timeline.
class PitchStroke {
public:
    enum class Value { MidiPitch, BendCents };

    /// Writes a straight segment from (ms0, v0) to (ms1, v1).
    void draw(std::vector<Note>& sortedNotes, double ms0, double v0, double ms1, double v1,
              double tempo, bool mode2, Value kind);

    /// Ends the stroke: where it stopped near a junction, it is blended into the curve around it
    /// instead of leaving a step.
    void finish(std::vector<Note>& sortedNotes, double tempo, bool mode2);

private:
    bool m_any = false;
    double m_firstMs = 0.0, m_lastMs = 0.0; ///< First and last sample written
    int m_firstId = -1, m_lastId = -1;      ///< Notes that hold them
    int m_firstTick = 0, m_lastTick = 0;    ///< Start of those notes
};

} // namespace utau::core
