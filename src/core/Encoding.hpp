// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace utau::core {

/// Checks whether a byte string is valid UTF-8.
bool isValidUtf8(const std::string& input);

/// Converts legacy UTAU text (UTF-8 or Shift-JIS/CP932) to UTF-8, stripping any UTF-8 BOM.
std::string toUtf8(const std::string& raw);

} // namespace utau::core
