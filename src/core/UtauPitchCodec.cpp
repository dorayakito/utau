// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/UtauPitchCodec.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>

namespace utau::core {

namespace {

constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int b64Val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

std::string encodePair(int cents) {
    const int clamped = std::clamp(cents, -2048, 2047);
    const int u = (clamped < 0) ? (clamped + 4096) : clamped;
    std::string out(2, 'A');
    out[0] = kB64[(u >> 6) & 0x3F];
    out[1] = kB64[u & 0x3F];
    return out;
}

int decodePair(char c0, char c1) {
    const int v0 = b64Val(c0);
    const int v1 = b64Val(c1);
    if (v0 < 0 || v1 < 0) return 0;
    int u = (v0 << 6) | v1;
    if (u >= 2048) u -= 4096;
    return u;
}

} // namespace

std::string encodeUtauPitchBend(const std::vector<int>& cents) {
    if (cents.empty()) return "AA";

    std::ostringstream os;
    size_t i = 0;
    while (i < cents.size()) {
        const int val = std::clamp(cents[i], -2048, 2047);
        size_t run = 1;
        while (i + run < cents.size() && std::clamp(cents[i + run], -2048, 2047) == val) {
            ++run;
        }
        const std::string pair = encodePair(val);
        os << pair;
        if (run >= 2) {
            os << "#" << run << "#";
        }
        i += run;
    }
    return os.str();
}

std::vector<int> decodeUtauPitchBend(const std::string& encoded) {
    std::vector<int> out;
    size_t i = 0;
    int lastVal = 0;
    bool hasLast = false;

    while (i < encoded.size()) {
        if (encoded[i] == '#') {
            const size_t endHash = encoded.find('#', i + 1);
            if (endHash != std::string::npos && hasLast) {
                int count = 0;
                for (size_t k = i + 1; k < endHash; ++k) {
                    if (std::isdigit(static_cast<unsigned char>(encoded[k]))) {
                        count = count * 10 + (encoded[k] - '0');
                    }
                }
                for (int r = 1; r < count; ++r) {
                    out.push_back(lastVal);
                }
                i = endHash + 1;
                continue;
            }
            ++i;
            continue;
        }

        if (i + 1 < encoded.size()) {
            lastVal = decodePair(encoded[i], encoded[i + 1]);
            hasLast = true;
            out.push_back(lastVal);
            i += 2;
        } else {
            break;
        }
    }
    return out;
}

std::string midiToUtauNoteName(int midiNote) {
    static constexpr std::array<const char*, 12> kNames = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int pc = ((midiNote % 12) + 12) % 12;
    const int octave = (midiNote / 12) - 1;
    return std::string(kNames[pc]) + std::to_string(octave);
}

} // namespace utau::core
