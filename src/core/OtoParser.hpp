// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Models.hpp"

#include <string>
#include <vector>

namespace utau::core {

/// Parses an oto.ini payload (Shift-JIS or UTF-8) into OtoEntry records.
std::vector<OtoEntry> parseOtoIni(const std::string& rawBytes);

/// Loads and parses an oto.ini file from disk.
std::vector<OtoEntry> loadOtoIniFile(const std::string& filePath);

/// Serializes OtoEntry records into UTF-8 oto.ini format.
std::string serializeOtoIni(const std::vector<OtoEntry>& entries);

/// Saves OtoEntry records to an oto.ini file on disk (UTF-8).
bool saveOtoIniFile(const std::string& filePath, const std::vector<OtoEntry>& entries);

} // namespace utau::core
