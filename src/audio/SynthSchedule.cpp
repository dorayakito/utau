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

double ticksToSeconds(int ticks, double tempo) {
    const double beats = static_cast<double>(ticks) / static_cast<double>(core::kTicksPerBeat);
    return beats * (60.0 / std::max(20.0, tempo));
}

std::vector<int> buildPitchCurveCents(const std::vector<core::Note>& sortedNotes, size_t noteIndex,
                                      double startSec, double durationSec, double tempo, bool mode2) {
    const core::Note& note = sortedNotes[noteIndex];

    // The pitch a note draws before its own start (portamento in, control points before PBS) is
    // part of the NEXT note, and it lies inside this note's span. Once that next note's window
    // begins, its curve is what sounds, as the piano roll shows it. Rests are skipped.
    size_t nextIdx = noteIndex + 1;
    while (nextIdx < sortedNotes.size() &&
           (sortedNotes[nextIdx].lyric == "R" || sortedNotes[nextIdx].lyric == "r")) {
        ++nextIdx;
    }
    const bool hasNext = mode2 && nextIdx < sortedNotes.size();
    double nextWindowStartSec = std::numeric_limits<double>::infinity();
    if (hasNext) {
        double minMs = 0.0, maxMs = 0.0;
        core::pitchCurveExtentMs(sortedNotes, nextIdx, tempo, mode2, minMs, maxMs);
        const core::Note& nn = sortedNotes[nextIdx];
        nextWindowStartSec = ticksToSeconds(nn.startTick, nn.tempoOverride.value_or(tempo)) + minMs / 1000.0;
    }

    const size_t steps = static_cast<size_t>(std::max(1.0, std::ceil((durationSec * 1000.0) / 5.0)));
    std::vector<int> curve(steps, 0);
    for (size_t i = 0; i < steps; ++i) {
        const double tSec = startSec + static_cast<double>(i) * 0.005;
        const size_t owner = (hasNext && tSec >= nextWindowStartSec) ? nextIdx : noteIndex;
        const double pitch = core::evaluatePitchAtTime(sortedNotes, owner, tSec, tempo, mode2);
        double cents = (pitch - note.noteNum) * 100.0;
        // The note's own vibrato rides on its pitch while the note still owns the window.
        if (owner == noteIndex) {
            cents += core::vibratoCentsAtTime(note, tSec, tempo);
        }
        curve[i] = static_cast<int>(std::round(cents));
    }
    return curve;
}

namespace {


/// "+" and "-" continue the previous phoneme (OpenUTAU / Synthesizer V convention): the
/// note sustains the previous sample, starting past its consonant, with no new attack.
bool isContinuationLyric(const std::string& lyric) {
    return lyric == "+" || lyric == "-";
}

/// Crossfade length wanted at the head of `nxt`. An explicit VoiceOverlap is honoured
/// (5 ms anti-click floor). Otherwise very short oto overlaps are lengthened up to
/// kMinAutoCrossfadeSec, capped at 80% of the preutterance so the previous note never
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
    if (sched.size() < 1) return;
    std::vector<ScheduledNote> out;
    out.reserve(sched.size() * 2);

    for (size_t k = 0; k < sched.size(); ++k) {
        ScheduledNote& cur = sched[k];
        const core::Note& curNote = sorted[cur.origIdx];
        const bool canHaveVc = !cur.isFallback && cur.oto && cur.wav && !isContinuationLyric(curNote.lyric);
        const std::string consonant = canHaveVc ? core::syllableConsonant(curNote.lyric) : std::string();

        if (!consonant.empty()) {
            // Adjacent to the previous note with a vowel: "<vowel> <consonant>". Otherwise a
            // phrase start: "- <consonant>" (silence into the syllable).
            std::string key;
            if (k > 0) {
                const core::Note& prevNote = sorted[sched[k - 1].origIdx];
                const int gapTicks = curNote.startTick - (prevNote.startTick + prevNote.lengthTicks);
                const double gapSec = (gapTicks > 0) ? ticksToSeconds(gapTicks, projectTempo) : 0.0;
                if (gapTicks >= -20 && gapSec <= 0.025) {
                    const std::string vowel = core::extractTrailingVowel(prevNote.lyric);
                    if (!vowel.empty()) key = vowel + " " + consonant;
                }
            }
            if (key.empty()) key = "- " + consonant;

            const core::OtoEntry* vo = cache.findAlias(key, curNote.noteNum);
            std::shared_ptr<const core::WavData> vwav = vo ? cache.getWav(vo->wavFile) : nullptr;
            if (vo && vwav) {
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
                vc.preutterSec = std::min(std::max(std::max(0.0, vo->preutteranceMs / 1000.0), cur.preutterSec),
                                          headroom);
                if (cur.nominalStartSec - cur.preutterSec < vc.nominalStartSec - vc.preutterSec) {
                    cur.preutterSec = std::max(0.0, vc.preutterSec);
                    cur.actualStartSec = cur.nominalStartSec - cur.preutterSec;
                }
                vc.overlapSec = std::max(0.0, vo->overlapMs / 1000.0);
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

    for (size_t origIdx = 0; origIdx < sorted.size(); ++origIdx) {
        const auto& note = sorted[origIdx];
        if (note.lyric == "R" || note.lyric == "r" || note.lyric.empty()) {
            continue;
        }
        if (note.startTick + note.lengthTicks <= startTick) {
            continue;
        }

        ScheduledNote item;
        item.origIdx = origIdx;
        item.noteTempo = note.tempoOverride.value_or(project.tempo);
        item.nominalStartSec = ticksToSeconds(note.startTick, project.tempo) - originSec;
        item.durSec = std::max(0.01, ticksToSeconds(note.lengthTicks, item.noteTempo));
        item.nominalEndSec = item.nominalStartSec + item.durSec;

        const size_t k = sched.size();
        std::string prevLyric;
        int gapTicks = 0;
        double gapSec = 0.0;
        if (k > 0) {
            const auto& prev = sorted[sched[k - 1].origIdx];
            gapTicks = note.startTick - (prev.startTick + prev.lengthTicks);
            gapSec = (gapTicks > 0) ? ticksToSeconds(gapTicks, project.tempo) : 0.0;
            if (gapTicks >= -20 && gapSec <= 0.025) {
                prevLyric = prev.lyric;
            }
        }

        item.oto = cache.findOto(note.lyric, note.noteNum, prevLyric);
        if (item.oto) {
            item.wav = cache.getWav(item.oto->wavFile);
        }
        item.isFallback = !(item.oto && item.wav);

        if (!item.isFallback) {
            item.preutterSec = note.preUtteranceOverrideMs.has_value()
                ? std::max(0.0, *note.preUtteranceOverrideMs / 1000.0)
                : std::max(0.0, item.oto->preutteranceMs / 1000.0);
            item.overlapExplicit = note.voiceOverlapOverrideMs.has_value();
        item.overlapSec = note.voiceOverlapOverrideMs.has_value()
                ? std::max(0.0, *note.voiceOverlapOverrideMs / 1000.0)
                : std::max(0.0, item.oto->overlapMs / 1000.0);
        } else {
            item.preutterSec = 0.0;
            item.overlapSec = 0.0;
        }

        if (k > 0) {
            const auto& prev = sorted[sched[k - 1].origIdx];
            double availPrevSec = 0.0;
            if (gapTicks < 0) {
                const double prevTempo = prev.tempoOverride.value_or(project.tempo);
                const double prevDurSec = std::max(0.01, ticksToSeconds(prev.lengthTicks, prevTempo));
                const double prevFloorSec = std::max(
                    sched[k - 1].actualStartSec + 0.01,
                    sched[k - 1].nominalStartSec + prevDurSec * 0.5);
                availPrevSec = std::max(0.0, item.nominalStartSec - prevFloorSec);
            } else if (gapSec > 0.025) {
                availPrevSec = gapSec;
            } else {
                const double prevTempo = prev.tempoOverride.value_or(project.tempo);
                const double prevDurSec = std::max(0.01, ticksToSeconds(prev.lengthTicks, prevTempo));
                availPrevSec = gapSec + prevDurSec * 0.5;
            }

            if (item.preutterSec > availPrevSec && item.preutterSec > 1e-4) {
                const double scale = availPrevSec / item.preutterSec;
                item.stpExtraMs = (item.preutterSec - availPrevSec) * 1000.0;
                // The skipped head (stp) keeps the sample's own timing: the lead-in becomes what fits,
                // and the crossfade with the previous note is limited to that lead-in instead of
                // being squeezed. The previous note then keeps sounding until this note starts.
                item.preutterSec *= scale;
                item.overlapSec = std::min(item.overlapSec, item.preutterSec);
            }
            if (gapTicks < 0 && item.nominalStartSec - item.preutterSec < sched[k - 1].actualStartSec + 0.01) {
                item.preutterSec = std::max(0.0, item.nominalStartSec - (sched[k - 1].actualStartSec + 0.01));
                if (item.preutterSec == 0.0 && item.nominalStartSec <= sched[k - 1].actualStartSec + 0.01) {
                    item.overlapSec = 0.0;
                }
            }
        }

        // Continuation: reuse the previous note's sample, skipping its consonant (stp), with a
        // short crossfade lead-in, so the vowel sustains without a new attack.
        if (isContinuationLyric(note.lyric) && k > 0 && !sched[k - 1].isFallback &&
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
    bool pruned = true;
    while (pruned && !sched.empty()) {
        pruned = false;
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

        for (size_t k = 0; k < sched.size();) {
            if (sched[k].actualEndSec <= 0.0) {
                sched.erase(sched.begin() + static_cast<ptrdiff_t>(k));
                pruned = true;
            } else {
                ++k;
            }
        }
    }

    return sched;
}

} // namespace utau::audio::detail
