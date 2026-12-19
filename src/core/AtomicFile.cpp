// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/AtomicFile.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

namespace utau::core {

bool writeFileAtomically(const std::string& path, std::string_view bytes) {
    if (path.empty() || path.find('\0') != std::string::npos) return false;
    std::filesystem::path dest(path);
    struct stat info{};
    const bool exists = ::lstat(dest.c_str(), &info) == 0;
    if (!exists && errno != ENOENT) return false;
    // Save through a symlink without replacing the link or creating a dangling target.
    if (exists && S_ISLNK(info.st_mode)) {
        std::error_code ec;
        dest = std::filesystem::canonical(dest, ec);
        if (ec || ::stat(dest.c_str(), &info) != 0) return false;
    }
    if (exists && (!S_ISREG(info.st_mode) || ::access(dest.c_str(), W_OK) != 0)) return false;

    // Same directory guarantees rename cannot cross filesystems. mkstemp starts private.
    std::string tmp = (dest.parent_path() / ".utau-rt-XXXXXX").string();
    const int fd = ::mkstemp(tmp.data());
    if (fd < 0) return false;
    while (!bytes.empty()) {
        const auto n = ::write(fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        bytes.remove_prefix(static_cast<size_t>(n));
    }
    // mkstemp files are private: give a new file the permissions an ordinary save would.
    mode_t mode = info.st_mode & 0777;
    if (!exists) {
        const mode_t mask = ::umask(077);
        ::umask(mask);
        mode = 0666 & ~mask;
    }
    const bool written = bytes.empty() && ::fchmod(fd, mode) == 0
                         && ::fsync(fd) == 0;
    if (::close(fd) == 0 && written && ::rename(tmp.c_str(), dest.c_str()) == 0) return true;
    ::unlink(tmp.c_str());
    return false;
}

} // namespace utau::core
