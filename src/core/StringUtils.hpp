// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cctype>
#include <charconv>
#include <string>
#include <vector>

namespace utau::core {

inline std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

inline std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
        ++start;
    }
    return s.substr(start);
}

inline int parseIntOr(const std::string& s, int fallback) {
    if (s.empty()) return fallback;
    int val = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    return (ec == std::errc{} && ptr != s.data()) ? val : fallback;
}

inline double parseDoubleOr(const std::string& s, double fallback) {
    if (s.empty()) return fallback;
    double val = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    return (ec == std::errc{} && ptr != s.data()) ? val : fallback;
}

inline std::vector<std::string> splitCsv(const std::string& s, char delim) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t pos = s.find(delim, start);
        if (pos == std::string::npos) {
            out.push_back(trim(s.substr(start)));
            break;
        }
        out.push_back(trim(s.substr(start, pos - start)));
        start = pos + 1;
    }
    return out;
}

/// Lyrics as one line, separated by spaces. A lyric with spaces in it goes between quotes: ka "a k" i
inline std::string joinLyrics(const std::vector<std::string>& lyrics) {
    std::string out;
    for (const std::string& l : lyrics) {
        if (!out.empty()) out += ' ';
        const bool quote = l.empty() || l.front() == '"' || l.find_first_of(" \t") != std::string::npos ||
                           l.find("\xE3\x80\x80") != std::string::npos;
        if (!quote) {
            out += l;
            continue;
        }
        out += '"';
        for (char c : l) {
            if (c == '"') out += '"'; // doubled inside quotes
            out += c;
        }
        out += '"';
    }
    return out;
}

/// The inverse of joinLyrics. Full-width spaces also separate; a quote never closed is plain text.
inline std::vector<std::string> splitLyrics(const std::string& text) {
    std::vector<std::string> out;
    const auto spaceAt = [&](size_t i) -> size_t {
        if (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r') return 1;
        return text.compare(i, 3, "\xE3\x80\x80") == 0 ? 3 : 0;
    };
    size_t i = 0;
    while (i < text.size()) {
        if (const size_t n = spaceAt(i)) {
            i += n;
            continue;
        }
        if (text[i] == '"') {
            std::string word;
            size_t j = i + 1;
            bool closed = false;
            for (; j < text.size(); ++j) {
                if (text[j] == '"') {
                    if (j + 1 < text.size() && text[j + 1] == '"') ++j;
                    else { closed = true; break; }
                }
                word += text[j];
            }
            if (closed) {
                out.push_back(std::move(word));
                i = j + 1;
                continue;
            }
        }
        const size_t start = i;
        while (i < text.size() && spaceAt(i) == 0) ++i;
        out.push_back(text.substr(start, i - start));
    }
    return out;
}

} // namespace utau::core
