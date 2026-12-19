// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/UtauPitchCodec.hpp"

#include <algorithm>
#include <array>
#include <charconv>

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

    std::string out;
    out.reserve(cents.size() * 2);
    size_t i = 0;
    while (i < cents.size()) {
        const int val = std::clamp(cents[i], -2048, 2047);
        size_t run = 1;
        while (i + run < cents.size() && std::clamp(cents[i + run], -2048, 2047) == val) {
            ++run;
        }
        out += encodePair(val);
        if (run >= 2) {
            // Classic resamplers repeat the pair this many *additional* times.
            out += '#';
            out += std::to_string(run - 1);
            out += '#';
        }
        i += run;
    }
    return out;
}

std::vector<int> decodeUtauPitchBend(const std::string& encoded) {
    std::vector<int> out;
    size_t i = 0;
    constexpr size_t maxPoints = 4 * 1024 * 1024;
    while (i < encoded.size()) {
        if (encoded[i] == '#') {
            const size_t end = encoded.find('#', i + 1);
            if (out.empty() || end == std::string::npos) return {};
            size_t extra = 0;
            const auto result = std::from_chars(encoded.data() + i + 1, encoded.data() + end, extra);
            if (result.ec != std::errc{} || result.ptr != encoded.data() + end || extra > maxPoints - out.size()) return {};
            const int previous = out.back();
            out.insert(out.end(), extra, previous);
            i = end + 1;
        } else {
            if (i + 1 >= encoded.size() || out.size() >= maxPoints ||
                b64Val(encoded[i]) < 0 || b64Val(encoded[i + 1]) < 0) return {};
            out.push_back(decodePair(encoded[i], encoded[i + 1]));
            i += 2;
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
