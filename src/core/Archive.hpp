// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace utau::core {

struct ExtractLimits {
    std::uint64_t maxTotalBytes = 1ull << 30; ///< Uncompressed size of all files together
    std::size_t maxEntries = 20000;
};

/// Unpacks a .zip (stored / deflate) or .tar.gz / .tgz archive into `destDir`, which
/// must exist. Downloaded archives are untrusted: entries with absolute paths, ".."
/// components or backslashes are refused, links and device nodes are skipped, and the
/// limits above stop archive bombs. `stripComponents` drops leading folders (like tar's
/// --strip-components). On failure `error` says why; files written so far stay.
bool extractArchive(const std::string& archivePath, const std::string& destDir, std::string& error,
                    int stripComponents = 0, const ExtractLimits& limits = {});

/// Relative path a safe entry name maps to after stripping, or empty when it must be refused.
std::string sanitizeArchivePath(const std::string& name, int stripComponents);

} // namespace utau::core
