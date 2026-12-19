// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/FrqFile.hpp"
#include "core/Models.hpp"
#include "core/PrefixMap.hpp"
#include "core/WavFile.hpp"

#include <memory>
#include <vector>
#include <mutex>
#include <string>
#include <unordered_map>

namespace utau::audio {

/// True if the folder, or one inside it, has an oto.ini. DiffSinger and other banks do not.
bool isUtauVoicebank(const std::string& dirPath);

/// UTAU voicebanks below `rootDir`, sorted by path. Folders that only group singers are searched
/// too; banks of other engines are left out.
std::vector<std::string> findUtauSingers(const std::string& rootDir);

/// Caches WAV files, .frq tables, prefix.map, and resolves oto.ini aliases (CV / VCV / Multipitch).
class VoicebankCache {
public:
    void setVoicebank(const core::Voicebank& vb);
    bool loadDirectory(const std::string& dirPath, core::Voicebank& outVb);
    void clear();

    /// Exact alias lookup (with bank folder prefix fallback), no VCV candidate generation.
    const core::OtoEntry* findAlias(const std::string& alias, int midiNote = 60) const;

    const core::OtoEntry* findOto(const std::string& lyric, int midiNote = 60,
                                  const std::string& prevLyric = {}) const;

    struct AliasSuggestion {
        std::string alias;   ///< What to write in the note
        std::string wavFile;
    };
    /// oto.ini entries that match `query` (part of an alias, kana or romaji), best first. With
    /// `related`, also the aliases with the same consonant, as a list to choose from. Aliases that
    /// follow on from `prevLyric` come before the other transitions.
    std::vector<AliasSuggestion> suggestAliases(const std::string& query, int midiNote,
                                                const std::string& prevLyric, bool related, size_t limit) const;

    std::shared_ptr<const core::WavData> getWav(const std::string& relativeWavPath);
    std::shared_ptr<const core::FrqData> getFrq(const std::string& relativeWavPath,
                                                const core::WavData& wav);
    std::string resolveWavPath(const std::string& relativeWavPath) const;

    const std::string& rootDir() const { return m_rootDir; }
    bool isEmpty() const { return m_otoByAlias.empty(); }

    void setAutoVcv(bool enabled) { m_autoVcv = enabled; }
    bool autoVcv() const { return m_autoVcv; }

    const core::PrefixMap& prefixMap() const { return m_prefixMap; }
    void setPrefixMap(core::PrefixMap pm) { m_prefixMap = std::move(pm); }

private:
    const core::OtoEntry* findExact(const std::string& alias) const;
    const core::OtoEntry* findAliasLocked(const std::string& alias, int midiNote) const;
    /// Alias prepared for suggestAliases.
    struct AliasKey {
        const core::OtoEntry* entry = nullptr;
        std::string alias, base; ///< As written, and without the bank's folder prefix
        std::string lower;       ///< base in lower case
        std::string lead, last;  ///< Words before the last one ("a" in "a か"), and the last
        std::string romaji;      ///< Last word in romaji ("ka")
    };
    std::vector<AliasKey> m_aliasKeys;

    mutable std::mutex m_mutex;
    std::string m_rootDir;
    core::PrefixMap m_prefixMap;
    bool m_autoVcv = true;
    std::unordered_map<std::string, core::OtoEntry> m_otoByAlias;
    /// Aliases written with a shared folder prefix (e.g. "F4_か"): lookups fall back to these.
    std::vector<std::string> m_bankPrefixes;
    std::unordered_map<std::string, std::shared_ptr<core::WavData>> m_wavCache;
    std::unordered_map<std::string, std::shared_ptr<core::FrqData>> m_frqCache;
};

} // namespace utau::audio
