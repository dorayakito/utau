// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Scratch files exchanged with external programs (resamplers, wavtools, plugins). They live in a
// private directory so other users of the machine cannot predict, pre-create or read them.
#include <filesystem>
#include <string>

namespace utau::core {

/// This process's private scratch directory (mode 0700, unique name), created on first use and
/// removed when the program exits. Empty if it could not be created.
std::filesystem::path privateTempDir();

/// A fresh, unused file path inside privateTempDir(): `<prefix><counter><suffix>`.
/// Empty if the private directory is unavailable.
std::filesystem::path uniqueTempPath(const std::string& prefix, const std::string& suffix);

/// Per-user cache directory for this app: $XDG_CACHE_HOME/utau-rt, else ~/.cache/utau-rt.
/// Not created here.
std::filesystem::path userCacheDir();

} // namespace utau::core
