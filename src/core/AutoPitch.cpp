// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
// Port of AutoPitchEdit from UtauV (MIT License, Copyright (c) 2014 StAkira and the
// OpenUtau / UtauV contributors). See AutoPitch.hpp.

#include "core/AutoPitch.hpp"
#include "core/PitchCurve.hpp"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace utau::core::autopitch {
namespace {

// ---- UTF-8 helpers -----------------------------------------------------------------------

std::u32string decode(const std::string& s) {
    std::u32string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp = 0;
        int extra = 0;
        if (c < 0x80) { cp = c; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; extra = 1; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; extra = 2; }
        else if ((c >> 3) == 30) { cp = c & 0x07; extra = 3; }
        else { ++i; continue; }
        bool ok = true;
        for (int k = 1; k <= extra; ++k) {
            if (i + k >= s.size() || (static_cast<unsigned char>(s[i + k]) >> 6) != 2) { ok = false; break; }
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        }
        i += ok ? extra + 1 : 1;
        if (ok) out.push_back(cp);
    }
    return out;
}

std::string encode(const std::u32string& s) {
    std::string out;
    for (char32_t cp : s) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

std::string trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool startsWith(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }

std::string asciiLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

/// Removes every "open...close" span (non-greedy), like the C# regexes \[(.*?)\] and \(.*?\).
std::string removeSpans(const std::string& s, char open, char close) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == open) {
            const auto end = s.find(close, i + 1);
            if (end != std::string::npos) { i = end; continue; }
        }
        out += s[i];
    }
    return out;
}

// ---- Token tables (mirror the Python training code) -----------------------------------------

const std::unordered_set<std::string> kProtected = {"<pad>", "R", "br", "bre", "cl", "vf", "hh",
                                                    "iR", "ahh", "ihh", "uhh", "ohh", "ehh", "+"};
const std::unordered_set<std::string> kRest = {"", "R", "SP", "R2", "R吸", "R裏", "R・", ".hh", "hh", ".h", "・"};
const std::unordered_set<std::string> kNoise = {"br", "bre", "cl", "vf", "iR", "ahh", "ihh", "uhh", "ohh", "ehh",
                                                "AP", "吸", "R囁"};
const std::unordered_set<std::string> kVowels = {"あ", "い", "う", "え", "お", "ぁ", "ぃ", "ぅ", "ぇ", "ぉ",
                                                 "を", "うぉ", "うぃ", "うぇ", "いぇ", "+"};

const std::unordered_map<std::string, std::string>& romaji() {
    static const std::unordered_map<std::string, std::string> m = {
        {"a", "あ"}, {"i", "い"}, {"u", "う"}, {"e", "え"}, {"o", "お"},
        {"ka", "か"}, {"ki", "き"}, {"ku", "く"}, {"ke", "け"}, {"ko", "こ"},
        {"sa", "さ"}, {"shi", "し"}, {"su", "す"}, {"se", "せ"}, {"so", "そ"},
        {"ta", "た"}, {"chi", "ち"}, {"tsu", "つ"}, {"te", "て"}, {"to", "と"},
        {"na", "な"}, {"ni", "に"}, {"nu", "ぬ"}, {"ne", "ね"}, {"no", "の"},
        {"ha", "は"}, {"hi", "ひ"}, {"fu", "ふ"}, {"he", "へ"}, {"ho", "ほ"},
        {"ma", "ま"}, {"mi", "み"}, {"mu", "む"}, {"me", "め"}, {"mo", "も"},
        {"ya", "や"}, {"yu", "ゆ"}, {"yo", "よ"},
        {"ra", "ら"}, {"ri", "り"}, {"ru", "る"}, {"re", "れ"}, {"ro", "ろ"},
        {"wa", "わ"}, {"wo", "を"}, {"n", "ん"},
        {"ga", "が"}, {"gi", "ぎ"}, {"gu", "ぐ"}, {"ge", "げ"}, {"go", "ご"},
        {"za", "ざ"}, {"ji", "じ"}, {"zu", "ず"}, {"ze", "ぜ"}, {"zo", "ぞ"},
        {"da", "だ"}, {"de", "で"}, {"do", "ど"},
        {"ba", "ば"}, {"bi", "び"}, {"bu", "ぶ"}, {"be", "べ"}, {"bo", "ぼ"},
        {"pa", "ぱ"}, {"pi", "ぴ"}, {"pu", "ぷ"}, {"pe", "ぺ"}, {"po", "ぽ"},
        {"kya", "きゃ"}, {"kyu", "きゅ"}, {"kyo", "きょ"},
        {"gya", "ぎゃ"}, {"gyu", "ぎゅ"}, {"gyo", "ぎょ"},
        {"sha", "しゃ"}, {"shu", "しゅ"}, {"sho", "しょ"},
        {"cha", "ちゃ"}, {"chu", "ちゅ"}, {"cho", "ちょ"},
        {"ja", "じゃ"}, {"ju", "じゅ"}, {"jo", "じょ"},
        {"nya", "にゃ"}, {"nyu", "にゅ"}, {"nyo", "にょ"},
        {"rya", "りゃ"}, {"ryu", "りゅ"}, {"ryo", "りょ"},
        {"ye", "いぇ"}, {"tei", "てい"}, {"ti", "てぃ"}, {"tu", "とぅ"},
        {"fa", "ふぁ"}, {"fi", "ふぃ"}, {"fe", "ふぇ"}, {"fo", "ふぉ"},
        {"+", "+"},
    };
    return m;
}

/// Prefix -> class, longest prefix first; the group order breaks ties (first group wins).
const std::vector<std::pair<std::string, int>>& prefixLookup() {
    static const std::vector<std::pair<std::string, int>> table = [] {
        const std::vector<std::pair<int, std::vector<std::string>>> groups = {
            {1, {"ん", "な", "に", "ぬ", "ね", "の", "ま", "み", "む", "め", "も", "n", "m"}},
            {2, {"ら", "り", "る", "れ", "ろ", "l", "r"}},
            {3, {"さ", "し", "す", "せ", "そ", "ざ", "じ", "ず", "ぜ", "ぞ", "しゃ", "しゅ", "しょ", "じゃ", "じゅ",
                 "じょ", "すぃ", "ずぃ", "s", "S", "sh", "SH"}},
            {6, {"ち", "つ", "ちゃ", "ちゅ", "ちょ", "ちぇ", "てぃ", "とぅ", "てゅ", "つぁ", "つぃ", "つぇ", "つぉ", "ぢ",
                 "づ", "ぢゃ", "ぢゅ", "ぢょ", "っ", "ts", "CH"}},
            {4, {"か", "き", "く", "け", "こ", "が", "ぎ", "ぐ", "げ", "ご", "た", "て", "と", "だ", "で", "ど", "てぃ",
                 "とぅ", "でぃ", "どぅ", "ぱ", "ぴ", "ぷ", "ぺ", "ぽ", "ば", "び", "ぶ", "べ", "ぼ", "t", "k", "p", "b",
                 "d", "g", "T", "K", "P", "B", "D", "G"}},
            {5, {"は", "ひ", "ふ", "へ", "ほ", "ふぁ", "ふぃ", "ふぇ", "ふぉ", "f", "h", "F", "H", "ゔ", "ゔぃ"}},
            {7, {"や", "ゆ", "よ", "わ", "ゐ", "ゑ", "ゃ", "ゅ", "ょ", "ゎ", "ky", "KY"}},
        };
        struct E { std::string p; int cls; int order; size_t len; };
        std::vector<E> entries;
        std::set<std::string> seen;
        int order = 0;
        for (const auto& [cls, prefixes] : groups) {
            for (const auto& p : prefixes) {
                if (p.empty() || !seen.insert(p).second) continue;
                entries.push_back({p, cls, order++, decode(p).size()});
            }
        }
        std::stable_sort(entries.begin(), entries.end(), [](const E& a, const E& b) {
            if (a.len != b.len) return a.len > b.len;
            return a.order < b.order;
        });
        std::vector<std::pair<std::string, int>> out;
        for (const auto& e : entries) out.push_back({e.p, e.cls});
        return out;
    }();
    return table;
}

bool isRestToken(const std::string& token) {
    const std::string t = trim(token);
    if (t.empty() || kRest.count(t)) return true;
    const std::string lower = asciiLower(t);
    for (const auto& r : kRest) {
        if (asciiLower(r) == lower) return true;
    }
    return false;
}

bool isNoiseToken(const std::string& token) {
    const std::string t = trim(token);
    if (t.empty()) return false;
    if (kNoise.count(t)) return true;
    const std::string lower = asciiLower(t);
    for (const auto& r : kNoise) {
        if (asciiLower(r) == lower) return true;
    }
    return false;
}

std::string extractPrimaryToken(const std::string& lyric) {
    std::string token = trim(lyric);
    if (token.empty()) return {};
    if (token.find(' ') != std::string::npos) {
        std::vector<std::string> parts;
        std::string cur;
        for (char c : token) {
            if (c == ' ') {
                if (!cur.empty()) parts.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) parts.push_back(cur);
        if (parts.size() > 1) token = parts[1]; // "a か" (VCV) -> "か"
    }
    return trim(token);
}

bool tryRomaji(const std::string& token, std::string& kana) {
    if (trim(token).empty()) return false;
    for (char32_t cp : decode(token)) {
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 0x0400 && cp <= 0x042F)) return false;
    }
    const auto it = romaji().find(asciiLower(token));
    if (it == romaji().end()) return false;
    kana = it->second;
    return true;
}

long long restId(const std::string& mode) { return mode == "class" ? 9 : 0; }

std::vector<float> movingAverage(const std::vector<float>& data, int window) {
    if (window <= 1 || data.empty()) return data;
    std::vector<float> out(data.size());
    const int n = static_cast<int>(data.size());
    const int radius = window / 2;
    for (int i = 0; i < n; ++i) {
        const int s = std::max(0, i - radius);
        const int e = std::min(n, i - radius + window);
        float sum = 0.f;
        for (int j = s; j < e; ++j) sum += data[static_cast<size_t>(j)];
        out[static_cast<size_t>(i)] = sum / static_cast<float>(std::max(1, e - s));
    }
    return out;
}

void rdp(const std::vector<int>& xs, const std::vector<float>& ys, float eps, std::vector<int>& ox, std::vector<float>& oy) {
    const size_t n = xs.size();
    if (n <= 2) {
        ox.insert(ox.end(), xs.begin(), xs.end());
        oy.insert(oy.end(), ys.begin(), ys.end());
        return;
    }
    std::vector<bool> keep(n, false);
    keep[0] = keep[n - 1] = true;
    std::vector<std::pair<size_t, size_t>> stack{{0, n - 1}};
    while (!stack.empty()) {
        const auto [s, e] = stack.back();
        stack.pop_back();
        if (e - s <= 1) continue;
        const double x1 = xs[s], y1 = ys[s], x2 = xs[e], y2 = ys[e];
        const double dx = x2 - x1, dy = y2 - y1;
        double maxD = -1.0;
        size_t maxI = 0;
        for (size_t i = s + 1; i < e; ++i) {
            double d;
            if (dx == 0 && dy == 0) d = std::abs(ys[i] - y1);
            else d = std::abs(dy * xs[i] - dx * ys[i] + x2 * y1 - y2 * x1) / (std::sqrt(dx * dx + dy * dy) + 1e-8);
            if (d > maxD) { maxD = d; maxI = i; }
        }
        if (maxD > eps) {
            keep[maxI] = true;
            stack.push_back({s, maxI});
            stack.push_back({maxI, e});
        }
    }
    for (size_t i = 0; i < n; ++i) {
        if (keep[i]) { ox.push_back(xs[i]); oy.push_back(ys[i]); }
    }
}

float interp(const std::vector<int>& xs, const std::vector<float>& ys, int x) {
    const auto it = std::lower_bound(xs.begin(), xs.end(), x);
    if (it != xs.end() && *it == x) return ys[static_cast<size_t>(it - xs.begin())];
    const size_t idx = static_cast<size_t>(it - xs.begin());
    if (idx == 0) return ys.front();
    if (idx >= xs.size()) return ys.back();
    const int x0 = xs[idx - 1], x1 = xs[idx];
    if (x1 == x0) return ys[idx - 1];
    return ys[idx - 1] + static_cast<float>(x - x0) * (ys[idx] - ys[idx - 1]) / static_cast<float>(x1 - x0);
}

double interpCurve(const Curve& c, double tick) {
    if (c.ticks.empty()) return 0.0;
    const auto it = std::lower_bound(c.ticks.begin(), c.ticks.end(), tick, [](int a, double b) { return a < b; });
    const size_t i = static_cast<size_t>(it - c.ticks.begin());
    if (i == 0) return c.cents.front();
    if (i >= c.ticks.size()) return c.cents.back();
    const double x0 = c.ticks[i - 1], x1 = c.ticks[i];
    if (x1 == x0) return c.cents[i];
    return c.cents[i - 1] + (tick - x0) * (c.cents[i] - c.cents[i - 1]) / (x1 - x0);
}

template <typename T>
T get(const YAML::Node& n, const char* key, T fallback) {
    if (!n || !n.IsMap()) return fallback;
    const YAML::Node v = n[key];
    if (!v || v.IsNull()) return fallback;
    try { return v.as<T>(); } catch (...) { return fallback; }
}

} // namespace

std::string normalizePhoneme(const std::string& lyric) {
    if (trim(lyric).empty()) return "R";
    if (isContinuationLyric(trim(lyric))) return "+"; // "-" extends a note too, it is not a rest
    std::string token = extractPrimaryToken(lyric);
    if (startsWith(token, "+~")) token = trim(token.substr(2));
    else if (startsWith(token, "-")) token = trim(token.substr(1));
    else if (startsWith(token, "+") && token.size() > 1) token = trim(token.substr(1));
    if (trim(token).empty()) return "R";
    token = trim(removeSpans(removeSpans(token, '[', ']'), '(', ')'));
    if (kProtected.count(token)) return token;
    if (token == ".hh" || token == "hh") return "hh";
    std::u32string u = decode(token);
    for (char32_t& cp : u) {
        if (cp >= 0x30A1 && cp <= 0x30F6) cp -= 0x60; // katakana -> hiragana
    }
    token = encode(u);
    std::string kana;
    if (tryRomaji(token, kana)) return kana;
    std::u32string kept;
    for (char32_t cp : decode(token)) {
        if (cp == '[' || cp == ']' || cp == '"' || cp == '\'' || cp == '`') continue;
        const bool allowed = (cp >= 0x0400 && cp <= 0x04FF) || (cp >= 0x3040 && cp <= 0x309F) ||
                             (cp >= 0x30A0 && cp <= 0x30FF) || (cp >= 0x4E00 && cp <= 0x9FFF) ||
                             (cp >= 0x3000 && cp <= 0x303F) || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
        if (allowed) kept.push_back(cp);
    }
    token = trim(encode(kept));
    if (tryRomaji(token, kana)) return kana;
    return token;
}

int classifyPhoneme(const std::string& token) {
    if (isRestToken(token)) return 9;
    if (isNoiseToken(token)) return 8;
    if (kVowels.count(token)) return 0;
    if (token == "ん") return 1;
    if (!token.empty()) {
        for (const auto& [prefix, cls] : prefixLookup()) {
            if (startsWith(token, prefix)) return cls;
        }
    }
    return 10;
}

bool parseConfig(const std::string& configJson, const std::string& vocabJson, Config& c, std::string& error) {
    YAML::Node root;
    try {
        root = YAML::Load(configJson);
    } catch (const std::exception& e) {
        error = std::string("invalid AutoPitch config: ") + e.what();
        return false;
    }
    const YAML::Node d = root["data"], m = root["model"], i = root["infer"];
    c.dt = std::max(1, get(d, "dt", c.dt));
    c.noteLenNorm = get(d, "note_len_norm", c.noteLenNorm);
    c.noteLenClip = get(d, "note_len_clip", c.noteLenClip);
    c.noteLenScale = get(d, "note_len_scale", c.noteLenScale);
    c.pitchCenter = get(d, "pitch_center", c.pitchCenter);
    c.pitchScale = get(d, "pitch_scale", c.pitchScale);
    c.intervalClip = get(d, "interval_clip", c.intervalClip);
    c.intervalScale = get(d, "interval_scale", c.intervalScale);
    c.pitdClamp = get(d, "pitd_clamp", c.pitdClamp);
    c.postNoteTailTicks = get(d, "post_note_tail_ticks", c.postNoteTailTicks);
    c.postNoteTailMaxGapTicks = get(d, "post_note_tail_max_gap_ticks", c.postNoteTailMaxGapTicks);
    c.bpmScale = get(d, "bpm_scale", c.bpmScale);
    c.ticksPerBeat = get(d, "ticks_per_beat", c.ticksPerBeat);
    c.noteDurSecClip = get(d, "note_dur_sec_clip", c.noteDurSecClip);
    c.noteDurSecScale = get(d, "note_dur_sec_scale", c.noteDurSecScale);
    c.inChannels = get(m, "in_channels", c.inChannels);
    c.modelDropout = get(m, "dropout", c.modelDropout);
    c.styleConditioning = get(m, "style_conditioning", c.styleConditioning);
    c.smoothWindow = get(i, "smooth_window", c.smoothWindow);
    c.rdpEpsilon = get(i, "rdp_epsilon", c.rdpEpsilon);
    c.chunkSize = std::max(16, get(i, "chunk_size", c.chunkSize));
    c.chunkOverlap = std::clamp(get(i, "chunk_overlap", c.chunkOverlap), 0, c.chunkSize - 1);
    c.padTicks = get(i, "pad_ticks", c.padTicks);
    c.clampOutput = get(i, "clamp_output", c.clampOutput);
    c.alwaysRandomSeed = get(root, "always_random_seed", c.alwaysRandomSeed);
    c.stochasticDropout = get(root, "stochastic_dropout", c.stochasticDropout);
    c.dropoutP = get(root, "dropout_p", -1.f);
    c.featNoiseStd = get(root, "feat_noise_std", 0.f);
    c.featNoiseStdTiny = get(root, "feat_noise_std_tiny", 0.f);
    c.selectionPadLeft = get(root, "selection_pad_left", c.selectionPadLeft);
    c.selectionPadRight = get(root, "selection_pad_right", c.selectionPadRight);
    c.style = get<std::string>(root, "style", c.style);
    c.styleStrength = get(root, "style_strength", c.styleStrength);

    std::string mode = get<std::string>(root, "lyric_conditioning", "");
    if (mode.empty()) mode = get<std::string>(m, "lyric_conditioning", "");
    if (mode.empty()) mode = (get(root, "use_lyric", false) || get(m, "use_lyric", false)) ? "vocab" : "none";
    if (mode != "vocab" && mode != "class" && mode != "none") {
        error = "this AutoPitch model uses \"" + mode + "\" conditioning, which UTAU-RT does not support yet";
        return false;
    }
    c.lyricConditioning = mode;
    const YAML::Node names = root["phoneme_class_names"];
    c.classCount = names && names.IsSequence() && names.size() > 0 ? static_cast<int>(names.size()) : 11;

    if (!vocabJson.empty()) {
        try {
            const YAML::Node v = YAML::Load(vocabJson);
            if (v.IsMap()) {
                for (const auto& kv : v) c.vocab[kv.first.as<std::string>()] = kv.second.as<int>();
            }
        } catch (...) {
            // A broken vocab only matters in "vocab" mode, handled below.
        }
    }
    if (c.lyricConditioning == "vocab" && c.vocab.empty()) c.lyricConditioning = "none";
    if (c.inChannels < 10) {
        error = "unexpected AutoPitch model input size";
        return false;
    }
    return true;
}

bool predict(const std::vector<Note>& input, const std::vector<int>& selectedIds, double bpm, const Config& cfg,
             const ChunkRunner& run, Curve& out, std::string& error) {
    out = {};
    std::vector<Note> notes;
    for (const auto& n : input) {
        if (n.lyric != "R" && n.lyric != "r" && n.lengthTicks > 0) notes.push_back(n);
    }
    std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.startTick < b.startTick; });
    if (notes.empty()) {
        error = "no notes to process";
        return false;
    }

    bool hasRange = false;
    int rangeStart = 0, rangeEnd = 0;
    if (!selectedIds.empty()) {
        const std::unordered_set<int> sel(selectedIds.begin(), selectedIds.end());
        for (const auto& n : notes) {
            if (!sel.count(n.id)) continue;
            if (!hasRange) { rangeStart = n.startTick; rangeEnd = n.startTick + n.lengthTicks; hasRange = true; }
            rangeStart = std::min(rangeStart, n.startTick);
            rangeEnd = std::max(rangeEnd, n.startTick + n.lengthTicks);
        }
    }
    const int channels = cfg.inChannels;
    int padLeft = cfg.padTicks, padRight = cfg.padTicks;
    if (hasRange) {
        padLeft = std::max(padLeft, cfg.selectionPadLeft);
        padRight = std::max(padRight, cfg.selectionPadRight);
    }

    // Tick grid
    const int dt = cfg.dt;
    int minPos = hasRange ? rangeStart : notes.front().startTick;
    int maxEnd = 0;
    if (hasRange) maxEnd = rangeEnd;
    else for (const auto& n : notes) maxEnd = std::max(maxEnd, n.startTick + n.lengthTicks);
    minPos = std::max(0, minPos - padLeft);
    maxEnd = std::max(minPos + dt, maxEnd + padRight);
    const int gridStart = (minPos / dt) * dt;
    const int gridEnd = static_cast<int>(std::ceil(maxEnd / static_cast<double>(dt))) * dt;
    const int T = std::max(0, (gridEnd - gridStart) / dt);
    if (T == 0) { error = "nothing to process"; return false; }
    std::vector<int> ticks(static_cast<size_t>(T));
    for (int t = 0; t < T; ++t) ticks[static_cast<size_t>(t)] = gridStart + t * dt;

    // Features [channels, T]
    std::vector<float> feat(static_cast<size_t>(channels) * T, 0.f);
    std::vector<float> mask(static_cast<size_t>(T), 0.f);
    auto F = [&](int ch, int t) -> float& { return feat[static_cast<size_t>(ch) * T + static_cast<size_t>(t)]; };
    const bool useLyric = cfg.lyricConditioning != "none";
    const bool useClass = cfg.lyricConditioning == "class";
    std::vector<std::int64_t> lyricIds;
    if (useLyric) lyricIds.assign(static_cast<size_t>(T), restId(cfg.lyricConditioning));
    const float pitchScale = cfg.pitchScale != 0.f ? cfg.pitchScale : 1.f;
    const float intervalScale = cfg.intervalScale != 0.f ? cfg.intervalScale : 1.f;
    const float noteLenScale = cfg.noteLenScale != 0.f ? cfg.noteLenScale : 1.f;
    const float noteLenNorm = cfg.noteLenNorm != 0.f ? cfg.noteLenNorm : 1.f;
    const float bpmC = std::max(1.f, static_cast<float>(bpm));
    const float secPerTick = 60.f / (bpmC * static_cast<float>(cfg.ticksPerBeat));
    const float timeScale = std::clamp(bpmC / (cfg.bpmScale > 0 ? cfg.bpmScale : 120.f), 0.f, 4.f);
    const float durSecScale = cfg.noteDurSecScale > 0 ? cfg.noteDurSecScale : 1.f;

    for (size_t i = 0; i < notes.size(); ++i) {
        const Note& n = notes[i];
        const int pos = n.startTick, dur = n.lengthTicks;
        int s = static_cast<int>(std::ceil((pos - gridStart) / static_cast<double>(dt)));
        int e = static_cast<int>(std::ceil((pos + dur - gridStart) / static_cast<double>(dt)));
        s = std::clamp(s, 0, T);
        e = std::clamp(e, 0, T);
        if (e <= s) continue;
        const Note* prev = i > 0 ? &notes[i - 1] : nullptr;
        const Note* next = i + 1 < notes.size() ? &notes[i + 1] : nullptr;
        const int ivPrev = std::clamp(prev ? n.noteNum - prev->noteNum : 0, -cfg.intervalClip, cfg.intervalClip);
        const int ivNext = std::clamp(next ? next->noteNum - n.noteNum : 0, -cfg.intervalClip, cfg.intervalClip);
        const float legPrev = prev && prev->startTick + prev->lengthTicks == pos ? 1.f : 0.f;
        const float legNext = next && pos + dur == next->startTick ? 1.f : 0.f;
        if (pos >= ticks.front()) F(2, s) = 1.f;
        const int noteEnd = pos + dur;
        if (noteEnd <= ticks.back() + dt) F(3, std::max(s, e - 1)) = 1.f;
        const float noteLen = std::clamp(dur / noteLenNorm, 0.f, cfg.noteLenClip) / noteLenScale;
        const float basePitch = (static_cast<float>(n.noteNum) - cfg.pitchCenter) / pitchScale;
        const float ivPrevS = static_cast<float>(ivPrev) / intervalScale;
        const float ivNextS = static_cast<float>(ivNext) / intervalScale;
        std::int64_t tokenId = 0;
        if (useLyric) {
            const std::string token = normalizePhoneme(n.lyric);
            if (useClass) tokenId = classifyPhoneme(token);
            else if (const auto it = cfg.vocab.find(token); it != cfg.vocab.end()) tokenId = it->second;
            if (useClass && cfg.classCount > 0) tokenId = std::clamp<std::int64_t>(tokenId, 0, cfg.classCount - 1);
        }
        float durSecFeat = 0.f;
        if (channels >= 12) durSecFeat = std::min(dur * secPerTick, cfg.noteDurSecClip) / durSecScale;

        auto fill = [&](int t, float posFeature) {
            mask[static_cast<size_t>(t)] = 1.f;
            F(0, t) = basePitch;
            F(4, t) = posFeature;
            F(5, t) = noteLen;
            F(6, t) = ivPrevS;
            F(7, t) = ivNextS;
            F(8, t) = legPrev;
            F(9, t) = legNext;
            if (channels >= 12) { F(10, t) = durSecFeat; F(11, t) = timeScale; }
            if (useLyric) lyricIds[static_cast<size_t>(t)] = tokenId;
        };
        for (int t = s; t < e; ++t) {
            fill(t, std::clamp((ticks[static_cast<size_t>(t)] - pos) / static_cast<float>(dur), 0.f, 1.f));
        }
        // The release after the note: phrase endings droop, and the model was trained on it.
        int maxTail = std::max(0, cfg.postNoteTailTicks);
        if (maxTail > 0) {
            if (next) maxTail = std::min(maxTail, std::max(0, next->startTick - noteEnd));
            if (cfg.postNoteTailMaxGapTicks > 0) maxTail = std::min(maxTail, cfg.postNoteTailMaxGapTicks);
            if (maxTail > 0) {
                const int ts = std::clamp(e, 0, T);
                const int te = std::clamp(static_cast<int>(std::ceil((noteEnd + maxTail - gridStart) / static_cast<double>(dt))), 0, T);
                for (int t = ts; t < te; ++t) {
                    const float inTail = (ticks[static_cast<size_t>(t)] - noteEnd) / static_cast<float>(std::max(1, maxTail));
                    fill(t, 1.f + std::clamp(inTail, 0.f, 1.f));
                }
            }
        }
    }
    for (int t = 0; t < T; ++t) F(1, t) = 1.f - mask[static_cast<size_t>(t)];
    if (std::none_of(mask.begin(), mask.end(), [](float m) { return m > 0.5f; })) {
        error = "nothing to process";
        return false;
    }

    // Optional inference noise (off for the shipped models, kept for configs that ask for it).
    const float dropP = cfg.dropoutP >= 0 ? cfg.dropoutP : cfg.modelDropout;
    const bool useDrop = cfg.stochasticDropout && dropP > 0.f;
    if (useDrop || cfg.featNoiseStd > 0.f || cfg.featNoiseStdTiny > 0.f) {
        std::mt19937 rng(cfg.alwaysRandomSeed ? std::random_device{}() : 1337u);
        std::uniform_real_distribution<float> u(0.f, 1.f);
        if (useDrop) {
            for (auto& v : feat) {
                if (u(rng) < dropP) v = 0.f;
            }
        }
        if (cfg.featNoiseStd > 0.f || cfg.featNoiseStdTiny > 0.f) {
            const int window = 50;
            const float scale = std::sqrt(static_cast<float>(window));
            for (int ch = 0; ch < channels; ++ch) {
                float sd = cfg.featNoiseStd;
                if (cfg.featNoiseStdTiny > 0.f && (ch == 0 || ch == 6 || ch == 7)) sd = cfg.featNoiseStdTiny;
                std::vector<float> noise(static_cast<size_t>(T), 0.f);
                if (sd > 0.f) {
                    std::normal_distribution<float> g(0.f, sd);
                    for (auto& v : noise) v = g(rng);
                }
                noise = movingAverage(noise, window);
                for (int t = 0; t < T; ++t) F(ch, t) += noise[static_cast<size_t>(t)] * scale;
            }
            if (cfg.featNoiseStdTiny > 0.f) {
                std::normal_distribution<float> g(0.f, cfg.featNoiseStdTiny);
                for (int ch : {0, 6, 7}) {
                    if (ch < channels) for (int t = 0; t < T; ++t) F(ch, t) += g(rng);
                }
            }
        }
    }

    // Model, in overlapping windows of a fixed length.
    const int step = std::max(1, cfg.chunkSize - cfg.chunkOverlap);
    std::vector<float> pred(static_cast<size_t>(2) * T, 0.f), weight(static_cast<size_t>(T), 0.f);
    for (int start = 0; start < T; start += step) {
        const int end = std::min(T, start + cfg.chunkSize);
        const int win = end - start;
        const int len = std::max(win, 2048);
        std::vector<float> chunk(static_cast<size_t>(channels) * len, 0.f);
        for (int ch = 0; ch < channels; ++ch) {
            std::copy_n(feat.begin() + static_cast<long>(ch) * T + start, win, chunk.begin() + static_cast<long>(ch) * len);
        }
        for (int t = win; t < len; ++t) chunk[static_cast<size_t>(len) + static_cast<size_t>(t)] = 1.f; // padding is rest
        std::vector<std::int64_t> ids;
        if (useLyric) {
            ids.assign(static_cast<size_t>(len), 0);
            std::copy_n(lyricIds.begin() + start, win, ids.begin());
        }
        std::vector<float> o;
        if (!run(chunk, ids, channels, len, o, error)) return false;
        if (o.size() < static_cast<size_t>(len)) {
            error = "unexpected AutoPitch model output";
            return false;
        }
        const bool hasResidual = o.size() >= static_cast<size_t>(2) * len;
        for (auto& v : o) {
            if (!std::isfinite(v)) v = 0.f;
        }
        for (int t = 0; t < win; ++t) {
            pred[static_cast<size_t>(start + t)] += o[static_cast<size_t>(t)];
            if (hasResidual) pred[static_cast<size_t>(T + start + t)] += o[static_cast<size_t>(len + t)];
            weight[static_cast<size_t>(start + t)] += 1.f;
        }
    }
    float residualStrength = 0.f;
    if (cfg.styleConditioning && cfg.style == "manual") residualStrength = cfg.styleStrength;
    std::vector<float> total(static_cast<size_t>(T));
    for (int t = 0; t < T; ++t) {
        const float w = std::max(weight[static_cast<size_t>(t)], 1.f);
        total[static_cast<size_t>(t)] = pred[static_cast<size_t>(t)] / w + pred[static_cast<size_t>(T + t)] / w * residualStrength;
    }
    total = movingAverage(total, cfg.smoothWindow);
    std::vector<float> cents(static_cast<size_t>(T));
    for (int t = 0; t < T; ++t) {
        cents[static_cast<size_t>(t)] =
            std::clamp(std::clamp(total[static_cast<size_t>(t)], -1.f, 1.f) * cfg.pitdClamp, -cfg.clampOutput, cfg.clampOutput);
    }

    // Simplify each voiced stretch, then pin note boundaries so transitions stay sharp.
    std::vector<int> xs;
    std::vector<float> ys;
    for (int t = 0; t < T;) {
        if (mask[static_cast<size_t>(t)] <= 0.5f) { ++t; continue; }
        int e = t;
        while (e < T && mask[static_cast<size_t>(e)] > 0.5f) ++e;
        std::vector<int> sx(ticks.begin() + t, ticks.begin() + e);
        std::vector<float> sy(cents.begin() + t, cents.begin() + e);
        rdp(sx, sy, cfg.rdpEpsilon, xs, ys);
        t = e;
    }
    std::set<int> forced;
    for (const auto& n : notes) { forced.insert(n.startTick); forced.insert(n.startTick + n.lengthTicks); }
    for (int tick : forced) {
        if (hasRange && (tick < rangeStart - padLeft || tick > rangeEnd + padRight)) continue;
        if (tick < ticks.front() || tick > ticks.back()) continue;
        xs.push_back(tick);
        ys.push_back(interp(ticks, cents, tick));
    }
    if (hasRange) {
        const int a = std::clamp(rangeStart - padLeft, ticks.front(), ticks.back());
        const int b = std::clamp(rangeEnd + padRight, ticks.front(), ticks.back());
        for (size_t k = xs.size(); k-- > 0;) {
            if (xs[k] == a || xs[k] == b) { xs.erase(xs.begin() + static_cast<long>(k)); ys.erase(ys.begin() + static_cast<long>(k)); }
        }
        xs.push_back(a);
        ys.push_back(0.f);
        if (b != a) { xs.push_back(b); ys.push_back(0.f); }
    }
    std::vector<size_t> order(xs.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return xs[a] < xs[b]; });
    int last = std::numeric_limits<int>::min();
    for (size_t k : order) {
        if (xs[k] <= last) continue;
        out.ticks.push_back(xs[k]);
        out.cents.push_back(static_cast<int>(std::lround(std::clamp(ys[k], -cfg.clampOutput, cfg.clampOutput))));
        last = xs[k];
    }
    if (out.ticks.empty()) {
        error = "the model returned no curve";
        return false;
    }
    return true;
}

Curve shapeCurve(const Curve& curve, const std::vector<Note>& notes, double tempo, const Shape& shape) {
    constexpr int kGridTicks = 5;
    constexpr double kPhraseGapMs = 120.0; // the same gap that still counts as one sung line
    if (curve.ticks.empty()) return curve;
    const double msPerTick = 60000.0 / (std::max(20.0, tempo) * kTicksPerBeat);
    const int first = curve.ticks.front(), last = curve.ticks.back();
    const size_t count = static_cast<size_t>((last - first + kGridTicks - 1) / kGridTicks) + 1;
    const auto tickAt = [&](size_t i) { return std::min(last, first + static_cast<int>(i) * kGridTicks); };

    std::vector<std::pair<int, int>> spans;
    for (const auto& n : notes) {
        if (n.lyric != "R" && n.lyric != "r" && n.lengthTicks > 0) spans.push_back({n.startTick, n.startTick + n.lengthTicks});
    }
    std::sort(spans.begin(), spans.end());

    // Weight of each zone on the grid: full up to `fullMs` from its anchor, gone at `endMs`.
    struct Weights { float start = 0.f, change = 0.f, end = 0.f; };
    std::vector<Weights> w(count);
    const auto mark = [&](double anchor, double before, double after, double fullMs, double endMs, float Weights::*zone) {
        const double lo = anchor - before / msPerTick, hi = anchor + after / msPerTick;
        const double firstI = std::max(0.0, std::floor((lo - first) / kGridTicks));
        for (size_t i = static_cast<size_t>(firstI); i < count && tickAt(i) <= hi; ++i) {
            const double ms = std::abs(tickAt(i) - anchor) * msPerTick;
            const double u = std::clamp((ms - fullMs) / (endMs - fullMs), 0.0, 1.0);
            float& v = w[i].*zone;
            v = std::max(v, static_cast<float>(0.5 + 0.5 * std::cos(3.14159265358979323846 * u)));
        }
    };
    for (size_t k = 0; k < spans.size(); ++k) {
        const bool opens = k == 0 || (spans[k].first - spans[k - 1].second) * msPerTick > kPhraseGapMs;
        const bool closes = k + 1 == spans.size() || (spans[k + 1].first - spans[k].second) * msPerTick > kPhraseGapMs;
        if (opens) mark(spans[k].first, 100.0, 260.0, 150.0, 260.0, &Weights::start);
        else mark(spans[k].first, 170.0, 170.0, 100.0, 170.0, &Weights::change);
        if (closes) mark(spans[k].second, 220.0, 200.0, 220.0 * 0.5, 220.0, &Weights::end);
    }

    std::vector<double> v(count);
    for (size_t i = 0; i < count; ++i) {
        // On short notes the zones overlap: share the instant between them.
        const double sum = w[i].start + w[i].change + w[i].end;
        const double zones = w[i].start * shape.phraseStart + w[i].change * shape.transitions + w[i].end * shape.phraseEnd;
        const double gain = sum > 1.0 ? zones / sum : zones + (1.0 - sum) * shape.sustain;
        v[i] = interpCurve(curve, tickAt(i)) * gain * shape.amount;
    }

    const double sigma = shape.smoothMs / (msPerTick * kGridTicks);
    if (sigma > 0.05) {
        const int radius = static_cast<int>(std::ceil(sigma * 3.0));
        std::vector<double> kernel(static_cast<size_t>(radius) + 1);
        for (int r = 0; r <= radius; ++r) kernel[static_cast<size_t>(r)] = std::exp(-0.5 * r * r / (sigma * sigma));
        std::vector<double> smooth(count);
        for (size_t i = 0; i < count; ++i) {
            double acc = 0.0, norm = 0.0;
            for (int r = -radius; r <= radius; ++r) {
                const long j = static_cast<long>(i) + r;
                if (j < 0 || j >= static_cast<long>(count)) continue;
                const double g = kernel[static_cast<size_t>(std::abs(r))];
                acc += g * v[static_cast<size_t>(j)];
                norm += g;
            }
            smooth[i] = acc / norm;
        }
        v = std::move(smooth);
    }

    Curve out;
    out.ticks.reserve(count);
    out.cents.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        // tanh leaves small movements alone and only squeezes the large ones.
        if (shape.limitCents > 0.0) v[i] = shape.limitCents * std::tanh(v[i] / shape.limitCents);
        out.ticks.push_back(tickAt(i));
        out.cents.push_back(static_cast<int>(std::lround(v[i])));
    }
    return out;
}

int applyToNotes(std::vector<Note>& notes, const Curve& curve, double tempo, const std::vector<int>& selectedIds) {
    if (curve.ticks.empty()) return 0;
    const std::unordered_set<int> sel(selectedIds.begin(), selectedIds.end());
    std::vector<size_t> order;
    for (size_t i = 0; i < notes.size(); ++i) {
        if (notes[i].lyric != "R" && notes[i].lyric != "r" && notes[i].lengthTicks > 0) order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return notes[a].startTick < notes[b].startTick; });
    const double msPerTick = 60000.0 / (std::max(20.0, tempo) * kTicksPerBeat);
    const int curveStart = curve.ticks.front(), curveEnd = curve.ticks.back();
    int changed = 0;
    for (size_t k = 0; k < order.size(); ++k) {
        Note& n = notes[order[k]];
        if (!sel.empty() && !sel.count(n.id)) continue;
        int spanEnd = n.startTick + n.lengthTicks;
        if (k + 1 < order.size()) spanEnd = std::max(spanEnd, std::min(notes[order[k + 1]].startTick, spanEnd + 160));
        if (spanEnd <= curveStart || n.startTick >= curveEnd) continue;
        // In Mode2 a note's pitch takes over before its start (at its first control point, or half
        // a portamento early), so its bend starts exactly there too: any later and the line would
        // drop to zero for an instant.
        double preMs = 0.0;
        if (k > 0) {
            const Note& prev = notes[order[k - 1]];
            const double leadMs = n.pitchPoints.empty() ? n.portamentoMs * 0.5 : -n.pbsTimeMs;
            preMs = std::min(std::max(0.0, leadMs), (n.startTick - prev.startTick) * msPerTick);
        }
        const double noteMs = (spanEnd - n.startTick) * msPerTick + preMs;
        const size_t count = static_cast<size_t>(std::floor(noteMs / 5.0)) + 1;
        std::vector<double> pb(count);
        for (size_t s = 0; s < count; ++s) {
            const double tick = n.startTick + (s * 5.0 - preMs) / msPerTick;
            pb[s] = std::round(interpCurve(curve, tick) * 10.0) / 10.0;
        }
        n.pbStartMs = preMs > 0.0 ? -preMs : 0.0;
        n.pitchBend = std::move(pb);
        ++changed;
    }
    return changed;
}

} // namespace utau::core::autopitch
