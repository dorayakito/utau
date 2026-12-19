// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/VoicebankCache.hpp"
#include "core/Encoding.hpp"
#include "core/JapanesePhonemizer.hpp"
#include "core/OtoParser.hpp"
#include "core/StringUtils.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace utau::audio {

namespace {

using core::toLowerAscii;

void loadCharacterTxt(const std::filesystem::path& path, core::Voicebank& vb) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return;
    std::ostringstream buf;
    buf << file.rdbuf();
    const std::string text = core::toUtf8(buf.str());
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const auto eq = line.find('=');
        if (eq != std::string::npos) {
            const std::string key = toLowerAscii(line.substr(0, eq));
            const std::string val = line.substr(eq + 1);
            if (key == "name") vb.name = val;
            else if (key == "author") vb.author = val;
            else if (key == "image") vb.imagePath = val;
            else if (key == "web" || key == "url") vb.web = val;
            else if (key == "sample") vb.sampleWav = val;
            else vb.characterLines.push_back(line);
            continue;
        }
        // Classic UTAU character.txt also supports "名前：...", "画像：...", or "Key:Value" lines
        if (line.rfind("名前：", 0) == 0) {
            vb.name = line.substr(std::string("名前：").size());
        } else if (line.rfind("画像：", 0) == 0) {
            vb.imagePath = line.substr(std::string("画像：").size());
        } else if (line.find(':') != std::string::npos || line.find("：") != std::string::npos) {
            vb.characterLines.push_back(line);
        }
    }
}

void loadReadmeTxt(const std::filesystem::path& dir, core::Voicebank& vb) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (toLowerAscii(entry.path().filename().string()) == "readme.txt") {
            std::ifstream file(entry.path(), std::ios::binary);
            if (!file) return;
            std::ostringstream buf;
            buf << file.rdbuf();
            vb.readmeText = core::toUtf8(buf.str());
            return;
        }
    }
}

} // namespace

void VoicebankCache::setVoicebank(const core::Voicebank& vb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rootDir = vb.rootDir;
    m_otoByAlias.clear();
    m_wavCache.clear();
    m_frqCache.clear();
    m_prefixMap.clear();

    if (!m_rootDir.empty()) {
        const auto pmPath = std::filesystem::path(m_rootDir) / "prefix.map";
        if (std::filesystem::exists(pmPath)) {
            m_prefixMap.loadFromFile(pmPath.string());
        }
    }

    for (const auto& entry : vb.entries) {
        if (!entry.alias.empty()) {
            m_otoByAlias.try_emplace(entry.alias, entry);
        }
        const std::string stem = std::filesystem::path(entry.wavFile).stem().string();
        if (!stem.empty()) {
            m_otoByAlias.try_emplace(stem, entry);
        }
    }

    // Detect folder prefixes such as "F4_" written into every alias. A prefix counts only when
    // it is shared by a meaningful share of the bank, so ordinary "x_y" aliases are not affected.
    m_bankPrefixes.clear();
    std::unordered_map<std::string, size_t> prefixCounts;
    for (const auto& [alias, entry] : m_otoByAlias) {
        const size_t us = alias.find('_');
        if (us == std::string::npos || us == 0 || us + 1 >= alias.size()) continue;
        if (alias.substr(0, us).find(' ') != std::string::npos) continue;
        ++prefixCounts[alias.substr(0, us + 1)];
    }
    const size_t minCount = std::max<size_t>(10, m_otoByAlias.size() / 10);
    for (const auto& [prefix, count] : prefixCounts) {
        if (count >= minCount) m_bankPrefixes.push_back(prefix);
    }
    std::sort(m_bankPrefixes.begin(), m_bankPrefixes.end());
}

bool VoicebankCache::loadDirectory(const std::string& dirPath, core::Voicebank& outVb) {
    namespace fs = std::filesystem;
    if (!fs::exists(dirPath) || !fs::is_directory(dirPath)) {
        return false;
    }

    outVb = core::Voicebank{};
    outVb.rootDir = dirPath;
    outVb.name = fs::path(dirPath).filename().string();

    const fs::path charTxt = fs::path(dirPath) / "character.txt";
    if (fs::exists(charTxt)) {
        loadCharacterTxt(charTxt, outVb);
    }
    loadReadmeTxt(dirPath, outVb);

    for (const auto& it : fs::recursive_directory_iterator(dirPath)) {
        if (!it.is_regular_file()) continue;
        if (toLowerAscii(it.path().filename().string()) == "oto.ini") {
            const fs::path relDir = fs::relative(it.path().parent_path(), dirPath);
            auto entries = core::loadOtoIniFile(it.path().string());
            for (auto& e : entries) {
                if (relDir != ".") {
                    e.wavFile = (relDir / e.wavFile).generic_string();
                }
                outVb.entries.push_back(std::move(e));
            }
        }
    }

    setVoicebank(outVb);
    return !outVb.entries.empty();
}

void VoicebankCache::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rootDir.clear();
    m_prefixMap.clear();
    m_otoByAlias.clear();
    m_wavCache.clear();
    m_frqCache.clear();
}

const core::OtoEntry* VoicebankCache::findExact(const std::string& alias) const {
    if (alias.empty()) return nullptr;
    const auto it = m_otoByAlias.find(alias);
    return (it != m_otoByAlias.end()) ? &it->second : nullptr;
}

const core::OtoEntry* VoicebankCache::findAlias(const std::string& alias, int midiNote) const {
    if (alias.empty()) return nullptr;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_prefixMap.empty()) {
        if (const auto* hit = findExact(m_prefixMap.apply(alias, midiNote))) return hit;
    }
    if (const auto* hit = findExact(alias)) return hit;
    for (const auto& prefix : m_bankPrefixes) {
        if (const auto* hit = findExact(prefix + alias)) return hit;
    }
    return nullptr;
}

const core::OtoEntry* VoicebankCache::findOto(const std::string& lyric, int midiNote,
                                              const std::string& prevLyric) const {
    if (lyric.empty()) return nullptr;
    std::lock_guard<std::mutex> lock(m_mutex);

    auto tryWithPrefix = [&](const std::string& cand) -> const core::OtoEntry* {
        if (!m_prefixMap.empty()) {
            if (const auto* hit = findExact(m_prefixMap.apply(cand, midiNote))) {
                return hit;
            }
        }
        if (const auto* hit = findExact(cand)) {
            return hit;
        }
        for (const auto& prefix : m_bankPrefixes) {
            if (const auto* hit = findExact(prefix + cand)) {
                return hit;
            }
        }
        return nullptr;
    };

    if (!m_autoVcv) {
        return tryWithPrefix(lyric);
    }

    const auto candidates = core::buildJapaneseAliasCandidates(lyric, prevLyric);
    for (const auto& cand : candidates) {
        if (const auto* hit = tryWithPrefix(cand)) {
            return hit;
        }
    }
    return nullptr;
}

std::string VoicebankCache::resolveWavPath(const std::string& relativeWavPath) const {
    namespace fs = std::filesystem;
    if (m_rootDir.empty()) return relativeWavPath;

    std::string normalized = relativeWavPath;
    std::replace(normalized.begin(), normalized.end(), '\\', '/');

    // A voicebank may come from someone else: an oto.ini must not reach outside its own folder
    // with an absolute path or "..". Returning an empty path makes the load fail cleanly.
    const fs::path requested(normalized);
    if (requested.is_absolute()) return {};
    for (const auto& part : requested) {
        if (part == "..") return {};
    }

    const fs::path direct = fs::path(m_rootDir) / requested;
    if (fs::exists(direct)) {
        return direct.string();
    }

    const fs::path parent = direct.parent_path();
    const std::string targetName = toLowerAscii(direct.filename().string());
    if (fs::exists(parent) && fs::is_directory(parent)) {
        for (const auto& entry : fs::directory_iterator(parent)) {
            if (toLowerAscii(entry.path().filename().string()) == targetName) {
                return entry.path().string();
            }
        }
    }
    return direct.string();
}

std::shared_ptr<const core::WavData> VoicebankCache::getWav(const std::string& relativeWavPath) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (const auto it = m_wavCache.find(relativeWavPath); it != m_wavCache.end()) {
            return it->second;
        }
    }

    const std::string fullPath = resolveWavPath(relativeWavPath);
    auto data = std::make_shared<core::WavData>();
    if (!core::loadWavFile(fullPath, *data)) {
        return nullptr;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    const auto [it, _] = m_wavCache.try_emplace(relativeWavPath, std::move(data));
    return it->second;
}

std::shared_ptr<const core::FrqData> VoicebankCache::getFrq(const std::string& relativeWavPath,
                                                            const core::WavData& wav) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (const auto it = m_frqCache.find(relativeWavPath); it != m_frqCache.end()) {
            return it->second;
        }
    }

    auto frq = std::make_shared<core::FrqData>();
    const std::string fullWavPath = resolveWavPath(relativeWavPath);
    const std::string frqPath = core::frqPathForWav(fullWavPath);
    if (!std::filesystem::exists(frqPath) || !core::loadFrqFile(frqPath, *frq)) {
        *frq = core::generateFrq(wav);
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    const auto [it, _] = m_frqCache.try_emplace(relativeWavPath, std::move(frq));
    return it->second;
}

} // namespace utau::audio
