// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/PrefixMap.hpp"
#include "core/Encoding.hpp"
#include "core/StringUtils.hpp"

#include <array>
#include <cctype>
#include <fstream>
#include <sstream>

namespace utau::core {

int PrefixMap::noteNameToMidi(const std::string& name) {
    if (name.size() < 2) return -1;
    static constexpr std::array<int, 7> kBase = {
        9, // A
        11,// B
        0, // C
        2, // D
        4, // E
        5, // F
        7  // G
    };
    const char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    if (letter < 'A' || letter > 'G') return -1;

    int semitone = kBase[static_cast<size_t>(letter - 'A')];
    size_t idx = 1;
    if (idx < name.size() && (name[idx] == '#' || name[idx] == 'b')) {
        semitone += (name[idx] == '#') ? 1 : -1;
        ++idx;
    }
    if (idx >= name.size()) return -1;

    int octave = 0;
    bool neg = false;
    if (name[idx] == '-') {
        neg = true;
        ++idx;
    }
    if (idx >= name.size() || !std::isdigit(static_cast<unsigned char>(name[idx]))) return -1;
    while (idx < name.size() && std::isdigit(static_cast<unsigned char>(name[idx]))) {
        octave = octave * 10 + (name[idx] - '0');
        ++idx;
    }
    if (neg) octave = -octave;
    return (octave + 1) * 12 + semitone;
}

std::string PrefixMap::midiToNoteName(int midiNote) {
    static constexpr std::array<const char*, 12> kNames = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int pc = ((midiNote % 12) + 12) % 12;
    const int octave = (midiNote / 12) - 1;
    return std::string(kNames[static_cast<size_t>(pc)]) + std::to_string(octave);
}

void PrefixMap::setEntry(int midiNote, const PrefixSuffix& ps) {
    if (ps.prefix.empty() && ps.suffix.empty()) {
        m_map.erase(midiNote);
    } else {
        m_map[midiNote] = ps;
    }
}

bool PrefixMap::saveToFile(const std::string& filePath) const {
    std::ostringstream os;
    for (int midi = 108; midi >= 24; --midi) {
        const auto it = m_map.find(midi);
        if (it == m_map.end()) continue;
        if (it->second.prefix.empty() && it->second.suffix.empty()) continue;
        os << midiToNoteName(midi) << "\t" << it->second.prefix << "\t" << it->second.suffix << "\n";
    }
    const std::string payload = os.str();
    std::ofstream file(filePath, std::ios::binary);
    if (!file) return false;
    file.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    return static_cast<bool>(file);
}

void PrefixMap::parse(const std::string& rawBytes) {
    m_map.clear();
    const std::string text = toUtf8(rawBytes);
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        const size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const size_t t2 = line.find('\t', t1 + 1);

        const std::string noteStr = trim(line.substr(0, t1));
        const int midi = noteNameToMidi(noteStr);
        if (midi < 0) continue;

        PrefixSuffix ps;
        if (t2 == std::string::npos) {
            ps.prefix = line.substr(t1 + 1);
        } else {
            ps.prefix = line.substr(t1 + 1, t2 - (t1 + 1));
            ps.suffix = line.substr(t2 + 1);
        }
        m_map[midi] = std::move(ps);
    }
}

bool PrefixMap::loadFromFile(const std::string& filePath) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file) return false;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    parse(buffer.str());
    return true;
}

std::string PrefixMap::apply(const std::string& lyric, int midiNote) const {
    const auto it = m_map.find(midiNote);
    if (it == m_map.end()) return lyric;
    return it->second.prefix + lyric + it->second.suffix;
}

} // namespace utau::core
