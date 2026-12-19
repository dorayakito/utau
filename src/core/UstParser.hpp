// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Models.hpp"

#include <string>
#include <vector>

namespace utau::core {

struct UstPendingPitch {
    std::vector<double> pbw;
    std::vector<double> pby;
    std::vector<PitchCurveType> pbm;
};

/// Parses a single key=value property line of a Note in classic .ust format.
void parseUstNoteProperty(const std::string& key, const std::string& val,
                          Note& note, UstPendingPitch& pending, double defaultTempo = 120.0);

/// Resolves pending Mode2 PBW/PBY/PBM vectors onto `note.pitchPoints`.
void finalizeUstNotePitch(Note& note, UstPendingPitch& pending);

/// Parses a classic .ust file payload (Shift-JIS or UTF-8) into a Project.
Project parseUst(const std::string& rawBytes);

/// Loads and parses a .ust file from disk.
Project loadUstFile(const std::string& filePath);

} // namespace utau::core
