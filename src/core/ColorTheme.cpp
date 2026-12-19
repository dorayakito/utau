// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ColorTheme.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace utau::core {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool isAscii(const std::string& s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            lines.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) {
        if (cur.back() == '\r') cur.pop_back();
        lines.push_back(cur);
    }
    return lines;
}

bool isKnownKey(const std::string& key) {
    for (const auto& k : utauColorKeys()) if (key == k.key) return true;
    for (const auto& k : extensionColorKeys()) if (key == k.key) return true;
    return false;
}

ColorTheme themeFromTable(const std::string& name, std::initializer_list<std::pair<const char*, uint32_t>> table) {
    ColorTheme t;
    t.name = name;
    for (const auto& [key, rgb] : table) t.colors[key] = rgb;
    return t;
}

} // namespace

const std::vector<ColorKeyInfo>& utauColorKeys() {
    // Defaults are legacy UTAU's standard colors (標準配色), converted to 0xRRGGBB.
    static const std::vector<ColorKeyInfo> keys = {
        {"COLOR_PIANO1", "White key", 0xFFFFFF},
        {"COLOR_PIANO2", "Black key", 0x404040},
        {"COLOR_ROLL1", "Piano roll row (white key)", 0xFFFFFF},
        {"COLOR_ROLL2", "Piano roll row (black key)", 0xE0E0E0},
        {"COLOR_SHADOW", "Piano roll row divider", 0x808080},
        {"COLOR_SEPA1", "Measure line", 0xFF40FF},
        {"COLOR_SEPA2", "Quarter note line", 0x8080FF},
        {"COLOR_BACK", "Measure background", 0xFFFFFF},
        {"COLOR_FORE", "Measure / octave text", 0x000000},
        {"COLOR_NOTE_NOR", "Note", 0x00C0FF},
        {"COLOR_NOTE_TOP", "Note (first of selection)", 0xFF80FF},
        {"COLOR_NOTE_SEL", "Note (selected)", 0xFF40FF},
        {"COLOR_NOTE_TNOR", "Note text", 0x000000},
        {"COLOR_NOTE_TTOP", "Note text (first of selection)", 0x000080},
        {"COLOR_NOTE_TSEL", "Note text (selected)", 0x000080},
        {"COLOR_NOTE_RNOR", "Rest", 0xFFFFFF},
        {"COLOR_NOTE_RTOP", "Rest (first of selection)", 0xC0C0C0},
        {"COLOR_NOTE_RSEL", "Rest (selected)", 0x808080},
        {"COLOR_PTCH_NOR", "Pitch line", 0x0000FF},
        {"COLOR_PTCH_SEL", "Pitch line (selected)", 0xFF0000},
        {"COLOR_TEMPO_ALL", "Initial tempo text", 0x0000FF},
        {"COLOR_TEMPO_NOR", "Tempo change text", 0xFF0000},
    };
    return keys;
}

const std::vector<ColorKeyInfo>& extensionColorKeys() {
    // Defaults follow a light UTAU look, so an imported UTAU theme gets sensible lanes.
    static const std::vector<ColorKeyInfo> keys = {
        {"UTAURT_CANVAS", "Window canvas", 0xEBEEF2},
        {"UTAURT_PANEL", "Lane label panel", 0xE4E7EC},
        {"UTAURT_LANE_BACK", "Parameter lane background", 0xF0F3F7},
        {"UTAURT_LANE_LINE", "Parameter lane guide lines", 0xD0D7E0},
        {"UTAURT_LANE_TEXT", "Parameter lane text", 0x28303A},
    };
    return keys;
}

uint32_t ColorTheme::color(const std::string& key) const {
    if (const auto v = find(key)) return *v;
    for (const auto& k : utauColorKeys()) if (key == k.key) return k.utauDefault;
    for (const auto& k : extensionColorKeys()) if (key == k.key) return k.utauDefault;
    return 0;
}

std::optional<uint32_t> ColorTheme::find(const std::string& key) const {
    const auto it = colors.find(key);
    if (it == colors.end()) return std::nullopt;
    return it->second;
}

std::optional<uint32_t> parseVbColor(const std::string& raw) {
    const std::string text = trim(raw);
    bool bgr = true;
    std::string digits;
    if (text.size() > 2 && text[0] == '&' && (text[1] == 'H' || text[1] == 'h')) {
        digits = text.substr(2);
    } else if (text.size() > 1 && text[0] == '#') {
        digits = text.substr(1);
        bgr = false;
    } else {
        return std::nullopt;
    }
    if (digits.empty() || digits.size() > 6) return std::nullopt;
    for (char c : digits) if (!std::isxdigit(static_cast<unsigned char>(c))) return std::nullopt;
    const uint32_t v = static_cast<uint32_t>(std::stoul(digits, nullptr, 16));
    if (!bgr) return v;
    // VB colors are 0x00BBGGRR: swap to 0xRRGGBB.
    return ((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF);
}

std::string formatVbColor(uint32_t rgb) {
    const uint32_t bgr = ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "&H%06X", bgr & 0xFFFFFF);
    return buf;
}

std::vector<ColorTheme> builtinColorThemes() {
    ColorTheme utauRt = themeFromTable("UTAU-RT", {
        {"COLOR_PIANO1", 0xF8F9FB}, {"COLOR_PIANO2", 0x444A52},
        {"COLOR_ROLL1", 0xF8FAFC}, {"COLOR_ROLL2", 0xE8ECF1}, {"COLOR_SHADOW", 0xDCE2E8},
        {"COLOR_SEPA1", 0xE141C8}, {"COLOR_SEPA2", 0xA8BEE2},
        {"COLOR_BACK", 0xF6F8FA}, {"COLOR_FORE", 0x232832},
        {"COLOR_NOTE_NOR", 0x00A5E1}, {"COLOR_NOTE_TOP", 0xE11EAF}, {"COLOR_NOTE_SEL", 0xE11EAF},
        {"COLOR_NOTE_TNOR", 0x0F1928}, {"COLOR_NOTE_TTOP", 0x0F1928}, {"COLOR_NOTE_TSEL", 0x0F1928},
        {"COLOR_NOTE_RNOR", 0x96A0AF}, {"COLOR_NOTE_RTOP", 0xBE78AA}, {"COLOR_NOTE_RSEL", 0xBE78AA},
        {"COLOR_PTCH_NOR", 0xD7412D}, {"COLOR_PTCH_SEL", 0xD7412D},
        {"COLOR_TEMPO_ALL", 0x2855BE}, {"COLOR_TEMPO_NOR", 0x2855BE},
        {"UTAURT_CANVAS", 0xEBEEF2}, {"UTAURT_PANEL", 0xE4E7EC},
        {"UTAURT_LANE_BACK", 0xF0F3F7}, {"UTAURT_LANE_LINE", 0xD0D7E0}, {"UTAURT_LANE_TEXT", 0x28303A},
    });

    ColorTheme standard;
    standard.name = "UTAU Standard";
    for (const auto& k : utauColorKeys()) standard.colors[k.key] = k.utauDefault;

    ColorTheme dark = themeFromTable("Dark", {
        {"COLOR_PIANO1", 0x3A3E46}, {"COLOR_PIANO2", 0x1C1E23},
        {"COLOR_ROLL1", 0x282B31}, {"COLOR_ROLL2", 0x212429}, {"COLOR_SHADOW", 0x32363D},
        {"COLOR_SEPA1", 0xC850BE}, {"COLOR_SEPA2", 0x464E5C},
        {"COLOR_BACK", 0x1E2025}, {"COLOR_FORE", 0xD2D7DE},
        {"COLOR_NOTE_NOR", 0x40AAEB}, {"COLOR_NOTE_TOP", 0xFF78D2}, {"COLOR_NOTE_SEL", 0xEB5ABE},
        {"COLOR_NOTE_TNOR", 0xEBF0F5}, {"COLOR_NOTE_TTOP", 0xFFFFFF}, {"COLOR_NOTE_TSEL", 0xFFFFFF},
        {"COLOR_NOTE_RNOR", 0x5A5F69}, {"COLOR_NOTE_RTOP", 0x8C8C96}, {"COLOR_NOTE_RSEL", 0x787882},
        {"COLOR_PTCH_NOR", 0xFF6E5A}, {"COLOR_PTCH_SEL", 0xFFC850},
        {"COLOR_TEMPO_ALL", 0x78AAFF}, {"COLOR_TEMPO_NOR", 0xFFAA50},
        {"UTAURT_CANVAS", 0x181A1E}, {"UTAURT_PANEL", 0x24272D},
        {"UTAURT_LANE_BACK", 0x1E2126}, {"UTAURT_LANE_LINE", 0x3A3F48}, {"UTAURT_LANE_TEXT", 0xC8CED6},
    });
    dark.darkInterface = true;
    return {utauRt, standard, dark};
}

bool isBuiltinColorTheme(const std::string& name) {
    for (const auto& t : builtinColorThemes()) if (t.name == name) return true;
    return false;
}

std::vector<ColorTheme> parseColorThemeList(const std::string& text) {
    std::vector<ColorTheme> themes;
    ColorTheme* cur = nullptr;
    for (const std::string& rawLine : splitLines(text)) {
        std::string line = trim(rawLine);
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF) line = line.substr(3); // UTF-8 BOM
        if (line.empty() || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            const std::string name = trim(line.substr(1, line.size() - 2));
            auto it = std::find_if(themes.begin(), themes.end(), [&](const ColorTheme& t) { return t.name == name; });
            if (it == themes.end()) {
                themes.push_back(ColorTheme{});
                themes.back().name = name;
                cur = &themes.back();
            } else {
                cur = &*it;
            }
            continue;
        }
        if (!cur) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string val = trim(line.substr(eq + 1));
        if (key == "TransformTitle") {
            cur->transformTitle = val;
        } else if (key == "UTAURT_DARK_UI") {
            cur->darkInterface = (val == "1" || val == "True" || val == "true");
        } else if (isKnownKey(key)) {
            if (const auto rgb = parseVbColor(val)) cur->colors[key] = *rgb;
        }
    }
    themes.erase(std::remove_if(themes.begin(), themes.end(), [](const ColorTheme& t) {
        return t.name.empty() || t.colors.empty();
    }), themes.end());
    return themes;
}

std::string writeColorThemeList(const std::vector<ColorTheme>& themes) {
    std::ostringstream out;
    for (const auto& t : themes) {
        out << '[' << t.name << "]\r\n";
        for (const auto& k : utauColorKeys()) out << k.key << '=' << formatVbColor(t.color(k.key)) << "\r\n";
        out << "TransformTitle=" << t.transformTitle << "\r\n";
        for (const auto& k : extensionColorKeys()) {
            if (const auto v = t.find(k.key)) out << k.key << '=' << formatVbColor(*v) << "\r\n";
        }
        if (t.darkInterface) out << "UTAURT_DARK_UI=1\r\n";
    }
    return out.str();
}

ColorTheme colorThemeFromSettingIni(const std::string& text, const std::string& name) {
    ColorTheme t;
    t.name = name;
    for (const std::string& rawLine : splitLines(text)) {
        const std::string line = trim(rawLine);
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        if (key.rfind("COLOR_", 0) != 0 || !isKnownKey(key)) continue;
        if (const auto rgb = parseVbColor(line.substr(eq + 1))) t.colors[key] = *rgb;
    }
    return t;
}

std::string applyColorThemeToSettingIni(const std::string& settingIni, const ColorTheme& theme) {
    std::map<std::string, std::string> wanted;
    for (const auto& k : utauColorKeys()) wanted[k.key] = formatVbColor(theme.color(k.key));
    // UTAU reads setting.ini as Shift-JIS: only write an ASCII title, never mis-encoded text.
    if (!theme.transformTitle.empty() && isAscii(theme.transformTitle)) wanted["TransformTitle"] = theme.transformTitle;

    const bool crlf = settingIni.find("\r\n") != std::string::npos || settingIni.empty();
    const char* eol = crlf ? "\r\n" : "\n";
    std::string out;
    for (const std::string& line : splitLines(settingIni)) {
        const size_t eq = line.find('=');
        const std::string key = eq == std::string::npos ? std::string() : trim(line.substr(0, eq));
        const auto it = wanted.find(key);
        if (it != wanted.end()) {
            out += key + "=" + it->second + eol;
            wanted.erase(it);
        } else {
            out += line + eol;
        }
    }
    for (const auto& k : utauColorKeys()) {
        if (const auto it = wanted.find(k.key); it != wanted.end()) out += it->first + "=" + it->second + eol;
    }
    if (const auto it = wanted.find("TransformTitle"); it != wanted.end()) out += "TransformTitle=" + it->second + eol;
    return out;
}

} // namespace utau::core
