// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/UstxParser.hpp"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <system_error>

namespace utau::core {
namespace {

/// YAML strings may span lines; a .ust field cannot, and the project could then not be saved.
std::string singleLine(std::string text) {
    for (char& c : text) {
        if (c == '\r' || c == '\n' || c == '\0') c = ' ';
    }
    return text;
}


// A project file can come from someone else: refuse anything implausibly large before parsing.
constexpr std::uintmax_t kMaxUstxBytes = 32ull * 1024 * 1024;
constexpr int kMaxNotesPerPart = 200000;

template <class T>
T readOr(const YAML::Node& node, const char* key, T fallback) {
    if (!node || !node.IsMap()) return fallback;
    const YAML::Node v = node[key];
    if (!v || v.IsNull()) return fallback;
    try {
        return v.as<T>();
    } catch (const YAML::Exception&) {
        return fallback;
    }
}

// OpenUtau writes snake_case keys (track_no, vol_link); some older files use camelCase.
template <class T>
T readKey(const YAML::Node& node, const char* snake, const char* camel, T fallback) {
    if (node && node.IsMap() && node[snake]) return readOr<T>(node, snake, fallback);
    return readOr<T>(node, camel, fallback);
}

PitchCurveType curveTypeFromShape(const std::string& shape) {
    // Same mapping OpenUtau uses when it writes PBM to a .ust (o->r, l->s, i->j, io->"").
    if (shape == "o") return PitchCurveType::R;
    if (shape == "l") return PitchCurveType::Linear;
    if (shape == "i") return PitchCurveType::J;
    return PitchCurveType::S;
}

// OpenUtau pitch points are UST Mode2 points: x in ms from the note start, y in 10-cent units,
// each shape describing the segment that starts at its point. `snapFromSemis` is the first
// point's pitch when OpenUtau's snap_first rule applies (it recomputes that point on load).
void readPitch(const YAML::Node& pitch, Note& note, std::optional<double> snapFromSemis) {
    if (!pitch || !pitch.IsMap()) return;
    const YAML::Node data = pitch["data"];
    if (!data || !data.IsSequence() || data.size() < 2) return; // OpenUtau writes no PBS then
    struct Pt { double x, y; std::string shape; };
    std::vector<Pt> pts;
    pts.reserve(data.size());
    for (const auto& p : data) {
        pts.push_back({std::clamp(readOr<double>(p, "x", 0.0), -10000.0, 10000.0),
                       std::clamp(readOr<double>(p, "y", 0.0), -1200.0, 1200.0),
                       readOr<std::string>(p, "shape", "io")});
    }
    if (readKey<bool>(pitch, "snap_first", "snapFirst", true)) {
        pts[0].y = snapFromSemis.value_or(0.0) * 10.0;
    }
    note.pbsTimeMs = pts[0].x;
    note.pbsPitchSemis = pts[0].y / 10.0;
    note.pitchPoints.clear();
    for (size_t j = 0; j + 1 < pts.size(); ++j) {
        PitchControlPoint cp;
        cp.widthMs = std::max(0.0, pts[j + 1].x - pts[j].x);
        cp.pitchOffsetSemis = pts[j + 1].y / 10.0;
        cp.curveType = curveTypeFromShape(pts[j].shape);
        note.pitchPoints.push_back(cp);
    }
}

void readVibrato(const YAML::Node& vib, Note& note) {
    if (!vib || !vib.IsMap()) return;
    // OpenUtau limits, applied here so the rest of the app sees values inside its own ranges.
    note.vibratoLengthPct = std::clamp(readOr<double>(vib, "length", 0.0), 0.0, 100.0);
    note.vibratoPeriodMs = std::clamp(readOr<double>(vib, "period", 180.0), 50.0, 1000.0);
    note.vibratoDepthCents = std::clamp(readOr<double>(vib, "depth", 35.0), 0.0, 300.0);
    note.vbrFadeInPct = std::clamp(readOr<double>(vib, "in", 20.0), 0.0, 100.0);
    note.vbrFadeOutPct = std::clamp(readOr<double>(vib, "out", 20.0), 0.0, 100.0);
    note.vbrPhasePct = std::clamp(readOr<double>(vib, "shift", 0.0), 0.0, 100.0);
    note.vbrPitchOffsetPct = std::clamp(readOr<double>(vib, "drift", 0.0), -100.0, 100.0);
    note.vibratoVolLinkPct = std::clamp(readKey<double>(vib, "vol_link", "volLink", 0.0), -100.0, 100.0);
}

} // namespace

bool loadUstxFile(const std::string& filePath, UstxImportResult& out, std::string& error) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(filePath, ec);
    if (ec) {
        error = "Could not read the file.";
        return false;
    }
    if (size > kMaxUstxBytes) {
        error = "The .ustx file is too large to import.";
        return false;
    }

    YAML::Node root;
    try {
        root = YAML::LoadFile(filePath);
    } catch (const YAML::Exception& e) {
        error = std::string("Not a valid .ustx file: ") + e.what();
        return false;
    }
    if (!root || !root.IsMap()) {
        error = "Not a valid .ustx file.";
        return false;
    }

    Project& project = out.project;
    project = Project{};
    project.name = singleLine(readOr<std::string>(root, "name", "Untitled"));
    project.tracks.clear();

    // Tempo: the first tempo marker sets the project tempo; later markers are not imported.
    const YAML::Node tempos = root["tempos"];
    if (tempos && tempos.IsSequence() && tempos.size() > 0) {
        project.tempo = std::clamp(readOr<double>(tempos[0], "bpm", 120.0), 20.0, 400.0);
        if (tempos.size() > 1) out.warnings.push_back("Tempo changes are not imported; only the first tempo is used.");
    } else {
        project.tempo = std::clamp(readOr<double>(root, "bpm", 120.0), 20.0, 400.0);
    }

    // Tracks: names only. Singer and phonemizer are not mapped to a voicebank folder.
    const YAML::Node tracks = root["tracks"];
    if (tracks && tracks.IsSequence()) {
        int id = 1;
        for (const auto& t : tracks) {
            Track track;
            track.id = id++;
            track.name = singleLine(readKey<std::string>(t, "track_name", "trackName", "Track " + std::to_string(track.id)));
            project.tracks.push_back(std::move(track));
        }
    }
    if (project.tracks.empty()) project.tracks.emplace_back();
    if (tracks && tracks.IsSequence() && tracks.size() > 0) {
        out.warnings.push_back("Singer is not imported: choose the voicebank folder in the app.");
    }

    // Parts: each note's position is relative to its part, so the absolute tick is the sum.
    int nextNoteId = 1;
    const YAML::Node parts = root["voice_parts"];
    if (parts && parts.IsSequence()) {
        for (const auto& part : parts) {
            const int partPos = std::max(0, readOr<int>(part, "position", 0));
            const int trackNo = readKey<int>(part, "track_no", "trackNo", 0);
            const size_t trackIndex = (trackNo >= 0 && static_cast<size_t>(trackNo) < project.tracks.size())
                                          ? static_cast<size_t>(trackNo)
                                          : 0;
            const YAML::Node notes = part["notes"];
            if (!notes || !notes.IsSequence()) continue;
            bool tuningSkipped = false;
            // OpenUtau's snap_first: the first pitch point starts at the previous note's pitch
            // when that note ends exactly where this one starts (within the same part).
            int prevEnd = std::numeric_limits<int>::min();
            int prevTone = 0;
            if (static_cast<int>(notes.size()) > kMaxNotesPerPart) {
                error = "A part has too many notes to import.";
                return false;
            }
            for (const auto& n : notes) {
                Note note;
                note.id = nextNoteId++;
                note.startTick = partPos + std::max(0, readOr<int>(n, "position", 0));
                note.lengthTicks = std::max(1, readOr<int>(n, "duration", kTicksPerBeat));
                note.noteNum = std::clamp(readOr<int>(n, "tone", 60), 0, 127);
                note.lyric = singleLine(readOr<std::string>(n, "lyric", "a"));
                if (note.lyric.empty()) note.lyric = "a";
                readVibrato(n["vibrato"], note);
                const int relPos = readOr<int>(n, "position", 0);
                const int relEnd = relPos + readOr<int>(n, "duration", kTicksPerBeat);
                const std::optional<double> snap = (prevEnd == relPos)
                                                       ? std::optional<double>(double(prevTone - note.noteNum))
                                                       : std::optional<double>(0.0);
                readPitch(n["pitch"], note, snap);
                prevEnd = relEnd;
                prevTone = note.noteNum;
                if (readOr<int>(n, "tuning", 0) != 0) tuningSkipped = true;
                project.tracks[trackIndex].notes.push_back(std::move(note));
            }
            if (tuningSkipped) {
                out.warnings.push_back("Per-note tuning (cents) is not imported.");
            }
            if (part["curves"] && part["curves"].IsSequence() && part["curves"].size() > 0) {
                out.warnings.push_back("Expression curves (volume, velocity, etc.) are not imported.");
            }
        }
    }

    // Each part reports the same kinds of loss: list every warning once.
    std::vector<std::string> unique;
    for (auto& w : out.warnings) {
        if (std::find(unique.begin(), unique.end(), w) == unique.end()) unique.push_back(std::move(w));
    }
    out.warnings = std::move(unique);

    for (auto& track : project.tracks) {
        std::sort(track.notes.begin(), track.notes.end(),
                  [](const Note& a, const Note& b) { return a.startTick < b.startTick; });
    }
    project.normalizeTracks();
    return true;
}

} // namespace utau::core
