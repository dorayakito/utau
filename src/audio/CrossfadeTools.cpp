// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/CrossfadeTools.hpp"
#include "core/PitchCurve.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <utility>

namespace utau::audio {

namespace {

std::unordered_map<int, core::Note*> notesById(std::vector<core::Note>& notes) {
    std::unordered_map<int, core::Note*> out;
    for (auto& n : notes) out[n.id] = &n;
    return out;
}

} // namespace

int shapeCrossfades(std::vector<core::Note>& notes, const std::vector<NoteTiming>& timings,
                    CrossfadePoints points, const std::unordered_set<int>& selected) {
    const auto byId = notesById(notes);
    int count = 0;
    for (const auto& t : timings) {
        // A VC transition and its syllable belong to the same note: nothing to shape between them.
        if (t.prevNoteId < 0 || t.prevNoteId == t.noteId || t.crossfadeInSec <= 0.0) continue;
        if (!selected.empty() && !selected.count(t.noteId) && !selected.count(t.prevNoteId)) continue;
        const auto prev = byId.find(t.prevNoteId);
        const auto cur = byId.find(t.noteId);
        if (prev == byId.end() || cur == byId.end()) continue;

        const double ms = t.crossfadeInSec * 1000.0;
        const bool outer = points == CrossfadePoints::P1P4;
        core::Envelope& in = cur->second->envelope;
        in.p1 = outer ? ms : 0.0;
        in.v1 = outer ? 100.0 : 0.0;
        in.p2 = outer ? 0.0 : ms;
        in.v2 = 100.0;
        core::Envelope& out = prev->second->envelope;
        out.p4 = outer ? ms : 0.0;
        out.v4 = outer ? 100.0 : 0.0;
        out.p3 = outer ? 0.0 : ms;
        out.v3 = 100.0;
        ++count;
    }
    return count;
}

int applyAutoParameters(std::vector<core::Note>& notes, const std::vector<NoteTiming>& timings,
                        const std::unordered_set<int>& selected) {
    const auto byId = notesById(notes);
    // With a VC transition the note has two items: the crossfade with the previous note belongs to
    // the first, the preutterance to the last (the syllable).
    std::unordered_map<int, const NoteTiming*> first;
    for (const auto& t : timings) first.try_emplace(t.noteId, &t);
    std::unordered_set<int> done;
    for (auto t = timings.rbegin(); t != timings.rend(); ++t) {
        if (!t->sampled || (!selected.empty() && !selected.count(t->noteId))) continue;
        const auto it = byId.find(t->noteId);
        // A "+" resumed after a gap has its timing set by the note it extends.
        if (it == byId.end() || core::isContinuationLyric(it->second->lyric)) continue;
        if (!done.insert(t->noteId).second) continue;
        core::Note& n = *it->second;
        const NoteTiming& head = *first.at(t->noteId);
        n.preUtteranceOverrideMs = t->preutterSec * 1000.0;
        n.voiceOverlapOverrideMs = (head.crossfadeInSec > 0.0 ? head.crossfadeInSec : head.overlapSec) * 1000.0;
        n.stpMs += t->stpExtraMs;
    }
    return static_cast<int>(done.size());
}

int clearTimingParameters(std::vector<core::Note>& notes, const std::unordered_set<int>& selected) {
    int count = 0;
    for (auto& n : notes) {
        if (!selected.empty() && !selected.count(n.id)) continue;
        if (!n.preUtteranceOverrideMs && !n.voiceOverlapOverrideMs && n.stpMs == 0.0) continue;
        n.preUtteranceOverrideMs.reset();
        n.voiceOverlapOverrideMs.reset();
        n.stpMs = 0.0;
        ++count;
    }
    return count;
}

int setCrossfadeLengths(std::vector<core::Note>& notes, const std::vector<NoteTiming>& timings,
                        CrossfadeLength mode, double value, const std::unordered_set<int>& selected) {
    const auto byId = notesById(notes);
    // How long each note sounds, with its transition.
    std::unordered_map<int, std::pair<double, double>> span;
    for (const auto& t : timings) {
        const auto [it, added] = span.try_emplace(t.noteId, t.actualStartSec, t.actualEndSec);
        if (!added) it->second.second = std::max(it->second.second, t.actualEndSec);
        for (int id : t.tiedNoteIds) span[id] = it->second;
    }
    int count = 0;
    for (const auto& t : timings) {
        if (t.prevNoteId < 0 || t.prevNoteId == t.noteId || t.crossfadeInSec <= 0.0) continue;
        if (!selected.empty() && !selected.count(t.noteId)) continue;
        const auto it = byId.find(t.noteId);
        if (it == byId.end() || core::isContinuationLyric(it->second->lyric)) continue;
        const double now = t.crossfadeInSec * 1000.0;
        const auto& [a0, a1] = span[t.prevNoteId];
        const auto& [b0, b1] = span[t.noteId];
        const double shorter = std::max(1.0, std::min(a1 - a0, b1 - b0) * 1000.0);
        std::optional<double> ms;
        switch (mode) {
        case CrossfadeLength::Automatic: break;
        case CrossfadeLength::Fixed: ms = value; break;
        case CrossfadeLength::Change: ms = now + value; break;
        case CrossfadeLength::Percent: ms = shorter * value / 100.0; break;
        case CrossfadeLength::Balanced: {
            // A quarter of the shorter note. The bank's overlap marks where the sample stops being
            // the previous sound: a short one (plosives) is never exceeded, a long one (a vowel
            // leading in) can stretch by half, still before the consonant.
            const double limit = now >= 40.0 ? std::max(now, std::min(1.5 * now, 500.0 * t.preutterSec)) : now;
            ms = std::clamp(shorter * 0.25, std::min(10.0, limit), limit);
            break;
        }
        }
        if (ms) ms = std::max(5.0, std::round(*ms * 10.0) / 10.0);
        auto& stored = it->second->voiceOverlapOverrideMs;
        if (stored == ms) continue;
        stored = ms;
        ++count;
    }
    return count;
}

int applyEnvelopePreset(std::vector<core::Note>& notes, EnvelopePreset preset, double tempo,
                        const std::unordered_set<int>& selected) {
    int count = 0;
    for (auto& n : notes) {
        if (!selected.count(n.id) || n.lyric == "R" || n.lyric == "r") continue;
        const double durMs = n.lengthTicks * 60000.0 / (std::max(20.0, tempo) * core::kTicksPerBeat);
        core::Envelope& e = n.envelope;
        double start = 100.0, middle = 100.0, end = 100.0, middleMs = 0.0;
        switch (preset) {
        case EnvelopePreset::Flat: break;
        case EnvelopePreset::SoftAttack: start = 35.0; middleMs = std::min(150.0, durMs * 0.35); break;
        case EnvelopePreset::SoftEnding: end = 35.0; middleMs = durMs * 0.55; break;
        case EnvelopePreset::Crescendo: start = middle = 50.0; end = 115.0; break;
        case EnvelopePreset::Decrescendo: start = middle = 115.0; end = 50.0; break;
        case EnvelopePreset::Accent: start = 140.0; middleMs = std::min(90.0, durMs * 0.3); break;
        }
        // P1P4 holds each corner with two points.
        if (e.p1 > 0.0 && e.v1 > 0.0) e.v1 = start;
        e.v2 = start;
        e.p5 = middleMs;
        e.v5 = middle;
        e.v3 = end;
        if (e.p4 > 0.0 && e.v4 > 0.0) e.v4 = end;
        ++count;
    }
    return count;
}

} // namespace utau::audio
