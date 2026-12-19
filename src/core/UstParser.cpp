// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/UstParser.hpp"
#include "core/PitchCurve.hpp"
#include "core/Encoding.hpp"
#include "core/StringUtils.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace utau::core {

namespace {

bool isNoteSection(const std::string& section) {
    if (section.size() < 2 || section[0] != '#') {
        return false;
    }
    for (size_t i = 1; i < section.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(section[i]))) {
            return false;
        }
    }
    return true;
}

PitchCurveType parseCurveType(const std::string& token) {
    if (token == "s" || token == "S") return PitchCurveType::Linear;
    if (token == "r" || token == "R") return PitchCurveType::R;
    if (token == "j" || token == "J") return PitchCurveType::J;
    return PitchCurveType::S;
}

} // namespace

void parseUstNoteProperty(const std::string& key, const std::string& val,
                          Note& currentNote, UstPendingPitch& pending, double defaultTempo) {
    if (key == "Length") {
        currentNote.lengthTicks = std::max(15, parseIntOr(val, kTicksPerBeat));
    } else if (key == "Lyric") {
        currentNote.lyric = val;
    } else if (key == "NoteNum") {
        currentNote.noteNum = std::clamp(parseIntOr(val, 60), 24, 108);
    } else if (key == "Intensity") {
        currentNote.intensity = std::clamp(parseIntOr(val, 100), 0, 200);
    } else if (key == "Modulation") {
        currentNote.modulation = std::clamp(parseIntOr(val, 0), -200, 200);
    } else if (key == "Velocity") {
        currentNote.velocity = std::clamp(parseIntOr(val, 100), 0, 200);
    } else if (key == "Flags") {
        currentNote.flags = val;
    } else if (key == "STP") {
        currentNote.stpMs = parseDoubleOr(val, 0.0);
    } else if (key == "PreUtterance") {
        if (val.empty()) currentNote.preUtteranceOverrideMs.reset();
        else currentNote.preUtteranceOverrideMs = parseDoubleOr(val, 0.0);
    } else if (key == "VoiceOverlap") {
        if (val.empty()) currentNote.voiceOverlapOverrideMs.reset();
        else currentNote.voiceOverlapOverrideMs = parseDoubleOr(val, 0.0);
    } else if (key == "Tempo") {
        if (val.empty()) currentNote.tempoOverride.reset();
        else currentNote.tempoOverride = parseDoubleOr(val, defaultTempo);
    } else if (key == "PBStart") {
        currentNote.pbStartMs = parseDoubleOr(val, 0.0);
    } else if (key == "PitchBend") {
        currentNote.pitchBend.clear();
        for (const auto& tok : splitCsv(val, ',')) {
            currentNote.pitchBend.push_back(parseDoubleOr(tok, 0.0));
        }
    } else if (key == "PBS") {
        const auto semi = val.find(';');
        const auto comma = val.find(',');
        const auto sep = (semi != std::string::npos) ? semi : comma;
        if (sep != std::string::npos) {
            currentNote.pbsTimeMs = parseDoubleOr(val.substr(0, sep), -40.0);
            currentNote.pbsPitchSemis = parseDoubleOr(val.substr(sep + 1), 0.0) / 10.0;
        } else {
            currentNote.pbsTimeMs = parseDoubleOr(val, -40.0);
        }
    } else if (key == "PBW") {
        pending.pbw.clear();
        for (const auto& tok : splitCsv(val, ',')) {
            pending.pbw.push_back(parseDoubleOr(tok, 40.0));
        }
    } else if (key == "PBY") {
        pending.pby.clear();
        for (const auto& tok : splitCsv(val, ',')) {
            pending.pby.push_back(parseDoubleOr(tok, 0.0));
        }
    } else if (key == "PBM") {
        pending.pbm.clear();
        for (const auto& tok : splitCsv(val, ',')) {
            pending.pbm.push_back(parseCurveType(tok));
        }
    } else if (key == "VBR") {
        const auto parts = splitCsv(val, ',');
        if (parts.size() > 0) currentNote.vibratoLengthPct = parseDoubleOr(parts[0], 0.0);
        if (parts.size() > 1) currentNote.vibratoPeriodMs = parseDoubleOr(parts[1], 180.0);
        if (parts.size() > 2) currentNote.vibratoDepthCents = parseDoubleOr(parts[2], 35.0);
        if (parts.size() > 3) currentNote.vbrFadeInPct = parseDoubleOr(parts[3], 20.0);
        if (parts.size() > 4) currentNote.vbrFadeOutPct = parseDoubleOr(parts[4], 20.0);
        if (parts.size() > 5) currentNote.vbrPhasePct = parseDoubleOr(parts[5], 0.0);
        if (parts.size() > 6) currentNote.vbrPitchOffsetPct = parseDoubleOr(parts[6], 0.0);
    } else if (key == "Envelope") {
        const auto parts = splitCsv(val, ',');
        if (parts.size() > 0) currentNote.envelope.p1 = parseDoubleOr(parts[0], 0.0);
        if (parts.size() > 1) currentNote.envelope.p2 = parseDoubleOr(parts[1], 5.0);
        if (parts.size() > 2) currentNote.envelope.p3 = parseDoubleOr(parts[2], 35.0);
        if (parts.size() > 3) currentNote.envelope.v1 = parseDoubleOr(parts[3], 0.0);
        if (parts.size() > 4) currentNote.envelope.v2 = parseDoubleOr(parts[4], 100.0);
        if (parts.size() > 5) currentNote.envelope.v3 = parseDoubleOr(parts[5], 100.0);
        if (parts.size() > 6) currentNote.envelope.v4 = parseDoubleOr(parts[6], 0.0);
        if (parts.size() > 8) currentNote.envelope.p4 = parseDoubleOr(parts[8], 0.0);
        if (parts.size() > 9) currentNote.envelope.p5 = parseDoubleOr(parts[9], 0.0);
        if (parts.size() > 10) currentNote.envelope.v5 = parseDoubleOr(parts[10], 100.0);
    }
}

void finalizeUstNotePitch(Note& currentNote, UstPendingPitch& pending) {
    const size_t numPts = std::max({pending.pbw.size(), pending.pby.size(), pending.pbm.size()});
    if (numPts > 0) {
        currentNote.pitchPoints.resize(numPts);
        for (size_t i = 0; i < numPts; ++i) {
            currentNote.pitchPoints[i].widthMs = (i < pending.pbw.size()) ? pending.pbw[i] : 40.0;
            currentNote.pitchPoints[i].pitchOffsetSemis = (i < pending.pby.size()) ? (pending.pby[i] / 10.0) : 0.0;
            currentNote.pitchPoints[i].curveType = (i < pending.pbm.size()) ? pending.pbm[i] : PitchCurveType::S;
        }
    }
    pending.pbw.clear();
    pending.pby.clear();
    pending.pbm.clear();
}

Project parseUst(const std::string& rawBytes) {
    const std::string text = toUtf8(rawBytes);
    Project project;
    project.tracks.clear();
    project.tracks.emplace_back();

    enum class SectionType { None, Setting, Note, TrackMeta, Other };
    SectionType currentSection = SectionType::None;
    Note currentNote;
    bool hasPendingNote = false;
    int currentTick = 0;
    int nextId = 1;
    size_t noteTrack = 0;   // track receiving note sections (advanced by [#TRACKEND])
    Track* metaTrack = nullptr; // track addressed by the current [#UTAURT_TRACK] section

    UstPendingPitch pendingPitch;

    auto trackAt = [&](size_t idx) -> Track& {
        while (project.tracks.size() <= idx) {
            Track t;
            t.id = static_cast<int>(project.tracks.size()) + 1;
            t.name = "Layer " + std::to_string(t.id);
            project.tracks.push_back(std::move(t));
        }
        return project.tracks[idx];
    };

    auto flushPendingNote = [&]() {
        if (!hasPendingNote) return;
        finalizeUstNotePitch(currentNote, pendingPitch);

        currentNote.id = nextId++;
        currentNote.startTick = currentTick;
        currentTick += currentNote.lengthTicks;
        if (currentNote.lyric != "R" && currentNote.lyric != "r") {
            trackAt(noteTrack).notes.push_back(currentNote);
        }
        hasPendingNote = false;
    };

    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        line = trim(std::move(line));
        if (line.empty()) continue;

        if (line.front() == '[' && line.back() == ']') {
            flushPendingNote();
            const std::string sec = line.substr(1, line.size() - 2);
            metaTrack = nullptr;
            if (sec == "#SETTING") {
                currentSection = SectionType::Setting;
            } else if (isNoteSection(sec)) {
                currentSection = SectionType::Note;
                currentNote = Note{};
                hasPendingNote = true;
            } else if (sec == "#TRACKEND") {
                currentSection = SectionType::Other;
                ++noteTrack;
                currentTick = 0;
            } else if (sec == "#UTAURT_TRACK") {
                currentSection = SectionType::TrackMeta;
            } else {
                currentSection = SectionType::Other;
            }
            continue;
        }

        const auto eqPos = line.find('=');
        if (eqPos == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eqPos));
        const std::string val = trim(line.substr(eqPos + 1));

        if (currentSection == SectionType::Setting) {
            if (key == "Tempo") {
                project.tempo = parseDoubleOr(val, 120.0);
            } else if (key == "ProjectName") {
                project.name = val;
            } else if (key == "VoiceDir") {
                project.voiceDir = val;
            } else if (key == "Flags") {
                project.globalFlags = val;
            } else if (key == "Mode2") {
                project.mode2 = (val == "True" || val == "true" || val == "1");
            } else if (key == "UtauRtActiveTrack") {
                project.activeTrackIndex = std::max(0, parseIntOr(val, 0));
            }
        } else if (currentSection == SectionType::Note && hasPendingNote) {
            parseUstNoteProperty(key, val, currentNote, pendingPitch, project.tempo);
        } else if (currentSection == SectionType::TrackMeta) {
            if (key == "Index") {
                metaTrack = &trackAt(static_cast<size_t>(std::clamp(parseIntOr(val, 0), 0, 255)));
                continue;
            }
            if (!metaTrack) continue;
            if (key == "Name") metaTrack->name = val;
            else if (key == "Flags") metaTrack->globalFlags = val;
            else if (key == "Volume") metaTrack->volume = std::clamp(parseDoubleOr(val, 1.0), 0.0, 2.0);
            else if (key == "Pan") metaTrack->pan = std::clamp(parseDoubleOr(val, 0.0), -1.0, 1.0);
            else if (key == "Color") metaTrack->color = val;
            else if (key == "Opacity") metaTrack->opacity = std::clamp(parseDoubleOr(val, 1.0), 0.1, 1.0);
            else if (key == "Muted") metaTrack->muted = (val == "True" || val == "1");
            else if (key == "Solo") metaTrack->solo = (val == "True" || val == "1");
            else if (key == "Visible") metaTrack->visible = !(val == "False" || val == "0");
        }
    }

    flushPendingNote();
    for (Track& t : project.tracks) snapMode2Starts(t.notes, project.tempo);

    // Tracks are only created when a note or [#UTAURT_TRACK] section references them,
    // so the trailing [#TRACKEND] of a classic file never adds an empty layer.
    project.normalizeTracks();
    return project;
}

Project loadUstFile(const std::string& filePath) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file) {
        return {};
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return parseUst(buffer.str());
}

} // namespace utau::core
