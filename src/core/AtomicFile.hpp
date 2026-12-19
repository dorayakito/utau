// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <string_view>

namespace utau::core {

/// Replace a file only after its complete contents have been written and flushed.
/// A failure leaves any previous version in place.
[[nodiscard]] bool writeFileAtomically(const std::string& path, std::string_view bytes);

} // namespace utau::core
