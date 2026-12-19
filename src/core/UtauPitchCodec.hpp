// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

namespace utau::core {

/// Encodes a sequence of pitch offsets (in cents, -2048..2047) into the classic
/// UTAU Base64 + #count# RLE pitchbend CLI argument used by external resamplers.
std::string encodeUtauPitchBend(const std::vector<int>& cents);

/// Decodes a classic UTAU Base64 + #count# RLE pitchbend string back into cents.
std::vector<int> decodeUtauPitchBend(const std::string& encoded);

/// Converts a MIDI note number (e.g. 60) to classic UTAU note name (e.g. "C4").
std::string midiToUtauNoteName(int midiNote);

} // namespace utau::core
