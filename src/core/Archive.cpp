// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Archive.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace utau::core {
namespace {

std::uint16_t rd16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
std::uint32_t rd32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

/// Writes one extracted file below `dest`. The path was sanitized already; the prefix check
/// here is a second guard against anything that slipped through.
bool writeFile(const fs::path& dest, const std::string& rel, const std::string& data, bool executable,
               std::string& error) {
    const fs::path target = (dest / fs::path(rel)).lexically_normal();
    const std::string base = (dest.lexically_normal() / "").string();
    if (target.string().rfind(base, 0) != 0) {
        error = "entry escapes the destination: " + rel;
        return false;
    }
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (fs::is_symlink(target, ec)) fs::remove(target, ec); // never write through a link
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot write " + target.string();
        return false;
    }
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) {
        error = "cannot write " + target.string();
        return false;
    }
    out.close();
    auto perms = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::others_read;
    if (executable) perms |= fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
    fs::permissions(target, perms, ec);
    return true;
}

bool makeDir(const fs::path& dest, const std::string& rel) {
    std::error_code ec;
    fs::create_directories(dest / fs::path(rel), ec);
    return !ec;
}

bool extractZip(const std::string& path, const fs::path& dest, std::string& error, int strip,
                const ExtractLimits& limits) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot open archive"; return false; }
    std::string buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* d = reinterpret_cast<const unsigned char*>(buf.data());
    const size_t n = buf.size();
    if (n < 22) { error = "not a zip archive"; return false; }

    // End of central directory: the last 22 bytes, plus up to 64 KiB of comment.
    size_t eocd = std::string::npos;
    for (size_t i = n - 22 + 1; i-- > (n > 22 + 65535 ? n - 22 - 65535 : 0);) {
        if (rd32(d + i) == 0x06054b50) { eocd = i; break; }
    }
    if (eocd == std::string::npos) { error = "zip directory not found"; return false; }
    const std::uint16_t count = rd16(d + eocd + 10);
    const std::uint32_t cdSize = rd32(d + eocd + 12);
    const std::uint32_t cdOffset = rd32(d + eocd + 16);
    if (count == 0xFFFF || cdOffset == 0xFFFFFFFFu) { error = "zip64 archives are not supported"; return false; }
    if (static_cast<std::uint64_t>(cdOffset) + cdSize > n) { error = "corrupt zip directory"; return false; }
    if (count > limits.maxEntries) { error = "too many entries"; return false; }

    std::uint64_t total = 0;
    size_t p = cdOffset;
    for (std::uint16_t e = 0; e < count; ++e) {
        if (p + 46 > n || rd32(d + p) != 0x02014b50) { error = "corrupt zip entry"; return false; }
        const std::uint16_t flags = rd16(d + p + 8);
        const std::uint16_t method = rd16(d + p + 10);
        const std::uint32_t crc = rd32(d + p + 16);
        const std::uint32_t csize = rd32(d + p + 20);
        const std::uint32_t usize = rd32(d + p + 24);
        const std::uint16_t nameLen = rd16(d + p + 28), extraLen = rd16(d + p + 30), commentLen = rd16(d + p + 32);
        const std::uint32_t extAttr = rd32(d + p + 38);
        const std::uint32_t localOffset = rd32(d + p + 42);
        if (p + 46 + nameLen > n) { error = "corrupt zip entry"; return false; }
        const std::string name(reinterpret_cast<const char*>(d + p + 46), nameLen);
        p += 46u + nameLen + extraLen + commentLen;

        const std::uint32_t unixMode = extAttr >> 16;
        const bool isDir = !name.empty() && name.back() == '/';
        if ((unixMode & 0170000) == 0120000) continue; // symbolic link: skipped
        const std::string rel = sanitizeArchivePath(name, strip);
        if (rel.empty()) {
            if (sanitizeArchivePath(name, 0).empty()) { error = "unsafe path in archive: " + name; return false; }
            continue; // only stripped away
        }
        if (isDir) { makeDir(dest, rel); continue; }
        if (flags & 1) { error = "encrypted zip entries are not supported"; return false; }
        total += usize;
        if (total > limits.maxTotalBytes) { error = "archive is larger than allowed"; return false; }

        if (static_cast<std::uint64_t>(localOffset) + 30 > n || rd32(d + localOffset) != 0x04034b50) {
            error = "corrupt zip entry";
            return false;
        }
        const size_t dataStart = localOffset + 30u + rd16(d + localOffset + 26) + rd16(d + localOffset + 28);
        if (static_cast<std::uint64_t>(dataStart) + csize > n) { error = "corrupt zip entry"; return false; }

        std::string data;
        if (method == 0) {
            if (csize != usize) { error = "corrupt zip entry"; return false; }
            data.assign(reinterpret_cast<const char*>(d + dataStart), csize);
        } else if (method == 8) {
            data.resize(usize);
            z_stream zs{};
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { error = "zlib error"; return false; }
            zs.next_in = const_cast<Bytef*>(d + dataStart);
            zs.avail_in = csize;
            zs.next_out = reinterpret_cast<Bytef*>(data.data());
            zs.avail_out = usize;
            const int rc = inflate(&zs, Z_FINISH);
            const bool ok = rc == Z_STREAM_END && zs.total_out == usize;
            inflateEnd(&zs);
            if (!ok) { error = "cannot decompress " + name; return false; }
        } else {
            error = "unsupported zip compression in " + name;
            return false;
        }
        if (crc32(0L, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size())) != crc) {
            error = "checksum mismatch in " + name;
            return false;
        }
        if (!writeFile(dest, rel, data, (unixMode & 0111) != 0, error)) return false;
    }
    return true;
}

std::uint64_t tarNumber(const char* field, size_t len) {
    if (static_cast<unsigned char>(field[0]) & 0x80) { // base-256 for big sizes
        std::uint64_t v = static_cast<unsigned char>(field[0]) & 0x7F;
        for (size_t i = 1; i < len; ++i) v = (v << 8) | static_cast<unsigned char>(field[i]);
        return v;
    }
    std::uint64_t v = 0;
    for (size_t i = 0; i < len && field[i]; ++i) {
        if (field[i] == ' ') continue;
        if (field[i] < '0' || field[i] > '7') break;
        v = v * 8 + static_cast<std::uint64_t>(field[i] - '0');
    }
    return v;
}

bool readExact(gzFile gz, char* out, size_t len) {
    size_t got = 0;
    while (got < len) {
        const int r = gzread(gz, out + got, static_cast<unsigned>(std::min<size_t>(len - got, 1u << 20)));
        if (r <= 0) return false;
        got += static_cast<size_t>(r);
    }
    return true;
}

bool extractTarGz(const std::string& path, const fs::path& dest, std::string& error, int strip,
                  const ExtractLimits& limits) {
    gzFile gz = gzopen(path.c_str(), "rb");
    if (!gz) { error = "cannot open archive"; return false; }
    struct Closer { gzFile g; ~Closer() { gzclose(g); } } closer{gz};

    std::uint64_t total = 0;
    size_t entries = 0;
    std::string longName;
    std::array<char, 512> h{};
    while (true) {
        if (!readExact(gz, h.data(), h.size())) { error = "truncated archive"; return false; }
        if (std::all_of(h.begin(), h.end(), [](char c) { return c == 0; })) return true; // end marker
        if (++entries > limits.maxEntries) { error = "too many entries"; return false; }
        const char type = h[156];
        const std::uint64_t size = tarNumber(h.data() + 124, 12);
        if (size > limits.maxTotalBytes) { error = "archive is larger than allowed"; return false; }
        const std::uint64_t padded = (size + 511) / 512 * 512;

        std::string name;
        if (!longName.empty()) {
            name = longName;
            longName.clear();
        } else {
            name.assign(h.data(), strnlen(h.data(), 100));
            if (std::memcmp(h.data() + 257, "ustar", 5) == 0 && h[345]) {
                name = std::string(h.data() + 345, strnlen(h.data() + 345, 155)) + "/" + name;
            }
        }
        const std::uint64_t mode = tarNumber(h.data() + 100, 8);

        const bool regular = type == '0' || type == '\0' || type == '7';
        const bool meta = type == 'L' || type == 'x';
        if (meta || regular) {
            if (regular) {
                total += size;
                if (total > limits.maxTotalBytes) { error = "archive is larger than allowed"; return false; }
            }
            std::string data(static_cast<size_t>(size), '\0');
            if (!readExact(gz, data.data(), data.size())) { error = "truncated archive"; return false; }
            std::string skip(static_cast<size_t>(padded - size), '\0');
            if (!skip.empty() && !readExact(gz, skip.data(), skip.size())) { error = "truncated archive"; return false; }
            if (type == 'L') {
                longName.assign(data.c_str());
                continue;
            }
            if (type == 'x') { // pax header: only the path record matters here
                std::istringstream rec(data);
                std::string line;
                while (std::getline(rec, line)) {
                    const auto sp = line.find(' ');
                    if (sp != std::string::npos && line.compare(sp + 1, 5, "path=") == 0) longName = line.substr(sp + 6);
                }
                continue;
            }
            const std::string rel = sanitizeArchivePath(name, strip);
            if (rel.empty()) {
                if (sanitizeArchivePath(name, 0).empty()) { error = "unsafe path in archive: " + name; return false; }
                continue;
            }
            if (!writeFile(dest, rel, data, (mode & 0111) != 0, error)) return false;
            continue;
        }
        // Directories are made on demand; links, devices and anything else are skipped.
        std::string skip(static_cast<size_t>(padded), '\0');
        if (!skip.empty() && !readExact(gz, skip.data(), skip.size())) { error = "truncated archive"; return false; }
        if (type == '5') {
            const std::string rel = sanitizeArchivePath(name, strip);
            if (!rel.empty()) makeDir(dest, rel);
        }
    }
}

} // namespace

std::string sanitizeArchivePath(const std::string& name, int stripComponents) {
    if (name.empty() || name[0] == '/' || name.find('\\') != std::string::npos || name.find('\0') != std::string::npos) {
        return {};
    }
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i <= name.size(); ++i) {
        if (i == name.size() || name[i] == '/') {
            if (cur == "..") return {};
            if (!cur.empty() && cur != ".") parts.push_back(cur);
            cur.clear();
        } else {
            cur += name[i];
        }
    }
    if (parts.size() <= static_cast<size_t>(std::max(0, stripComponents))) return {};
    std::string out;
    for (size_t i = static_cast<size_t>(std::max(0, stripComponents)); i < parts.size(); ++i) {
        if (!out.empty()) out += '/';
        out += parts[i];
    }
    if (out.size() >= 2 && out[1] == ':') return {}; // "C:..." from a Windows archive
    return out;
}

bool extractArchive(const std::string& archivePath, const std::string& destDir, std::string& error,
                    int stripComponents, const ExtractLimits& limits) {
    std::ifstream in(archivePath, std::ios::binary);
    unsigned char magic[4] = {};
    in.read(reinterpret_cast<char*>(magic), 4);
    if (in.gcount() < 2) { error = "archive is empty"; return false; }
    in.close();
    const fs::path dest(destDir);
    if (!fs::is_directory(dest)) { error = "destination folder missing"; return false; }
    if (magic[0] == 'P' && magic[1] == 'K') return extractZip(archivePath, dest, error, stripComponents, limits);
    if (magic[0] == 0x1f && magic[1] == 0x8b) return extractTarGz(archivePath, dest, error, stripComponents, limits);
    error = "unknown archive format";
    return false;
}

} // namespace utau::core
