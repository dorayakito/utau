// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Models.hpp"

#include <ostream>
#include <string>

namespace utau::core {

/// Writes the key=value properties of a single Note in classic .ust format.
void writeUstNoteBody(std::ostream& os, const Note& note, bool includeEmptyOverrides = false);

/// Serializes a Project into classic UTAU .ust text format (UTF-8).
std::string serializeUst(const Project& project);

/// Writes a Project to a .ust file on disk.
bool saveUstFile(const std::string& filePath, const Project& project);

} // namespace utau::core
