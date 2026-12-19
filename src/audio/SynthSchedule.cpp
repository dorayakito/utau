// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/DspUtils.hpp"
#include "audio/SynthInternal.hpp"
#include "core/JapanesePhonemizer.hpp"
#include "core/PitchCurve.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace utau::audio::detail {

double ticksToSeconds(int ticks, double tempo) {
    const double beats = static_cast<double>(ticks) / static_cast<double>(core::kTicksPerBeat);
    return beats * (60.0 / std::max(20.0, tempo));
}

std::vector<int> buildPitchCurveCents(const std::vector<core::Note>& sortedNotes, size_t noteIndex,
                                      double startSec, double durationSec, double tempo, bool mode2) {
    // The sample of a note sounds outside the span where the note owns the pitch: its
    // preutterance plays over the end of the previous note, and the next note's glide starts
    // before this one ends. pitchLineAtTime follows the line across them, as the piano roll does.
    const int noteNum = sortedNotes[noteIndex].noteNum;
    const size_t steps = static_cast<size_t>(std::max(1.0, std::ceil((durationSec * 1000.0) / 5.0)));
    core::PitchCursor pitchLine(sortedNotes, noteIndex, tempo, mode2);
    std::vector<int> curve(steps, 0);
    for (size_t i = 0; i < steps; ++i) {
        const double tSec = startSec + static_cast<double>(i) * 0.005;
        const double pitch = pitchLine.at(tSec);
        curve[i] = static_cast<int>(std::round((pitch - noteNum) * 100.0));
    }
    return curve;
}

namespace {

// Consonant velocity stretches the recorded lead-in on the same time scale
// as the resamplers. Explicit UST timings already refer to the output.
double consonantStretch(const core::Note& note) {
    return std::exp2(1.0 - std::clamp(note.velocity, 0, 200) / 100.0);
}

/// Crossfade length wanted at the head of `nxt`. An explicit VoiceOverlap is honoured
/// (5 ms anti-click floor). Otherwise it is the overlap of the oto.ini. If the user set a
/// minimum, shorter overlaps are lengthened up to it, capped at 80% of the preutterance so the previous note never
/// sounds past the incoming vowel onset (keeps plosives like "k" crisp).
double desiredCrossfadeSec(const ScheduledNote& nxt, double minCrossfadeSec) {
    constexpr double kAntiClickSec = 0.005;
    if (nxt.overlapExplicit) return std::max(kAntiClickSec, nxt.overlapSec);
    const double autoFloor = std::min(minCrossfadeSec, 0.8 * nxt.preutterSec);
    return std::max({kAntiClickSec, nxt.overlapSec, autoFloor});
}

/// CV-VC banks: a syllable's consonant is preceded by a VC transition ("a k") that carries the
/// previous vowel into it. The transition is inserted as its own item right before the CV note,
/// landing its consonant on the note start. Pitch comes from the CV note (same origIdx). When
/// no transition exists (e.g. VCV or CV banks) the schedule is left unchanged.
void insertVcTransitions(std::vector<ScheduledNote>& sched, const std::vector<core::Note>& sorted,
                         VoicebankCache& cache, double projectTempo) {
    if (sched.empty() || !cache.autoVcv()) return;
    std::vector<ScheduledNote> out;
    out.reserve(sched.size() * 2);

    for (size_t k = 0; k < sched.size(); ++k) {
        ScheduledNote& cur = sched[k];
        const core::Note& curNote = sorted[cur.origIdx];
        const bool canHaveVc = !cur.isFallback && cur.oto && cur.wav && !core::isContinuationLyric(curNote.lyric);
        const std::string consonant = canHaveVc ? core::syllableConsonant(curNote.lyric) : std::string();

        if (!consonant.empty()) {
            // Adjacent to the previous note with a vowel: "<vowel> <consonant>". Otherwise a
            // phrase start: "- <consonant>" (silence into the syllable).
            std::string key;
            if (k > 0) {
                const int gapTicks = curNote.startTick - sched[k - 1].endTick;
                const double gapSec = (gapTicks > 0) ? ticksToSeconds(gapTicks, projectTempo) : 0.0;
                if (gapTicks >= -20 && gapSec <= 0.025) {
                    const std::string vowel = core::extractTrailingVowel(sched[k - 1].phoneme);
                    if (!vowel.empty()) key = vowel + " " + consonant;
                }
            }
            if (key.empty()) key = "- " + consonant;

            const core::OtoEntry* vo = cache.findAlias(key, curNote.noteNum);
            std::shared_ptr<const core::WavData> vwav = vo ? cache.getWav(vo->wavFile) : nullptr;
            if (vo && vwav) {
                const double stretch = consonantStretch(curNote);
                ScheduledNote vc;
                vc.origIdx = cur.origIdx;
                vc.noteTempo = cur.noteTempo;
                vc.nominalStartSec = cur.nominalStartSec;
                vc.oto = vo;
                vc.wav = vwav;
                // The transition's head must not start before the previous note's own start.
                const double headroom = (k > 0) ? std::max(0.0, cur.nominalStartSec - (sched[k - 1].actualStartSec + 0.01))
                                                : std::max(0.0, cur.nominalStartSec);
                // The transition must start no later than the CV it leads into, or the CV's head would
                // be written before already-emitted audio (streaming assumes item starts never decrease).
                // Prefer a longer transition head, up to the room the previous note leaves, and only
                // then shorten the CV's own preutter.
                vc.preutterSec = std::min(std::max(std::max(0.0, vo->preutteranceMs * stretch / 1000.0), cur.preutterSec),
                                          headroom);
                if (cur.nominalStartSec - cur.preutterSec < vc.nominalStartSec - vc.preutterSec) {
                    cur.preutterSec = std::max(0.0, vc.preutterSec);
                    cur.actualStartSec = cur.nominalStartSec - cur.preutterSec;
                }
                // The note's own overlap is its crossfade with the previous note, which is now the
                // transition's. Between the transition and the syllable it stays automatic.
                vc.overlapSec = cur.overlapExplicit ? cur.overlapSec : std::max(0.0, vo->overlapMs * stretch / 1000.0);
                vc.overlapExplicit = cur.overlapExplicit;
                cur.overlapSec = std::min(std::max(0.0, cur.oto->overlapMs * stretch / 1000.0), cur.preutterSec);
                cur.overlapExplicit = false;
                vc.durSec = std::max(0.05, cur.preutterSec + 0.02);
                vc.nominalEndSec = vc.nominalStartSec + vc.durSec;
                vc.actualStartSec = vc.nominalStartSec - vc.preutterSec;
                vc.effOverlapSec = vc.overlapSec;
                out.push_back(std::move(vc));
            }
        }
        out.push_back(sched[k]);
    }
    sched = std::move(out);
}

} // namespace

/// Pass 1 + 2 of rendering: resolves aliases, preutterance/overlap and the actual
/// start/end of every audible note. Shared by rendering and the UI's transition view.
std::vector<ScheduledNote> buildSchedule(const core::Project& project, const std::vector<core::Note>& sorted,
                                         VoicebankCache& cache, int startTick, double originSec, double minCrossfadeSec) {
    // Pass 1: Note filtering, alias resolution, & timeline scheduling
    std::vector<ScheduledNote> sched;
    sched.reserve(sorted.size());

    // A seek still needs the preceding phoneme for VCV and resumed "+" notes.
    // Resolve context before clipping the already elapsed audio below.
    size_t first = 0;
    if (startTick > 0) {
        while (first < sorted.size() && sorted[first].startTick + sorted[first].lengthTicks <= startTick) ++first;
        while (first > 0) {
            const auto& lyric = sorted[--first].lyric;
            if (lyric != "R" && lyric != "r" && !lyric.empty() && !core::isContinuationLyric(lyric)) break;
        }
    }
    for (size_t origIdx = first; origIdx < sorted.size(); ++origIdx) {
        const auto& note = sorted[origIdx];
        if (note.lyric == "R" || note.lyric == "r" || note.lyric.empty()) {
            continue;
        }
        // Sung as part of the note it extends (added to that item below).
        if (core::isTiedToPrevious(sorted, origIdx, project.tempo)) continue;
        size_t lastIdx = origIdx;
        while (core::isTiedToPrevious(sorted, lastIdx + 1, project.tempo)) ++lastIdx;
        const core::Note& lastNote = sorted[lastIdx];

        ScheduledNote item;
        item.origIdx = origIdx;
        item.endTick = lastNote.startTick + lastNote.lengthTicks;
        item.phoneme = note.lyric;
        item.noteTempo = note.tempoOverride.value_or(project.tempo);
        item.nominalStartSec = ticksToSeconds(note.startTick, project.tempo) - originSec;
        item.durSec = std::max(0.01, ticksToSeconds(note.lengthTicks, item.noteTempo));
        for (size_t i = origIdx + 1; i <= lastIdx; ++i) {
            const double partStart = ticksToSeconds(sorted[i].startTick, project.tempo) - originSec;
            const double partDur = ticksToSeconds(sorted[i].lengthTicks, sorted[i].tempoOverride.value_or(project.tempo));
            item.tied.push_back({i, partStart});
            item.durSec = std::max(item.durSec, partStart + partDur - item.nominalStartSec);
        }
        item.nominalEndSec = item.nominalStartSec + item.durSec;

        const size_t k = sched.size();
        std::string prevLyric;
        int gapTicks = 0;
        double gapSec = 0.0;
        if (k > 0) {
            gapTicks = note.startTick - sched[k - 1].endTick;
            gapSec = (gapTicks > 0) ? ticksToSeconds(gapTicks, project.tempo) : 0.0;
            if (gapTicks >= -20 && gapSec <= 0.025) {
                prevLyric = sched[k - 1].phoneme;
            }
        }

        item.oto = cache.findOto(note.lyric, note.noteNum, prevLyric);
        if (item.oto) {
            item.wav = cache.getWav(item.oto->wavFile);
        }
        item.isFallback = !(item.oto && item.wav);

        const double stretch = consonantStretch(note);
        if (!item.isFallback) {
            item.preutterSec = note.preUtteranceOverrideMs.has_value()
                ? std::max(0.0, *note.preUtteranceOverrideMs / 1000.0)
                : std::max(0.0, item.oto->preutteranceMs * stretch / 1000.0);
            item.overlapExplicit = note.voiceOverlapOverrideMs.has_value();
            item.overlapSec = note.voiceOverlapOverrideMs.has_value()
                ? std::max(0.0, *note.voiceOverlapOverrideMs / 1000.0)
                : std::max(0.0, item.oto->overlapMs * stretch / 1000.0);
        } else {
            item.preutterSec = 0.0;
            item.overlapSec = 0.0;
        }

        if (k > 0) {
            const double prevDurSec = sched[k - 1].durSec;
            double availPrevSec = 0.0;
            if (gapTicks < 0) {
                const double prevFloorSec = std::max(
                    sched[k - 1].actualStartSec + 0.01,
                    sched[k - 1].nominalStartSec + prevDurSec * 0.5);
                availPrevSec = std::max(0.0, item.nominalStartSec - prevFloorSec);
            } else if (gapSec > 0.025) {
                availPrevSec = gapSec;
            } else {
                availPrevSec = gapSec + prevDurSec * 0.5;
            }

            if (item.preutterSec > availPrevSec && item.preutterSec > 1e-4) {
                item.stpExtraMs = (item.preutterSec - availPrevSec) * 1000.0 / stretch;
                // The skipped head (stp) keeps the sample's own timing: the lead-in becomes what fits,
                // and the crossfade with the previous note is limited to that lead-in instead of
                // being squeezed. The previous note then keeps sounding until this note starts.
                item.preutterSec = availPrevSec;
                item.overlapSec = std::min(item.overlapSec, item.preutterSec);
            }
            if (gapTicks < 0 && item.nominalStartSec - item.preutterSec < sched[k - 1].actualStartSec + 0.01) {
                item.preutterSec = std::max(0.0, item.nominalStartSec - (sched[k - 1].actualStartSec + 0.01));
                if (item.preutterSec == 0.0 && item.nominalStartSec <= sched[k - 1].actualStartSec + 0.01) {
                    item.overlapSec = 0.0;
                }
            }
        }

        // Continuation that is not adjacent to what it extends (a gap in between): resume the
        // previous sample past its consonant (stp), so the vowel returns without a new attack.
        if (core::isContinuationLyric(note.lyric) && k > 0) item.phoneme = sched[k - 1].phoneme;
        if (core::isContinuationLyric(note.lyric) && k > 0 && !sched[k - 1].isFallback &&
            sched[k - 1].oto && sched[k - 1].wav) {
            const auto& prevNote = sched[k - 1];
            item.oto = prevNote.oto;
            item.wav = prevNote.wav;
            item.isFallback = false;
            // A short lead-in equal to the crossfade gives the legato join; there is no consonant.
            // Never shorter than the 5 ms anti-click floor, even when the previous oto has no overlap.
            item.overlapSec = std::clamp(prevNote.overlapSec, 0.005, 0.010);
            item.preutterSec = item.overlapSec;
            item.overlapExplicit = false;
            item.stpExtraMs = prevNote.oto->consonantMs;
        }

        item.actualStartSec = item.nominalStartSec - item.preutterSec;
        item.effOverlapSec = item.overlapSec;
        sched.push_back(std::move(item));
    }

    insertVcTransitions(sched, sorted, cache, project.tempo);

    // Right-to-left resolution of actualEndSec[k], effOverlapSec[k+1], and hasNextOverlap[k]
    if (!sched.empty()) {
        const size_t n = sched.size();
        for (auto& s : sched) {
            s.effOverlapSec = s.overlapSec;
        }
        sched[n - 1].actualEndSec = sched[n - 1].nominalEndSec;
        sched[n - 1].hasNextOverlap = false;
        for (size_t k = n - 1; k-- > 0;) {
            auto& cur = sched[k];
            auto& nxt = sched[k + 1];
            if (nxt.actualStartSec < cur.nominalEndSec && nxt.actualStartSec > cur.actualStartSec) {
                const double resolvedNextDur = std::max(0.01, nxt.actualEndSec - nxt.actualStartSec);
                double effOvl = std::min(desiredCrossfadeSec(nxt, minCrossfadeSec), 0.75 * resolvedNextDur);
                cur.actualEndSec = std::max(cur.actualStartSec + 0.01, nxt.actualStartSec + effOvl);
                effOvl = std::clamp(cur.actualEndSec - nxt.actualStartSec, 0.0, resolvedNextDur);
                nxt.effOverlapSec = effOvl;
                cur.hasNextOverlap = (effOvl > 0.0);
            } else {
                cur.actualEndSec = cur.nominalEndSec;
                cur.hasNextOverlap = false;
            }
        }

        std::erase_if(sched, [](const auto& s) { return s.actualEndSec <= 0.0; });
    }

    return sched;
}

} // namespace utau::audio::detail
