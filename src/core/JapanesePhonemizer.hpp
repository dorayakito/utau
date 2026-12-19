// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

namespace utau::core {

/// Converts Romaji syllables (e.g. "ka", "shi", "tsu", "kya", "nn") to Hiragana.
/// Returns the input unchanged if it is already Hiragana/Katakana or unrecognized.
std::string romajiToHiragana(const std::string& input);

/// Extracts the trailing vowel ("a", "i", "u", "e", "o", "n", or "") from a
/// Hiragana, Katakana, or Romaji lyric.
std::string extractTrailingVowel(const std::string& lyric);

/// Consonant onset of a CV syllable written in Romaji or Hiragana ("ka" -> "k",
/// "shi" -> "sh", "か" -> "k"). Returns empty for pure vowels, "n" and rests.
std::string syllableConsonant(const std::string& lyric);

/// Builds prioritized candidate oto.ini aliases for a Japanese VCV/CVVC/CV note,
/// accepting input in either Romaji or Hiragana.
std::vector<std::string> buildJapaneseAliasCandidates(const std::string& lyric,
                                                      const std::string& prevLyric);

} // namespace utau::core
