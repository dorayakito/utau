// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Encoding.hpp"

#include <cerrno>
#include <cstdint>
#include <iconv.h>

namespace utau::core {

namespace {

bool tryIconvToUtf8(const std::string& raw, const char* fromCharset, std::string& out) {
    iconv_t cd = iconv_open("UTF-8", fromCharset);
    if (cd == reinterpret_cast<iconv_t>(-1)) {
        return false;
    }

    std::string result;
    result.resize(raw.size() * 3 + 16);

    char* inPtr = const_cast<char*>(raw.data());
    size_t inLeft = raw.size();
    char* outPtr = result.data();
    size_t outLeft = result.size();

    while (inLeft > 0) {
        size_t res = iconv(cd, &inPtr, &inLeft, &outPtr, &outLeft);
        if (res == static_cast<size_t>(-1)) {
            if (errno == E2BIG) {
                const size_t written = result.size() - outLeft;
                result.resize(result.size() * 2 + 16);
                outPtr = result.data() + written;
                outLeft = result.size() - written;
                continue;
            }
            iconv_close(cd);
            return false;
        }
    }

    iconv_close(cd);
    result.resize(result.size() - outLeft);
    out = std::move(result);
    return true;
}

std::string stripUtf8Bom(std::string s) {
    if (s.size() >= 3 &&
        static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        s.erase(0, 3);
    }
    return s;
}

} // namespace

bool isValidUtf8(const std::string& input) {
    size_t i = 0;
    const size_t n = input.size();
    while (i < n) {
        const auto c = static_cast<unsigned char>(input[i]);
        size_t seqLen = 0;
        uint32_t cp = 0;
        if (c <= 0x7F) {
            i += 1;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            seqLen = 2;
            cp = c & 0x1F;
            if (cp < 0x02) return false; // overlong
        } else if ((c & 0xF0) == 0xE0) {
            seqLen = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            seqLen = 4;
            cp = c & 0x07;
        } else {
            return false;
        }

        if (i + seqLen > n) return false;
        for (size_t j = 1; j < seqLen; ++j) {
            const auto cont = static_cast<unsigned char>(input[i + j]);
            if ((cont & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cont & 0x3F);
        }
        if (seqLen == 3 && cp < 0x800) return false;
        if (seqLen == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        i += seqLen;
    }
    return true;
}

std::string toUtf8(const std::string& raw) {
    if (raw.empty()) {
        return {};
    }

    // Detect UTF-16LE / UTF-16BE BOM (common in Windows character.txt files)
    if (raw.size() >= 2) {
        const auto b0 = static_cast<unsigned char>(raw[0]);
        const auto b1 = static_cast<unsigned char>(raw[1]);
        std::string converted;
        if (b0 == 0xFF && b1 == 0xFE && tryIconvToUtf8(raw.substr(2), "UTF-16LE", converted)) {
            return stripUtf8Bom(std::move(converted));
        }
        if (b0 == 0xFE && b1 == 0xFF && tryIconvToUtf8(raw.substr(2), "UTF-16BE", converted)) {
            return stripUtf8Bom(std::move(converted));
        }
    }

    if (isValidUtf8(raw)) {
        return stripUtf8Bom(raw);
    }

    std::string converted;
    // CP932 handles Windows Shift-JIS extensions common in legacy UTAU voicebanks.
    if (tryIconvToUtf8(raw, "CP932", converted) ||
        tryIconvToUtf8(raw, "SHIFT-JIS", converted)) {
        return stripUtf8Bom(std::move(converted));
    }

    return raw;
}

} // namespace utau::core
