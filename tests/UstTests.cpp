// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/AtomicFile.hpp"
#include "core/UstParser.hpp"
#include "core/UstWriter.hpp"

#include <cstdlib>
#include <filesystem>
#include <sys/stat.h>
#include <iostream>
#include <stdexcept>
#include <unistd.h> // mkdtemp on macOS

namespace {
namespace fs = std::filesystem;
using namespace utau::core;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void legacyProperties() {
    const auto project = parseUst(
        "[#SETTING]\r\nTempo=123.456789\r\nFlags=g3\r\nMode2=True\r\n"
        "[#0000]\r\nLyric=R\r\nLength=7\r\n"
        "[#0001]\r\nLength=12\r\nLyric=\x82\xa0\r\nNoteNum=60\r\nModuration=42\r\n"
        "Envelope=0,12,27,0,69,82,0\r\nVoiceOverlap=0\r\nPreUtterance=\r\n"
        "[#0002]\r\nLyric=i\r\nNoteNum=67\r\nPBS=-34\r\nPBW=29.25,34.75\r\n"
        "PBY=-12.5,,\r\nPBM=r,j,\r\nFlags=B25\r\n"
        "Envelope=0,5,35,0,70,75,0,%,10,20,34\r\n[#TRACKEND]\r\n");
    const auto& notes = project.activeTrack().notes;
    check(notes.size() == 2 && notes[0].lyric == "あ", "CP932 and rest parsing");
    check(notes[0].startTick == 7 && notes[1].startTick == 19, "sub-grid note/rest timing");
    check(notes[0].modulation == 42 && notes[0].envelope.v5 == 69, "legacy modulation or envelope");
    check(!notes[0].preUtteranceOverrideMs && notes[0].voiceOverlapOverrideMs == 0, "automatic vs zero");
    check(project.globalFlags == "g3" && notes[1].flags == "B25", "flag scopes");
    check(notes[1].pitchPoints.size() == 2 && notes[1].pbsPitchSemis == -7, "extra portamento segments");
    check(notes[1].pitchPoints[0] == PitchControlPoint{29.25, -1.25, PitchCurveType::R}, "Mode2 units");
    check(notes[1].envelope.p5 == 20 && notes[1].envelope.v5 == 34, "five-point envelope");
    check(parseUst(serializeUst(project)) == project, "classic save/reopen");
    const auto mode1 = parseUst("[#0000]\nPBType=5\nPitches=1.5,,3\nPBStart=-8.4577\n");
    check(!mode1.mode2 && mode1.activeTrack().notes.front().pitchBend == std::vector<double>{1.5, 0, 3},
          "Mode1 blank samples and missing Mode2 setting");
    check(mode1 == parseUst(serializeUst(mode1)), "Mode1 precision");
}

void rtProperties() {
    Project project;
    project.name = "Canção";
    project.tracks.emplace_back();
    project.activeTrackIndex = 1;
    auto& layer = project.activeTrack();
    layer.id = 2;
    layer.globalFlags = "P86";
    layer.pan = -0.87654;
    layer.solo = true;
    Note first;
    first.id = 1;
    first.intensityCurve = {{-10.5, 0}, {14.375, 173.44567}};
    first.modulationCurve = {{12.125, 63.456}};
    first.portamentoMs = 112.5;
    first.vibratoVolLinkPct = -34.23;
    first.vibratoLengthPct = 56.789;
    first.vibratoPeriodMs = 181.818182;
    first.preUtteranceOverrideMs = 83.456;
    first.voiceOverlapOverrideMs = -10.75;
    first.stpMs = 23.5678;
    Note second;
    second.id = 2;
    second.startTick = 470;
    second.noteNum = 64;
    second.pitchPoints = {{26.5, 0.25, PitchCurveType::Linear}, {12, 0, PitchCurveType::S}};
    second.pbsPitchSemis = 0; // deliberately unlinked
    layer.notes = {second, first};
    const auto text = serializeUst(project);
    check(layer.notes.front().id == 2, "serialization reordered the live project");
    check(text.find("Charset=UTF-8") != std::string::npos, "charset declaration");
    layer.notes = {first, second};
    check(parseUst(text) == project, "overlap, vibrato, portamento, automation or layer metadata lost");
    const auto ust2 = parseUst("[#0000]\nLength=480\nDelta=20\nDuration=390\n"
                               "[#0001]\nLength=480\nDelta=425\nDuration=300\n");
    const auto& notes = ust2.activeTrack().notes;
    check(notes.size() == 2 && notes[1].startTick == 445 && notes[1].lengthTicks == 300, "UST 2.0 Delta");
}

void diskSafety() {
    auto name = (fs::temp_directory_path() / "ust-tests-XXXXXX").string();
    check(::mkdtemp(name.data()) != nullptr, "temporary folder");
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{name};
    const fs::path file = cleanup.dir / "one.ust";
    Project original;
    original.name = "Original";
    check(saveUstFile(file.string(), original), "initial save");
    // A private temporary file must not make new projects unreadable to others.
    const mode_t mask = ::umask(022);
    const fs::path fresh = cleanup.dir / "fresh.ust";
    const bool saved = saveUstFile(fresh.string(), original);
    ::umask(mask);
    check(saved && (fs::status(fresh).permissions() & fs::perms::all) == fs::perms(0644), "new file permissions");
    auto invalid = original;
    invalid.name = "split\n[#0000]";
    check(!saveUstFile(file.string(), invalid) && loadUstFile(file.string()) == original,
          "invalid text must not replace the existing project");
    check(!writeFileAtomically(name, "invalid"), "directory must not be replaced");
    auto out = original;
    bool embedded = false;
    check(loadUstFile(file.string(), out, embedded) && embedded, "stale sidecar must stay disabled");
    const fs::path link = cleanup.dir / "link.ust";
    fs::create_symlink(file.filename(), link);
    check(writeFileAtomically(link.string(), "[#0000]\nLyric=a\n") && fs::is_symlink(link), "symlink lost");
    check(loadUstFile(file.string(), out, embedded) && !embedded, "legacy sidecar fallback");
    for (auto text : {"other format", "[#0000]\nLength=2147483647\n", "[#UTAURT_TRACK]\nIndex=256\n"}) {
        out = original;
        check(writeFileAtomically(file.string(), text) && !loadUstFile(file.string(), out, embedded)
              && out == original, "invalid load replaced the open project");
    }
    const auto bad = parseUst("[#SETTING]\nTempo=inf\n[#0000]\nSTP=nan\nVBR=1e99,inf\n");
    check(bad.tempo == 120 && bad.activeTrack().notes.front().stpMs == 0 &&
          bad.activeTrack().notes.front().vibratoLengthPct == 0, "non-finite input reached note timing");
}
} // namespace

int main() {
    try {
        legacyProperties();
        rtProperties();
        diskSafety();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
