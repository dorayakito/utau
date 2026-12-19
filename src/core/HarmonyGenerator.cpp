// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
// C++ port of HarmGenEdit from UtauV (MIT License, Copyright (c) 2014 StAkira and the
// OpenUtau / UtauV contributors). See HarmonyGenerator.hpp.

#include "core/HarmonyGenerator.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <random>
#include <unordered_set>

namespace utau::core::harmony {
namespace {

int pmod(int value, int divisor) {
    const int r = value % divisor;
    return r < 0 ? r + divisor : r;
}

bool contains(const std::vector<int>& v, int x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

bool isRest(const Note& n) {
    return n.lyric == "R" || n.lyric == "r" || n.lengthTicks <= 0;
}

constexpr double kMajorProfile[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 3.78, 2.14, 4.04, 2.0, 3.5};
constexpr double kMinorProfile[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 2.53, 4.48, 2.42, 3.17, 2.35};

double correlation(const double (&hist)[12], const double (&profile)[12], int keyIndex) {
    double hMean = 0, pMean = 0;
    for (int i = 0; i < 12; ++i) { hMean += hist[i]; pMean += profile[i]; }
    hMean /= 12.0;
    pMean /= 12.0;
    double num = 0, hVar = 0, pVar = 0;
    for (int rel = 0; rel < 12; ++rel) {
        const double h = hist[(keyIndex + rel) % 12] - hMean;
        const double p = profile[rel] - pMean;
        num += h * p;
        hVar += h * h;
        pVar += p * p;
    }
    const double den = std::sqrt(hVar * pVar);
    return den > 1e-9 ? num / den : 0.0;
}

struct Style {
    std::string name;
    std::vector<int> preferredIntervals;
    double movementWeight, dissonanceWeight, chordBonus, scalePenalty, jitter, wideIntervalPenalty;
};

const std::vector<Style>& styles() {
    static const std::vector<Style> s = {
        {"Pop", {3, 4, 7, 8, 9}, 0.35, 2.2, -1.2, 0.4, 0.0, 0.6},
        {"Choir", {3, 4, 5, 7, 8, 9, 12}, 0.25, 2.6, -1.4, 0.6, 0.0, 0.8},
        {"Cinematic", {7, 12, 19}, 0.18, 1.8, -1.0, 0.5, 0.0, 0.4},
        {"Randomized Human", {3, 4, 7, 8, 9}, 0.35, 2.1, -1.1, 0.4, 0.6, 0.6},
    };
    return s;
}

const Style& styleByName(const std::string& name) {
    for (const auto& s : styles()) {
        if (s.name == name) return s;
    }
    return styles().front();
}

struct Chord {
    int root = 0;
    std::string quality;
    std::vector<int> tones;
};

struct Candidate {
    Chord chord;
    bool diatonic = false;
    double prior = 0.0;
};

struct ChordWindow {
    int start = 0, end = 0;
    Chord chord;
    double confidence = 0.0;
    bool lowConfidence = false;
};

struct Event {
    const Note* note;
    int index; ///< Position in the melody, for stable ordering
};

std::vector<int> scalePcs(int keyIndex, bool minor) {
    static const int maj[7] = {0, 2, 4, 5, 7, 9, 11};
    static const int min[7] = {0, 2, 3, 5, 7, 8, 10};
    std::vector<int> out;
    for (int i : (minor ? min : maj)) out.push_back((keyIndex + i) % 12);
    return out;
}

std::vector<int> tonicChordPcs(int keyIndex, bool minor) {
    return {pmod(keyIndex, 12), pmod(keyIndex + (minor ? 3 : 4), 12), pmod(keyIndex + 7, 12)};
}

double strongBeatFactor(int position, int ticksPerBeat, int beatsPerBar, int beatUnit) {
    const int beatTicks = static_cast<int>(ticksPerBeat * (4.0 / beatUnit));
    const int barTicks = beatTicks * beatsPerBar;
    if (barTicks > 0 && pmod(position, barTicks) == 0) return 1.0;
    if (beatTicks > 0 && pmod(position, beatTicks) == 0) return 0.7;
    return 0.4;
}

void addCandidate(std::vector<Candidate>& out, int root, const std::string& quality,
                  const std::vector<int>& intervals, const std::vector<int>& scale, int keyIndex,
                  bool minor, bool strictDiatonic) {
    Chord chord{root, quality, {}};
    for (int i : intervals) chord.tones.push_back(pmod(root + i, 12));
    bool diatonic = contains(scale, root) &&
                    std::all_of(chord.tones.begin(), chord.tones.end(), [&](int t) { return contains(scale, t); });
    if (minor && root == pmod(keyIndex + 7, 12) && (quality == "maj" || quality == "7")) diatonic = true;
    if (strictDiatonic && !diatonic) return;
    double prior = diatonic ? 0.40 : -0.90;
    if (root == keyIndex) prior += 0.15;
    if (root == pmod(keyIndex + 7, 12)) prior += 0.08;
    if (root == pmod(keyIndex + 5, 12)) prior += 0.06;
    if (quality.rfind("sus", 0) == 0) prior -= 0.22;
    if (quality == "dim" || quality == "m7b5") prior -= 0.18;
    if (quality.find('7') != std::string::npos) prior -= 0.04;
    out.push_back({std::move(chord), diatonic, prior});
}

std::vector<double> observation(const std::vector<Candidate>& cands, const double (&hist)[12], double total) {
    std::vector<double> scores(cands.size());
    for (size_t i = 0; i < cands.size(); ++i) {
        const auto& c = cands[i];
        if (total <= 0) {
            scores[i] = c.prior;
            continue;
        }
        double chordWeight = 0;
        for (int pc : c.chord.tones) chordWeight += hist[pc];
        const double nonChord = std::max(0.0, total - chordWeight);
        double score = (chordWeight / total) * 4.0 - (nonChord / total) * 2.5 + c.prior;
        const int root = c.chord.root;
        const int third = c.chord.tones.size() > 1 ? c.chord.tones[1] : root;
        const int fifth = c.chord.tones.size() > 2 ? c.chord.tones[2] : root;
        score += hist[root] / total * 0.12 + hist[third] / total * 0.08 + hist[fifth] / total * 0.05;
        scores[i] = score;
    }
    return scores;
}

double initialPrior(const Candidate& c, int keyIndex) {
    if (c.chord.root == keyIndex && (c.chord.quality == "maj" || c.chord.quality == "min")) return 0.30;
    if (c.chord.root == pmod(keyIndex + 5, 12)) return 0.12;
    if (c.chord.root == pmod(keyIndex + 7, 12)) return 0.10;
    return 0.0;
}

double transition(const Candidate& prev, const Candidate& cur, int keyIndex) {
    if (prev.chord.root == cur.chord.root && prev.chord.quality == cur.chord.quality) return 0.42;
    int common = 0;
    for (int t : prev.chord.tones) {
        if (contains(cur.chord.tones, t)) ++common;
    }
    const int rootDistance = pmod(cur.chord.root - prev.chord.root, 12);
    double score = common * 0.08 - 0.12;
    if (rootDistance == 5 || rootDistance == 7) score += 0.22;
    if (prev.chord.root == pmod(keyIndex + 7, 12) && cur.chord.root == keyIndex) score += 0.35;
    if (prev.chord.root == pmod(keyIndex + 2, 12) && cur.chord.root == pmod(keyIndex + 7, 12)) score += 0.18;
    return score;
}

/// Viterbi over chord candidates, one observation per window.
std::vector<ChordWindow> estimateChords(const std::vector<Event>& notes, int keyIndex, bool minor,
                                        int windowTicks, const Options& o, bool strictDiatonic) {
    std::vector<ChordWindow> windows;
    if (notes.empty() || windowTicks <= 0) return windows;
    int minStart = std::numeric_limits<int>::max(), maxEnd = std::numeric_limits<int>::min();
    for (const auto& e : notes) {
        minStart = std::min(minStart, e.note->startTick);
        maxEnd = std::max(maxEnd, e.note->startTick + e.note->lengthTicks);
    }
    const auto scale = scalePcs(keyIndex, minor);

    std::vector<std::pair<std::string, std::vector<int>>> triads = {
        {"maj", {0, 4, 7}}, {"min", {0, 3, 7}}, {"dim", {0, 3, 6}}};
    if (o.allowSus) {
        triads.push_back({"sus2", {0, 2, 7}});
        triads.push_back({"sus4", {0, 5, 7}});
    }
    const std::vector<std::pair<std::string, std::vector<int>>> sevenths = {
        {"maj7", {0, 4, 7, 11}}, {"7", {0, 4, 7, 10}}, {"min7", {0, 3, 7, 10}}, {"m7b5", {0, 3, 6, 10}}};

    std::vector<Candidate> cands;
    for (int root = 0; root < 12; ++root) {
        for (const auto& [q, iv] : triads) addCandidate(cands, root, q, iv, scale, keyIndex, minor, strictDiatonic);
        if (o.allowSevenths) {
            for (const auto& [q, iv] : sevenths) addCandidate(cands, root, q, iv, scale, keyIndex, minor, strictDiatonic);
        }
    }
    if (cands.empty()) cands.push_back({{keyIndex, "scale", scale}, true, 0.0});

    const int firstWindow = static_cast<int>(std::floor(minStart / static_cast<double>(windowTicks))) * windowTicks;
    std::vector<std::vector<double>> obs;
    for (int start = firstWindow; start < maxEnd; start += windowTicks) {
        const int end = start + windowTicks;
        double hist[12] = {};
        double total = 0.0;
        for (const auto& e : notes) {
            const int ns = e.note->startTick, ne = ns + e.note->lengthTicks;
            const int overlap = std::min(ne, end) - std::max(ns, start);
            if (overlap <= 0) continue;
            const double beat = strongBeatFactor(ns, kTicksPerBeat, o.beatsPerBar, o.beatUnit);
            const double w = std::max(0.05, o.weakBeatWeight + beat * (o.strongBeatWeight - o.weakBeatWeight));
            hist[pmod(e.note->noteNum, 12)] += overlap * w;
            total += overlap * w;
        }
        obs.push_back(observation(cands, hist, total));
    }
    if (obs.empty()) return windows;

    const size_t W = obs.size(), C = cands.size();
    std::vector<double> dp(W * C);
    std::vector<int> back(W * C, -1);
    for (size_t c = 0; c < C; ++c) dp[c] = obs[0][c] + initialPrior(cands[c], keyIndex);
    for (size_t w = 1; w < W; ++w) {
        for (size_t c = 0; c < C; ++c) {
            double best = -std::numeric_limits<double>::infinity();
            int bestPrev = 0;
            for (size_t p = 0; p < C; ++p) {
                const double s = dp[(w - 1) * C + p] + transition(cands[p], cands[c], keyIndex);
                if (s > best) { best = s; bestPrev = static_cast<int>(p); }
            }
            dp[w * C + c] = obs[w][c] + best;
            back[w * C + c] = bestPrev;
        }
    }
    int sel = 0;
    double finalScore = -std::numeric_limits<double>::infinity();
    for (size_t c = 0; c < C; ++c) {
        if (dp[(W - 1) * C + c] > finalScore) { finalScore = dp[(W - 1) * C + c]; sel = static_cast<int>(c); }
    }
    std::vector<int> selected(W, 0);
    for (size_t w = W; w-- > 0;) {
        selected[w] = sel;
        sel = back[w * C + static_cast<size_t>(sel)];
        if (sel < 0) break;
    }
    for (size_t w = 0; w < W; ++w) {
        const int start = firstWindow + static_cast<int>(w) * windowTicks;
        const int c = selected[w];
        double nextBest = -std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < C; ++i) {
            if (static_cast<int>(i) != c) nextBest = std::max(nextBest, obs[w][i]);
        }
        const double margin = obs[w][static_cast<size_t>(c)] - nextBest;
        const double conf = std::isinf(margin) ? 0.0 : 1.0 - std::exp(-std::max(0.0, margin));
        windows.push_back({start, start + windowTicks, cands[static_cast<size_t>(c)].chord, conf,
                           conf < o.chordConfidenceThreshold});
    }
    return windows;
}

const ChordWindow* chordAt(const std::vector<ChordWindow>& chords, int position) {
    if (chords.empty()) return nullptr;
    for (const auto& c : chords) {
        if (c.start <= position && position < c.end) return &c;
    }
    return &chords.back();
}

std::vector<int> buildCandidates(const std::vector<int>& pcs, int minPitch, int maxPitch) {
    if (minPitch > maxPitch) std::swap(minPitch, maxPitch);
    std::vector<int> out;
    for (int p = minPitch; p <= maxPitch; ++p) {
        if (contains(pcs, pmod(p, 12))) out.push_back(p);
    }
    if (out.empty()) {
        for (int p = minPitch; p <= maxPitch; ++p) out.push_back(p);
    }
    return out;
}

double intervalCost(int interval, const Style& style) {
    const int a = std::abs(interval);
    if (contains(style.preferredIntervals, a)) return 0.0;
    const int ic = a % 12;
    if (a > 12 && contains(style.preferredIntervals, ic)) return 0.2;
    if (ic == 0) return a == 0 ? 0.8 : 0.35;
    if (ic == 1 || ic == 2 || ic == 6 || ic == 11) return 2.5;
    return 0.8;
}

std::vector<int> voiceOrder(const std::vector<std::pair<int, int>>& ranges) {
    std::vector<int> idx(ranges.size());
    std::iota(idx.begin(), idx.end(), 0);
    std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
        return (ranges[a].first + ranges[a].second) < (ranges[b].first + ranges[b].second);
    });
    return idx;
}

/// -1 = below the melody, +1 = above, 0 = either.
int expectedSide(int lo, int hi) {
    if (hi < 0) return -1;
    if (lo > 0) return 1;
    return 0;
}

std::vector<std::pair<int, int>> defaultRanges(const std::string& style, int n, bool sustained) {
    if (sustained) {
        const std::vector<std::pair<int, int>> pool = {{-24, -13}, {-19, -10}, {-14, -7}, {-9, -3},
                                                       {3, 9},     {7, 14},    {10, 19},  {15, 24}};
        if (n == 1) return {pool[3]};
        std::vector<std::pair<int, int>> out;
        for (int i = 0; i < n; ++i) {
            out.push_back(pool[static_cast<size_t>(std::lround(i * (pool.size() - 1.0) / (n - 1)))]);
        }
        return out;
    }
    std::vector<std::pair<int, int>> presets;
    if (style == "Cinematic") presets = {{-12, -5}, {7, 14}, {12, 19}, {-19, -12}};
    else if (style == "Randomized Human") presets = {{-8, -3}, {3, 9}, {10, 17}, {-16, -10}};
    else presets = {{-8, -3}, {3, 8}, {10, 16}, {-16, -10}};
    const std::vector<std::pair<int, int>> wider = {{-21, -14}, {17, 23}, {-26, -22}, {24, 28}};
    std::vector<std::pair<int, int>> out(presets.begin(), presets.begin() + std::min<size_t>(presets.size(), n));
    for (size_t i = 0; out.size() < static_cast<size_t>(n) && i < wider.size(); ++i) out.push_back(wider[i]);
    while (out.size() < static_cast<size_t>(n)) out.push_back({-8, 8});
    return out;
}

std::vector<std::string> labels(const std::string& style, int n, bool sustained) {
    std::vector<std::string> base;
    if (sustained) base = {"Bass 2", "Bass", "Tenor", "Alto", "Mezzo", "Soprano", "High Soprano", "Air"};
    else if (style == "Cinematic") base = {"Low Oct", "High Fifth", "High Oct", "Low Oct 2"};
    else if (style == "Choir") base = {"Alto", "Tenor", "Soprano", "Bass"};
    else base = {"Harmony 1", "Harmony 2", "Harmony 3", "Harmony 4"};
    std::vector<std::string> out;
    for (int i = 0; i < n; ++i) {
        out.push_back(i < static_cast<int>(base.size())
                          ? base[static_cast<size_t>(i)]
                          : (sustained ? "Voice " : "Harmony ") + std::to_string(i + 1));
    }
    return out;
}

bool shouldSkip(const std::vector<Event>& notes, size_t index, const Options& o) {
    const Note& n = *notes[index].note;
    if (o.densityMinDuration > 0 && n.lengthTicks < o.densityMinDuration) return true;
    if (o.melismaNoteDuration <= 0 || o.melismaRunLen <= 1) return false;
    if (n.lengthTicks > o.melismaNoteDuration) return false;
    int run = 1;
    const Note* cur = &n;
    for (size_t i = index; i-- > 0;) {
        const Note& p = *notes[i].note;
        const int gap = cur->startTick - (p.startTick + p.lengthTicks);
        if (p.lengthTicks > o.melismaNoteDuration || gap > o.melismaNoteDuration) break;
        ++run;
        cur = &p;
    }
    cur = &n;
    for (size_t i = index + 1; i < notes.size(); ++i) {
        const Note& p = *notes[i].note;
        const int gap = p.startTick - (cur->startTick + cur->lengthTicks);
        if (p.lengthTicks > o.melismaNoteDuration || gap > o.melismaNoteDuration) break;
        ++run;
        cur = &p;
    }
    return run >= o.melismaRunLen;
}

std::vector<int> mergedPcs(const std::vector<int>& a, const std::vector<int>& b) {
    std::vector<int> out = a;
    for (int x : b) {
        if (!contains(out, x)) out.push_back(x);
    }
    return out;
}

} // namespace

std::vector<KeyEstimate> detectKeys(const std::vector<std::pair<int, int>>& toneDurations, int topN) {
    double hist[12] = {};
    double sum = 0.0;
    for (const auto& [tone, dur] : toneDurations) {
        hist[pmod(tone, 12)] += std::max(1, dur);
        sum += std::max(1, dur);
    }
    if (sum <= 0) return {};
    std::vector<KeyEstimate> scores;
    for (int k = 0; k < 12; ++k) {
        scores.push_back({k, false, correlation(hist, kMajorProfile, k), 0.0});
        scores.push_back({k, true, correlation(hist, kMinorProfile, k), 0.0});
    }
    std::stable_sort(scores.begin(), scores.end(), [](const auto& a, const auto& b) { return a.score > b.score; });
    // A softmax makes ambiguity visible instead of reporting the best key as 100% by definition.
    constexpr double kTemperature = 8.0;
    double total = 0.0;
    for (const auto& s : scores) total += std::exp((s.score - scores[0].score) * kTemperature);
    const int count = std::clamp(topN, 1, static_cast<int>(scores.size()));
    scores.resize(static_cast<size_t>(count));
    for (auto& s : scores) s.confidence = total > 0 ? std::exp((s.score - scores[0].score) * kTemperature) / total : 0.0;
    return scores;
}

std::vector<std::string> styleNames() {
    std::vector<std::string> out;
    for (const auto& s : styles()) out.push_back(s.name);
    return out;
}

Result generate(const std::vector<Note>& melody, const std::vector<int>& selectedIds, const Options& o) {
    Result result;
    const Style& style = styleByName(o.style);
    const int voices = std::clamp(o.numVoices, 1, 8);

    std::vector<Event> all;
    for (size_t i = 0; i < melody.size(); ++i) {
        if (!isRest(melody[i])) all.push_back({&melody[i], static_cast<int>(i)});
    }
    std::stable_sort(all.begin(), all.end(), [](const Event& a, const Event& b) {
        if (a.note->startTick != b.note->startTick) return a.note->startTick < b.note->startTick;
        if (a.note->lengthTicks != b.note->lengthTicks) return a.note->lengthTicks < b.note->lengthTicks;
        return a.index < b.index;
    });
    if (all.empty()) return result;

    std::vector<Event> targets = all;
    if (!selectedIds.empty()) {
        const std::unordered_set<int> sel(selectedIds.begin(), selectedIds.end());
        targets.clear();
        for (const auto& e : all) {
            if (sel.count(e.note->id)) targets.push_back(e);
        }
        if (targets.empty()) return result;
    }

    if (o.useManualKey) {
        result.keyIndex = std::clamp(o.manualKeyIndex, 0, 11);
        result.minor = o.manualMinor;
    } else {
        std::vector<std::pair<int, int>> td;
        for (const auto& e : all) td.push_back({e.note->noteNum, e.note->lengthTicks});
        const auto keys = detectKeys(td, 1);
        if (!keys.empty()) {
            result.keyIndex = keys[0].keyIndex;
            result.minor = keys[0].minor;
        }
    }
    const int key = result.keyIndex;
    const bool minor = result.minor;
    const auto scale = scalePcs(key, minor);

    const int beatTicks = static_cast<int>(kTicksPerBeat * (4.0 / std::max(1, o.beatUnit)));
    const int windowTicks = o.windowSizeIndex == 0 ? beatTicks * o.beatsPerBar
                          : o.windowSizeIndex == 1 ? beatTicks * 2 : beatTicks;
    const auto chords = estimateChords(all, key, minor, windowTicks, o, o.useManualKey);

    std::vector<std::pair<int, int>> ranges = o.useDefaultRanges ? defaultRanges(style.name, voices, o.sustainedChoir)
                                                                  : o.voiceRanges;
    if (!o.useDefaultRanges) {
        const auto fallback = defaultRanges("Choir", voices, o.sustainedChoir);
        ranges.resize(static_cast<size_t>(voices), std::pair<int, int>{-8, 8});
        for (size_t i = o.voiceRanges.size(); i < ranges.size() && i < fallback.size(); ++i) ranges[i] = fallback[i];
    }
    const auto order = voiceOrder(ranges);
    std::vector<int> orderOf(static_cast<size_t>(voices));
    for (size_t i = 0; i < order.size(); ++i) orderOf[static_cast<size_t>(order[i])] = static_cast<int>(i);

    const auto names = labels(style.name, voices, o.sustainedChoir);
    result.voices.resize(static_cast<size_t>(voices));
    for (int v = 0; v < voices; ++v) result.voices[static_cast<size_t>(v)].label = names[static_cast<size_t>(v)];

    std::mt19937 pitchRng(o.seed);
    std::mt19937 timingRng(o.seed ^ 0x4D3A2F11u);
    std::mt19937 velocityRng(o.seed ^ 0x17C9A5E3u);
    std::uniform_real_distribution<double> unit(0.0, 1.0);

    if (o.sustainedChoir) {
        int targetStart = std::numeric_limits<int>::max(), targetEnd = std::numeric_limits<int>::min();
        std::vector<int> tones;
        for (const auto& e : targets) {
            targetStart = std::min(targetStart, e.note->startTick);
            targetEnd = std::max(targetEnd, e.note->startTick + e.note->lengthTicks);
            tones.push_back(e.note->noteNum);
        }
        std::sort(tones.begin(), tones.end());
        const int anchor = tones[tones.size() / 2]; // a steady register even when the melody moves
        std::string padLyric = o.lyricReplacement;
        if (o.blankLyrics) padLyric.clear();
        else if (padLyric.find_first_not_of(" \t") == std::string::npos) padLyric = "a";
        std::vector<std::optional<int>> prev(static_cast<size_t>(voices));
        std::optional<std::vector<int>> stable;
        for (const auto& w : chords) {
            if (!(w.end > targetStart && w.start < targetEnd)) continue;
            const int start = std::max(targetStart, w.start), end = std::min(targetEnd, w.end);
            if (end - start < 10) continue;
            const std::vector<int> tonesPcs = w.lowConfidence ? stable.value_or(tonicChordPcs(key, minor)) : w.chord.tones;
            if (!w.lowConfidence) stable = w.chord.tones;
            std::map<int, int> chosen;
            for (int v : order) {
                const auto [lo, hi] = ranges[static_cast<size_t>(v)];
                const int minP = o.rangesRelative ? anchor + lo : lo, maxP = o.rangesRelative ? anchor + hi : hi;
                auto cands = buildCandidates(tonesPcs, minP, maxP);
                if (o.avoidCrossing && !chosen.empty()) {
                    int lower = std::numeric_limits<int>::min();
                    for (const auto& [_, p] : chosen) lower = std::max(lower, p);
                    std::vector<int> above;
                    for (int c : cands) if (c > lower) above.push_back(c);
                    if (!above.empty()) cands = above;
                }
                const double center = (minP + maxP) / 2.0;
                double bestCost = std::numeric_limits<double>::infinity();
                int best = cands.front();
                for (int c : cands) {
                    double cost = std::abs(c - center) * 0.08;
                    if (prev[static_cast<size_t>(v)]) cost += std::abs(c - *prev[static_cast<size_t>(v)]) * style.movementWeight;
                    cost += intervalCost(c - anchor, style) * 0.35;
                    int dupPc = 0;
                    bool same = false;
                    for (const auto& [_, p] : chosen) {
                        if (p == c) same = true;
                        if (pmod(p, 12) == pmod(c, 12)) ++dupPc;
                    }
                    if (same) cost += 8.0;
                    cost += dupPc * 0.30;
                    if (cost < bestCost) { bestCost = cost; best = c; }
                }
                chosen[v] = best;
            }
            for (const auto& [v, pitch] : chosen) {
                auto& notes = result.voices[static_cast<size_t>(v)].notes;
                if (!notes.empty() && notes.back().startTick + notes.back().lengthTicks == start &&
                    notes.back().noteNum == pitch) {
                    notes.back().lengthTicks += end - start;
                } else {
                    Note n;
                    n.startTick = start;
                    n.lengthTicks = end - start;
                    n.noteNum = pitch;
                    n.lyric = padLyric;
                    notes.push_back(n);
                }
                prev[static_cast<size_t>(v)] = pitch;
            }
        }
        return result;
    }

    std::vector<std::optional<int>> prev(static_cast<size_t>(voices));
    const Event* previous = nullptr;
    std::optional<std::vector<int>> stable;
    for (size_t idx = 0; idx < targets.size(); ++idx) {
        const Note& note = *targets[idx].note;
        if (shouldSkip(targets, idx, o)) continue;
        if (previous && note.startTick - (previous->note->startTick + previous->note->lengthTicks) > kTicksPerBeat * 2) {
            std::fill(prev.begin(), prev.end(), std::nullopt); // a new phrase starts fresh
        }
        const ChordWindow* w = chordAt(chords, note.startTick);
        const bool uncertain = w && w->lowConfidence;
        const std::vector<int> chordTones = !w ? scale : uncertain ? stable.value_or(tonicChordPcs(key, minor)) : w->chord.tones;
        if (w && !uncertain) stable = w->chord.tones;
        const auto candidatePcs = mergedPcs(chordTones, scale);
        const double chordStrength = uncertain ? 0.35 : 1.0;
        const double beat = strongBeatFactor(note.startTick, kTicksPerBeat, o.beatsPerBar, o.beatUnit);
        const double dissonance = style.dissonanceWeight * (beat >= 0.9 ? o.strongBeatWeight : o.weakBeatWeight);

        std::map<int, int> chosen;
        for (int v : order) {
            const auto [lo, hi] = ranges[static_cast<size_t>(v)];
            const int minP = o.rangesRelative ? note.noteNum + lo : lo, maxP = o.rangesRelative ? note.noteNum + hi : hi;
            auto cands = buildCandidates(candidatePcs, minP, maxP);
            bool crossingEnforced = false, sideEnforced = false;
            if (o.avoidCrossing && !chosen.empty()) {
                int lower = std::numeric_limits<int>::min();
                for (const auto& [_, p] : chosen) lower = std::max(lower, p);
                std::vector<int> above;
                for (int c : cands) if (c > lower) above.push_back(c);
                if (!above.empty()) { cands = above; crossingEnforced = true; }
            }
            const int side = expectedSide(lo, hi);
            if (o.avoidCrossing && o.rangesRelative && side != 0) {
                std::vector<int> sided;
                for (int c : cands) if ((side < 0 && c < note.noteNum) || (side > 0 && c > note.noteNum)) sided.push_back(c);
                if (!sided.empty()) { cands = sided; sideEnforced = true; }
            }
            double bestCost = std::numeric_limits<double>::infinity();
            int best = note.noteNum;
            for (int c : cands) {
                double cost = contains(chordTones, pmod(c, 12)) ? style.chordBonus * chordStrength : style.scalePenalty;
                const int interval = c - note.noteNum;
                cost += intervalCost(interval, style);
                if (prev[static_cast<size_t>(v)]) {
                    const int move = std::abs(c - *prev[static_cast<size_t>(v)]);
                    cost += move * style.movementWeight;
                    if (move > 12) cost += style.wideIntervalPenalty * (move - 12);
                }
                const int ic = std::abs(interval) % 12;
                if (ic == 1 || ic == 2 || ic == 6 || ic == 11) cost += dissonance;
                if (o.avoidCrossing) {
                    if (!crossingEnforced) {
                        for (const auto& [ov, op] : chosen) {
                            if (orderOf[static_cast<size_t>(v)] > orderOf[static_cast<size_t>(ov)] && c <= op) cost += 4.0;
                            if (orderOf[static_cast<size_t>(v)] < orderOf[static_cast<size_t>(ov)] && c >= op) cost += 4.0;
                        }
                    }
                    if (o.rangesRelative && !sideEnforced) {
                        if (side < 0 && c >= note.noteNum) cost += 4.5;
                        if (side > 0 && c <= note.noteNum) cost += 4.5;
                    }
                }
                bool same = false, samePc = false;
                for (const auto& [_, p] : chosen) {
                    if (p == c) same = true;
                    else if (pmod(p, 12) == pmod(c, 12)) samePc = true;
                }
                if (same) cost += 1.25;
                else if (samePc) cost += 0.18;
                if (style.jitter > 0.0) cost += (unit(pitchRng) * 2.0 - 1.0) * style.jitter;
                if (cost < bestCost) { bestCost = cost; best = c; }
            }
            chosen[v] = best;
        }

        for (const auto& [v, pitch] : chosen) {
            Note h = note;
            h.id = 0;
            h.noteNum = pitch;
            if (o.blankLyrics) h.lyric.clear();
            else if (o.lyricReplacement.find_first_not_of(" \t") != std::string::npos) h.lyric = o.lyricReplacement;
            if (o.humanizeTiming > 0) {
                std::uniform_int_distribution<int> d(-o.humanizeTiming, o.humanizeTiming);
                h.startTick = std::max(0, h.startTick + d(timingRng));
            }
            if (o.humanizeVelocity > 0) {
                std::uniform_int_distribution<int> d(-o.humanizeVelocity, o.humanizeVelocity);
                h.velocity = std::clamp(h.velocity + d(velocityRng), 0, 200);
            }
            result.voices[static_cast<size_t>(v)].notes.push_back(std::move(h));
            prev[static_cast<size_t>(v)] = pitch;
        }
        previous = &targets[idx];
    }
    return result;
}

} // namespace utau::core::harmony
