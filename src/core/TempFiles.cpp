// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/TempFiles.hpp"

#include <atomic>
#include <cstdlib>
#include <string>
#include <system_error>
#include <vector>

#include <unistd.h>

namespace utau::core {
namespace {

namespace fs = std::filesystem;

struct PrivateDir {
    fs::path path;

    PrivateDir() {
        std::error_code ec;
        const fs::path base = fs::temp_directory_path(ec);
        if (ec || base.empty()) return;
        // mkdtemp creates the directory atomically with mode 0700 and a random name.
        std::string pattern = (base / "utau-rt-XXXXXX").string();
        std::vector<char> buf(pattern.begin(), pattern.end());
        buf.push_back('\0');
        if (::mkdtemp(buf.data()) != nullptr) path = fs::path(buf.data());
    }

    ~PrivateDir() {
        if (path.empty()) return;
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

PrivateDir& privateDir() {
    static PrivateDir dir; // thread-safe initialization
    return dir;
}

std::atomic<unsigned long long> g_counter{0};

} // namespace

fs::path privateTempDir() {
    return privateDir().path;
}

fs::path uniqueTempPath(const std::string& prefix, const std::string& suffix) {
    const fs::path dir = privateTempDir();
    if (dir.empty()) return {};
    return dir / (prefix + std::to_string(g_counter.fetch_add(1)) + suffix);
}

fs::path userCacheDir() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg && fs::path(xdg).is_absolute()) return fs::path(xdg) / "utau-rt";
    if (const char* home = std::getenv("HOME"); home && *home) return fs::path(home) / ".cache" / "utau-rt";
    return privateTempDir() / "cache";
}

} // namespace utau::core
