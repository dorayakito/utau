// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/UstParser.hpp"
#include "core/PitchCurve.hpp"
#include "core/Encoding.hpp"
#include "core/StringUtils.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string_view>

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

// Non-finite values and absurd exponents must not reach pitch or sample-index arithmetic.
double number(std::string_view field, double fallback) {
    if (field.empty()) return fallback;
    double value = 0.0;
    const auto result = std::from_chars(field.data(), field.data() + field.size(), value);
    return result.ec == std::errc{} && std::isfinite(value) && std::abs(value) <= 1e6 ? value : fallback;
}

double bpm(std::string_view field, double fallback) {
    const double value = number(field, fallback);
    return value > 0 && value <= 1000 ? value : fallback;
}

// Preserve blank fields (PBY/PBM) without allocating a string for each point.
template<class Fn>
void readCsv(std::string_view text, Fn consume) {
    if (text.empty()) return;
    while (true) {
        const auto sep = text.find(',');
        auto field = text.substr(0, sep);
        while (!field.empty() && std::isspace(static_cast<unsigned char>(field.front()))) field.remove_prefix(1);
        while (!field.empty() && std::isspace(static_cast<unsigned char>(field.back()))) field.remove_suffix(1);
        consume(field);
        if (sep == std::string_view::npos) return;
        text.remove_prefix(sep + 1);
    }
}

void readCurve(const std::string& text, std::vector<ValuePoint>& curve) {
    curve.clear();
    std::optional<double> time;
    readCsv(text, [&](std::string_view field) {
        if (!time) {
            time = number(field, 0.0);
        } else {
            if (curve.empty() || *time >= curve.back().offsetMs) {
                curve.push_back({*time, std::clamp(number(field, 100), 0.0, 200.0)});
            }
            time.reset();
        }
    });
}

PitchCurveType parseCurveType(std::string_view token) {
    if (token == "s" || token == "S") return PitchCurveType::Linear;
    if (token == "r" || token == "R") return PitchCurveType::R;
    if (token == "j" || token == "J") return PitchCurveType::J;
    return PitchCurveType::S;
}

} // namespace

void parseUstNoteProperty(const std::string& key, const std::string& val,
                          Note& currentNote, UstPendingPitch& pending, double defaultTempo) {
    if (key == "Length") {
        currentNote.lengthTicks = std::max(1, parseIntOr(val, kTicksPerBeat));
    } else if (key == "Lyric") {
        currentNote.lyric = val;
    } else if (key == "NoteNum") {
        currentNote.noteNum = std::clamp(parseIntOr(val, 60), 0, 127);
    } else if (key == "Intensity") {
        currentNote.intensity = std::clamp(parseIntOr(val, 100), 0, 200);
    } else if (key == "Modulation" || key == "Moduration") {
        currentNote.modulation = std::clamp(parseIntOr(val, 0), -200, 200);
    } else if (key == "Velocity") {
        currentNote.velocity = std::clamp(parseIntOr(val, 100), 0, 200);
    } else if (key == "Flags") {
        currentNote.flags = val;
    } else if (key == "STP") {
        currentNote.stpMs = number(val, 0.0);
    } else if (key == "PreUtterance") {
        if (val.empty()) currentNote.preUtteranceOverrideMs.reset();
        else currentNote.preUtteranceOverrideMs = number(val, 0.0);
    } else if (key == "VoiceOverlap") {
        if (val.empty()) currentNote.voiceOverlapOverrideMs.reset();
        else currentNote.voiceOverlapOverrideMs = number(val, 0.0);
    } else if (key == "Tempo") {
        if (val.empty()) currentNote.tempoOverride.reset();
        else currentNote.tempoOverride = bpm(val, defaultTempo);
    } else if (key == "PBStart") {
        currentNote.pbStartMs = number(val, 0.0);
    } else if (key == "PitchBend" || key == "Pitches") {
        currentNote.pitchBend.clear();
        readCsv(val, [&](auto field) { currentNote.pitchBend.push_back(number(field, 0.0)); });
    } else if (key == "PBS") {
        const auto sep = val.find_first_of(";,");
        currentNote.pbsTimeMs = number(val.substr(0, sep), -40.0);
        currentNote.pbsPitchSemis = sep == std::string::npos ? 0.0 : number(val.substr(sep + 1), 0.0) / 10.0;
    } else if (key == "PBW") {
        pending.pbw.clear();
        readCsv(val, [&](auto field) { pending.pbw.push_back(std::max(0.0, number(field, 0.0))); });
    } else if (key == "PBY") {
        pending.pby.clear();
        readCsv(val, [&](auto field) { pending.pby.push_back(number(field, 0.0)); });
    } else if (key == "PBM") {
        pending.pbm.clear();
        readCsv(val, [&](auto field) { pending.pbm.push_back(parseCurveType(field)); });
    } else if (key == "UtauRtPortamento") {
        currentNote.portamentoMs = std::clamp(number(val, 80.0), 0.0, 500.0);
    } else if (key == "UtauRtVolLink") {
        currentNote.vibratoVolLinkPct = std::clamp(number(val, 0.0), -100.0, 100.0);
    } else if (key == "UtauRtIntensityCurve") {
        readCurve(val, currentNote.intensityCurve);
    } else if (key == "UtauRtModulationCurve") {
        readCurve(val, currentNote.modulationCurve);
    } else if (key == "VBR") {
        double* const fields[] = {&currentNote.vibratoLengthPct, &currentNote.vibratoPeriodMs,
                                  &currentNote.vibratoDepthCents, &currentNote.vbrFadeInPct,
                                  &currentNote.vbrFadeOutPct, &currentNote.vbrPhasePct,
                                  &currentNote.vbrPitchOffsetPct};
        size_t i = 0;
        readCsv(val, [&](auto field) {
            if (i < std::size(fields)) {
                auto& v = *fields[i++];
                v = number(field, v);
            }
        });
    } else if (key == "Envelope") {
        auto& e = currentNote.envelope;
        e = Envelope{};
        double* const fields[] = {&e.p1, &e.p2, &e.p3, &e.v1, &e.v2, &e.v3, &e.v4, nullptr, &e.p4, &e.p5, &e.v5};
        size_t i = 0;
        readCsv(val, [&](auto field) {
            if (i < std::size(fields) && fields[i]) {
                auto& v = *fields[i];
                v = number(field, i == 10 ? e.v2 : v);
            }
            ++i;
        });
        if (i < 11) e.v5 = e.v2; // Four-point envelope: no hidden jump at the end of p2.
    }
}

void finalizeUstNotePitch(Note& currentNote, UstPendingPitch& pending) {
    // PBW defines the segments. Extra separators in PBY/PBM are not additional glides.
    // A plugin may edit just the heights or shapes of an existing curve.
    if (!pending.pbw.empty()) currentNote.pitchPoints.resize(pending.pbw.size());
    for (size_t i = 0; i < currentNote.pitchPoints.size(); ++i) {
        auto& point = currentNote.pitchPoints[i];
        if (i < pending.pbw.size()) point.widthMs = pending.pbw[i];
        if (i < pending.pby.size()) point.pitchOffsetSemis = pending.pby[i] / 10.0;
        if (i < pending.pbm.size()) point.curveType = pending.pbm[i];
    }
    pending.pbw.clear();
    pending.pby.clear();
    pending.pbm.clear();
}

namespace {

bool parseProject(const std::string& rawBytes, Project& out, bool& embeddedCurves) {
    if (rawBytes.size() > kMaxUstBytes) return false;
    Project project;
    bool embedded = false;
    bool recognized = false;
    bool explicitMode = false;
    bool hasBends = false;
    bool hasPoints = false;

    enum class SectionType { None, Setting, Note, TrackMeta, Other };
    SectionType currentSection = SectionType::None;
    Note currentNote;
    bool hasPendingNote = false;
    int currentTick = 0;
    int previousStart = 0;
    int delta = -1, duration = -1;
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
        if (!hasPendingNote) return true;
        if (nextId > kMaxUstSections || noteTrack >= kMaxUstTracks) return false;
        finalizeUstNotePitch(currentNote, pendingPitch);

        currentNote.id = nextId++;
        // UST 2.0 uses onset-to-onset Delta and sounding Duration. A classic
        // section only has Length, so it continues at the previous note's end.
        if (delta >= 0 && duration > 0) {
            if (delta > kMaxUstTick - previousStart) return false;
            currentTick = previousStart + delta;
            currentNote.lengthTicks = duration;
        }
        if (currentNote.lengthTicks > kMaxUstTick - currentTick) return false;
        currentNote.startTick = currentTick;
        previousStart = currentTick;
        currentTick += currentNote.lengthTicks;
        if (currentNote.lyric != "R" && currentNote.lyric != "r") {
            hasBends |= !currentNote.pitchBend.empty();
            hasPoints |= !currentNote.pitchPoints.empty();
            trackAt(noteTrack).notes.push_back(std::move(currentNote));
        }
        hasPendingNote = false;
        return true;
    };

    std::istringstream stream(toUtf8(rawBytes));
    std::string line;
    while (std::getline(stream, line)) {
        line = trim(std::move(line));
        if (line.empty()) continue;

        if (line.front() == '[' && line.back() == ']') {
            if (!flushPendingNote()) return false;
            const std::string sec = line.substr(1, line.size() - 2);
            metaTrack = nullptr;
            if (sec == "#SETTING") {
                recognized = true;
                currentSection = SectionType::Setting;
            } else if (isNoteSection(sec)) {
                recognized = true;
                currentSection = SectionType::Note;
                currentNote = Note{};
                delta = duration = -1;
                hasPendingNote = true;
            } else if (sec == "#TRACKEND") {
                currentSection = SectionType::Other;
                ++noteTrack;
                currentTick = previousStart = 0;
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
                project.tempo = bpm(val, 120.0);
            } else if (key == "ProjectName") {
                project.name = val;
            } else if (key == "VoiceDir") {
                project.voiceDir = val;
            } else if (key == "Flags") {
                project.globalFlags = val;
            } else if (key == "Mode2") {
                explicitMode = true;
                project.mode2 = (val == "True" || val == "true" || val == "1");
            } else if (key == "UtauRtVersion") {
                embedded = val == "1";
            } else if (key == "UtauRtActiveTrack") {
                project.activeTrackIndex = std::max(0, parseIntOr(val, 0));
            }
        } else if (currentSection == SectionType::Note && hasPendingNote) {
            if (key == "Delta") delta = parseIntOr(val, -1);
            else if (key == "Duration") duration = parseIntOr(val, -1);
            else parseUstNoteProperty(key, val, currentNote, pendingPitch, project.tempo);
        } else if (currentSection == SectionType::TrackMeta) {
            if (key == "Index") {
                const auto idx = static_cast<size_t>(parseIntOr(val, -1));
                if (idx >= kMaxUstTracks) return false;
                metaTrack = &trackAt(idx);
                continue;
            }
            if (!metaTrack) continue;
            if (key == "Name") metaTrack->name = val;
            else if (key == "Flags") metaTrack->globalFlags = val;
            else if (key == "Volume") metaTrack->volume = std::clamp(number(val, 1.0), 0.0, 2.0);
            else if (key == "Pan") metaTrack->pan = std::clamp(number(val, 0.0), -1.0, 1.0);
            else if (key == "Color") metaTrack->color = val;
            else if (key == "Opacity") metaTrack->opacity = std::clamp(number(val, 1.0), 0.1, 1.0);
            else if (key == "Muted") metaTrack->muted = (val == "True" || val == "1");
            else if (key == "Solo") metaTrack->solo = (val == "True" || val == "1");
            else if (key == "Visible") metaTrack->visible = !(val == "False" || val == "0");
        }
    }

    if (!recognized || !flushPendingNote()) return false;
    if (!explicitMode && hasBends && !hasPoints) project.mode2 = false;
    if (!embedded) {
        for (Track& t : project.tracks) snapMode2Starts(t.notes, project.tempo);
    }

    // Tracks are only created when a note or [#UTAURT_TRACK] section references them,
    // so the trailing [#TRACKEND] of a classic file never adds an empty layer.
    project.normalizeTracks();
    out = std::move(project);
    embeddedCurves = embedded;
    return true;
}

} // namespace

Project parseUst(const std::string& rawBytes) {
    Project project;
    bool embedded;
    parseProject(rawBytes, project, embedded);
    return project;
}

bool loadUstFile(const std::string& filePath, Project& out, bool& embeddedCurves) {
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > static_cast<std::streamoff>(kMaxUstBytes)) return false;
    std::string bytes(static_cast<size_t>(length), '\0');
    file.seekg(0);
    if (!file.read(bytes.data(), length)) return false;
    return parseProject(bytes, out, embeddedCurves);
}

Project loadUstFile(const std::string& filePath) {
    Project project;
    bool embedded;
    loadUstFile(filePath, project, embedded);
    return project;
}

} // namespace utau::core
