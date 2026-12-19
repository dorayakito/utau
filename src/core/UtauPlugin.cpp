// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/UtauPlugin.hpp"
#include "core/Encoding.hpp"
#include "core/PitchCurve.hpp"
#include "core/StringUtils.hpp"
#include "core/UstParser.hpp"
#include "core/UstWriter.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace utau::core {

namespace {

bool parsePluginTxt(const fs::path& txtPath, UtauPluginInfo& out) {
    std::ifstream file(txtPath, std::ios::binary);
    if (!file) return false;
    std::ostringstream buf;
    buf << file.rdbuf();
    const std::string content = toUtf8(buf.str());
    std::istringstream stream(content);
    std::string line;
    out.pluginDir = txtPath.parent_path().string();
    while (std::getline(stream, line)) {
        line = trim(line);
        if (line.empty()) continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = toLowerAscii(trim(line.substr(0, eq)));
        const std::string val = trim(line.substr(eq + 1));
        if (key == "name") out.name = val;
        else if (key == "execute") out.execute = val;
        else if (key == "ustversion") out.ustVersion = val;
        else if (key == "notes" && toLowerAscii(val) == "all") out.allNotes = true;
    }
    return !out.name.empty() && !out.execute.empty();
}

} // namespace

std::vector<UtauPluginInfo> discoverUtauPlugins(const std::vector<std::string>& searchDirs) {
    std::vector<UtauPluginInfo> plugins;
    std::error_code ec;
    for (const auto& dirStr : searchDirs) {
        if (dirStr.empty()) continue;
        const fs::path dir(dirStr);
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;

        const fs::path direct = dir / "plugin.txt";
        if (fs::is_regular_file(direct, ec)) {
            UtauPluginInfo info;
            if (parsePluginTxt(direct, info)) plugins.push_back(std::move(info));
        }

        for (const auto& sub : fs::directory_iterator(dir, ec)) {
            if (!sub.is_directory(ec)) continue;
            const fs::path txt = sub.path() / "plugin.txt";
            if (fs::is_regular_file(txt, ec)) {
                UtauPluginInfo info;
                if (parsePluginTxt(txt, info)) plugins.push_back(std::move(info));
            }
        }
    }
    std::sort(plugins.begin(), plugins.end(), [](const UtauPluginInfo& a, const UtauPluginInfo& b) {
        return a.name < b.name;
    });
    return plugins;
}

bool writePluginTempUst(const std::string& filePath,
                        const Project& project,
                        const std::vector<Note>& allNotes,
                        const std::vector<size_t>& targetIndices,
                        const std::string& voiceDir,
                        const std::string& cacheDir,
                        const std::string& ustVersion,
                        std::string* errorMsg) {
    if (targetIndices.empty()) {
        if (errorMsg) *errorMsg = "No target notes for plugin.";
        return false;
    }

    std::ostringstream os;
    os << std::fixed << std::setprecision(2);
    os << "[#VERSION]\nUST Version" << (ustVersion.empty() ? "1.2" : ustVersion) << "\n";
    os << "[#SETTING]\n";
    os << "Tempo=" << project.tempo << "\n";
    os << "Tracks=1\n";
    os << "ProjectName=" << project.name << "\n";
    os << "VoiceDir=" << voiceDir << "\n";
    os << "CacheDir=" << cacheDir << "\n";
    os << "Mode2=" << (project.mode2 ? "True" : "False") << "\n";
    os << "Flags=" << project.globalFlags << "\n";

    const size_t firstIdx = targetIndices.front();
    const size_t lastIdx = targetIndices.back();
    if (firstIdx > 0 && firstIdx - 1 < allNotes.size()) {
        os << "[#PREV]\n";
        writeUstNoteBody(os, allNotes[firstIdx - 1], true);
    }
    for (size_t i = 0; i < targetIndices.size(); ++i) {
        const size_t idx = targetIndices[i];
        if (idx >= allNotes.size()) continue;
        os << "[#" << std::setw(4) << std::setfill('0') << i << "]\n" << std::setfill(' ');
        writeUstNoteBody(os, allNotes[idx], true);
    }
    if (lastIdx + 1 < allNotes.size()) {
        os << "[#NEXT]\n";
        writeUstNoteBody(os, allNotes[lastIdx + 1], true);
    }

    const std::string payload = os.str();
    std::ofstream out(filePath, std::ios::binary);
    if (!out) {
        if (errorMsg) *errorMsg = "Could not write plugin temporary UST file.";
        return false;
    }
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    return static_cast<bool>(out);
}

bool applyPluginTempUst(const std::string& filePath,
                        std::vector<Note>& allNotes,
                        const std::vector<size_t>& targetIndices,
                        std::string* errorMsg,
                        double tempo) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file) {
        if (errorMsg) *errorMsg = "Could not read plugin output UST file.";
        return false;
    }
    std::ostringstream buf;
    buf << file.rdbuf();
    const std::string text = toUtf8(buf.str());

    enum class SecType { Ignore, Note, Insert };
    struct ParsedEntry {
        SecType type = SecType::Ignore;
        bool deleted = false;
        int origTargetSlot = -1;
        Note note;
    };

    std::vector<ParsedEntry> entries;
    ParsedEntry cur;
    UstPendingPitch pendingPitch;
    bool inEntry = false;

    auto flushEntry = [&]() {
        if (inEntry && cur.type != SecType::Ignore) {
            finalizeUstNotePitch(cur.note, pendingPitch);
            entries.push_back(cur);
        }
        cur = ParsedEntry{};
        pendingPitch = UstPendingPitch{};
        inEntry = false;
    };

    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            const std::string sec = line.substr(1, line.size() - 2);
            if (sec == "#DELETE") {
                if (inEntry && cur.type == SecType::Note) {
                    cur.deleted = true;
                }
                continue;
            }
            flushEntry();
            if (sec == "#VERSION" || sec == "#SETTING" || sec == "#PREV" || sec == "#NEXT" || sec == "#TRACKEND") {
                cur.type = SecType::Ignore;
            } else if (sec == "#INSERT") {
                cur.type = SecType::Insert;
                cur.note.lyric = "a";
                cur.note.lengthTicks = 480;
                cur.note.noteNum = 60;
                inEntry = true;
            } else if (sec.size() >= 2 && sec[0] == '#') {
                const int slot = parseIntOr(sec.substr(1), -1);
                if (slot >= 0 && static_cast<size_t>(slot) < targetIndices.size()) {
                    cur.type = SecType::Note;
                    cur.origTargetSlot = slot;
                    cur.note = allNotes[targetIndices[static_cast<size_t>(slot)]];
                    inEntry = true;
                }
            }
            continue;
        }
        if (!inEntry || cur.type == SecType::Ignore) continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        parseUstNoteProperty(trim(line.substr(0, eq)), trim(line.substr(eq + 1)), cur.note, pendingPitch);
    }
    flushEntry();

    if (entries.empty() || targetIndices.empty()) {
        return true;
    }

    int nextId = 1;
    for (const auto& n : allNotes) {
        nextId = std::max(nextId, n.id + 1);
    }

    const size_t firstIdx = targetIndices.front();
    const size_t lastIdx = targetIndices.back();
    const int blockStartTick = allNotes[firstIdx].startTick;

    std::vector<Note> replacement;
    int cursorTick = blockStartTick;
    for (auto& e : entries) {
        if (e.deleted) continue;
        if (e.type == SecType::Insert) {
            e.note.id = nextId++;
        }
        e.note.startTick = cursorTick;
        cursorTick += std::max(15, e.note.lengthTicks);
        replacement.push_back(std::move(e.note));
    }

    const int oldBlockEndTick = allNotes[lastIdx].startTick + allNotes[lastIdx].lengthTicks;
    const int deltaTicks = cursorTick - oldBlockEndTick;

    std::vector<Note> merged;
    merged.reserve(allNotes.size() + replacement.size());
    for (size_t i = 0; i < firstIdx; ++i) {
        merged.push_back(allNotes[i]);
    }
    const size_t replacedCount = replacement.size();
    for (auto& r : replacement) {
        merged.push_back(std::move(r));
    }
    for (size_t i = lastIdx + 1; i < allNotes.size(); ++i) {
        Note tail = allNotes[i];
        tail.startTick = std::max(0, tail.startTick + deltaTicks);
        merged.push_back(std::move(tail));
    }

    snapMode2Starts(merged, tempo, firstIdx, replacedCount);
    allNotes = std::move(merged);
    return true;
}

bool executeUtauPlugin(const UtauPluginInfo& plugin,
                       const std::string& tempUstPath,
                       std::string* errorMsg) {
    fs::path exePath(plugin.execute);
    if (exePath.is_relative()) {
        exePath = fs::path(plugin.pluginDir) / exePath;
    }
    if (!fs::exists(exePath)) {
        if (errorMsg) *errorMsg = "Plugin executable not found: " + exePath.string();
        return false;
    }

    const std::string ext = toLowerAscii(exePath.extension().string());
    std::vector<std::string> argvStorage;
    if (ext == ".exe") {
        argvStorage = {"wine", exePath.string(), tempUstPath};
    } else if (ext == ".py") {
        argvStorage = {"python3", exePath.string(), tempUstPath};
    } else {
        argvStorage = {exePath.string(), tempUstPath};
    }

    std::vector<char*> argv;
    argv.reserve(argvStorage.size() + 1);
    for (auto& s : argvStorage) argv.push_back(s.data());
    argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        if (errorMsg) *errorMsg = "Failed to fork plugin process.";
        return false;
    }
    if (pid == 0) {
        if (!plugin.pluginDir.empty()) {
            if (::chdir(plugin.pluginDir.c_str()) != 0) {
                _exit(127);
            }
        }
        ::execvp(argv[0], argv.data());
        _exit(127);
    }

    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) {
        if (errorMsg) *errorMsg = "Failed waiting for plugin process.";
        return false;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (errorMsg) {
            *errorMsg = "Plugin exited with status " +
                        std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        }
        return false;
    }
    return true;
}

} // namespace utau::core
