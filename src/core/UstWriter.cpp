#include "core/UstWriter.hpp"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace utau::core {

namespace {

const char* curveTypeToToken(PitchCurveType t) {
    switch (t) {
    case PitchCurveType::Linear: return "s";
    case PitchCurveType::R: return "r";
    case PitchCurveType::J: return "j";
    case PitchCurveType::S: return "";
    }
    return "";
}

} // namespace

void writeUstNoteBody(std::ostream& os, const Note& note, bool includeEmptyOverrides) {
    os << "Length=" << note.lengthTicks << "\n";
    os << "Lyric=" << (note.lyric.empty() ? "a" : note.lyric) << "\n";
    os << "NoteNum=" << note.noteNum << "\n";
    os << "Intensity=" << note.intensity << "\n";
    os << "Modulation=" << note.modulation << "\n";
    os << "Velocity=" << note.velocity << "\n";
    if (!note.flags.empty()) {
        os << "Flags=" << note.flags << "\n";
    }
    if (note.stpMs != 0.0) {
        os << "STP=" << note.stpMs << "\n";
    }
    if (note.preUtteranceOverrideMs.has_value()) {
        os << "PreUtterance=" << *note.preUtteranceOverrideMs << "\n";
    } else if (includeEmptyOverrides) {
        os << "PreUtterance=\n";
    }
    if (note.voiceOverlapOverrideMs.has_value()) {
        os << "VoiceOverlap=" << *note.voiceOverlapOverrideMs << "\n";
    } else if (includeEmptyOverrides) {
        os << "VoiceOverlap=\n";
    }
    if (note.tempoOverride.has_value()) {
        os << "Tempo=" << *note.tempoOverride << "\n";
    }

    // Envelope
    os << "Envelope=" << note.envelope.p1 << "," << note.envelope.p2 << "," << note.envelope.p3 << ","
       << note.envelope.v1 << "," << note.envelope.v2 << "," << note.envelope.v3 << "," << note.envelope.v4
       << ",%," << note.envelope.p4 << "," << note.envelope.p5 << "," << note.envelope.v5 << "\n";

    // Mode1 PitchBend
    if (!note.pitchBend.empty()) {
        os << "PBStart=" << note.pbStartMs << "\n";
        os << "PitchBend=";
        for (size_t i = 0; i < note.pitchBend.size(); ++i) {
            if (i > 0) os << ",";
            os << note.pitchBend[i];
        }
        os << "\n";
    }

    // Mode2 Pitch points
    if (!note.pitchPoints.empty()) {
        os << "PBS=" << note.pbsTimeMs << ";" << (note.pbsPitchSemis * 10.0) << "\n";
        os << "PBW=";
        for (size_t i = 0; i < note.pitchPoints.size(); ++i) {
            if (i > 0) os << ",";
            os << note.pitchPoints[i].widthMs;
        }
        os << "\nPBY=";
        for (size_t i = 0; i < note.pitchPoints.size(); ++i) {
            if (i > 0) os << ",";
            os << (note.pitchPoints[i].pitchOffsetSemis * 10.0);
        }
        os << "\nPBM=";
        for (size_t i = 0; i < note.pitchPoints.size(); ++i) {
            if (i > 0) os << ",";
            os << curveTypeToToken(note.pitchPoints[i].curveType);
        }
        os << "\n";
    }

    // Vibrato
    if (note.vibratoLengthPct > 0.0) {
        os << "VBR=" << note.vibratoLengthPct << "," << note.vibratoPeriodMs << ","
           << note.vibratoDepthCents << "," << note.vbrFadeInPct << ","
           << note.vbrFadeOutPct << "," << note.vbrPhasePct << ","
           << note.vbrPitchOffsetPct << ",0\n";
    }
}

std::string serializeUst(const Project& project) {
    std::ostringstream os;
    os << "[#SETTING]\n";
    os << "Tempo=" << std::fixed << std::setprecision(2) << project.tempo << "\n";
    os << "Tracks=1\n";
    os << "ProjectName=" << project.name << "\n";
    if (!project.voiceDir.empty()) {
        os << "VoiceDir=" << project.voiceDir << "\n";
    }
    if (!project.globalFlags.empty()) {
        os << "Flags=" << project.globalFlags << "\n";
    }
    os << "Mode2=" << (project.mode2 ? "True" : "False") << "\n";

    std::vector<Note> sorted = project.notes;
    std::sort(sorted.begin(), sorted.end(), [](const Note& a, const Note& b) {
        return a.startTick < b.startTick;
    });

    int cursorTick = 0;
    int secIdx = 0;
    auto writeSectionHeader = [&os, &secIdx]() {
        os << "[#" << std::setw(4) << std::setfill('0') << secIdx++ << "]\n";
    };

    for (const auto& note : sorted) {
        if (note.startTick > cursorTick) {
            writeSectionHeader();
            os << "Length=" << (note.startTick - cursorTick) << "\n";
            os << "Lyric=R\n";
            os << "NoteNum=60\n";
        }
        writeSectionHeader();
        writeUstNoteBody(os, note, false);

        cursorTick = std::max(cursorTick, note.startTick + note.lengthTicks);
    }

    os << "[#TRACKEND]\n";
    return os.str();
}

bool saveUstFile(const std::string& filePath, const Project& project) {
    std::ofstream file(filePath, std::ios::binary);
    if (!file) return false;
    const std::string text = serializeUst(project);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(file);
}

} // namespace utau::core
