// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <unordered_map>

namespace utau::core {

struct PrefixSuffix {
    std::string prefix;
    std::string suffix;
};

/// Classic UTAU prefix.map for multipitch voicebanks (maps MIDI note -> prefix/suffix).
class PrefixMap {
public:
    void clear() { m_map.clear(); }
    void parse(const std::string& rawBytes);
    bool loadFromFile(const std::string& filePath);

    std::string apply(const std::string& lyric, int midiNote) const;
    bool empty() const { return m_map.empty(); }

    const std::unordered_map<int, PrefixSuffix>& entries() const { return m_map; }
    void setEntry(int midiNote, const PrefixSuffix& ps);
    bool saveToFile(const std::string& filePath) const;

    static int noteNameToMidi(const std::string& name);
    static std::string midiToNoteName(int midiNote);

private:
    std::unordered_map<int, PrefixSuffix> m_map;
};

} // namespace utau::core
