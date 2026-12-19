// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
// MainWindow: UTAU plugin menu and execution.
#include "ui/MainWindow.hpp"
#include "ui/Translator.hpp"
#include "core/TempFiles.hpp"
#include "ui/PianoRollWidget.hpp"

#include <QAction>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QMenu>
#include <QMessageBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QUrl>

#include <algorithm>
#include <filesystem>

namespace utau::ui {

void MainWindow::refreshPluginsMenu() {
    if (!m_pluginsMenu) return;
    m_pluginsMenu->clear();

    const QString appPlugins = QCoreApplication::applicationDirPath() + "/plugins";
    const QString userPlugins = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/plugins";
    std::error_code ec;
    std::filesystem::create_directories(userPlugins.toStdString(), ec);

    const auto plugins = core::discoverUtauPlugins({appPlugins.toStdString(), userPlugins.toStdString()});
    if (plugins.empty()) {
        QAction* emptyAct = m_pluginsMenu->addAction(T("(No plugins found in plugins/)"));
        emptyAct->setEnabled(false);
    } else {
        for (const auto& plug : plugins) {
            m_pluginsMenu->addAction(QString::fromStdString(plug.name), this, [this, plug]() {
                runUtauPlugin(plug);
            });
        }
    }
    m_pluginsMenu->addSeparator();
    m_pluginsMenu->addAction(T("Open User Plugins Folder"), this, [userPlugins]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(userPlugins));
    });
    m_pluginsMenu->addAction(T("Reload Plugins"), this, &MainWindow::refreshPluginsMenu);
}

void MainWindow::runUtauPlugin(const core::UtauPluginInfo& plugin) {
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) {
        statusBar()->showMessage(T("No notes for plugin."));
        return;
    }

    // A plugin is a program that runs with this user's permissions, so ask every time.
    const QString program = QString::fromStdString(plugin.execute);
    const auto answer = QMessageBox::question(
        this, T("Run plugin"),
        QString("Run the plugin \"%1\"?\n\nIt executes this program on your computer:\n%2")
            .arg(QString::fromStdString(plugin.name), program),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        statusBar()->showMessage(T("Plugin cancelled."));
        return;
    }

    std::vector<size_t> order(notes.size());
    for (size_t i = 0; i < notes.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&notes](size_t a, size_t b) {
        return notes[a].startTick < notes[b].startTick;
    });

    std::vector<core::Note> sorted;
    sorted.reserve(notes.size());
    for (size_t idx : order) sorted.push_back(notes[idx]);

    std::vector<size_t> targetIndices;
    const auto& sel = m_pianoRoll->selectedNoteIds();
    if (!plugin.allNotes && !sel.empty()) {
        for (size_t i = 0; i < sorted.size(); ++i) {
            if (sel.count(sorted[i].id) > 0 || sorted[i].id == m_pianoRoll->selectedNoteId()) {
                targetIndices.push_back(i);
            }
        }
    }
    if (targetIndices.empty()) {
        for (size_t i = 0; i < sorted.size(); ++i) targetIndices.push_back(i);
    }

    // The exchange file lives in this process's private temp directory; see core/TempFiles.hpp.
    const auto tmpFile = core::uniqueTempPath("plugin_", ".ust");
    const auto cacheDir = core::userCacheDir() / "plugin-cache";
    std::error_code ec;
    std::filesystem::create_directories(cacheDir, ec);
    if (tmpFile.empty()) {
        QMessageBox::warning(this, T("Plugin Error"), T("Could not create a private temporary folder."));
        return;
    }
    struct RemoveOnExit {
        std::filesystem::path p;
        ~RemoveOnExit() { std::error_code e; std::filesystem::remove(p, e); }
    } removeTmp{tmpFile};

    std::string err;
    if (!core::writePluginTempUst(tmpFile.string(), m_project, sorted, targetIndices,
                                  m_voicebank.rootDir, cacheDir.string(), plugin.ustVersion, &err)) {
        QMessageBox::warning(this, T("Plugin Error"), QString::fromStdString(err));
        return;
    }

    if (!core::executeUtauPlugin(plugin, tmpFile.string(), &err)) {
        QMessageBox::warning(this, T("Plugin Execution Error"), QString::fromStdString(err));
        return;
    }

    if (!core::applyPluginTempUst(tmpFile.string(), sorted, targetIndices, &err, m_project.tempo)) {
        QMessageBox::warning(this, T("Plugin Output Error"), QString::fromStdString(err));
        return;
    }

    m_pianoRoll->setNotes(std::move(sorted));
    onNotesChanged();
    statusBar()->showMessage(T("Plugin '%1' applied.").arg(QString::fromStdString(plugin.name)));
}

} // namespace utau::ui
