// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
// MainWindow: voicebank loading, oto list and Oto Editor actions.
#include "ui/MainWindow.hpp"
#include "ui/Translator.hpp"
#include "core/OtoParser.hpp"
#include "ui/OtoEditorWidget.hpp"
#include "ui/PianoRollWidget.hpp"
#include "ui/VoicebankDialogs.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPixmap>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>

#include <algorithm>
#include <filesystem>

namespace utau::ui {

void MainWindow::showVoicebankProfile() {
    showVoicebankProfileDialog(this, m_voicebank, m_vbIconLabel ? m_vbIconLabel->pixmap() : QPixmap());
}

void MainWindow::refreshOtoList() {
    m_otoList->clear();
    for (size_t i = 0; i < m_voicebank.entries.size(); ++i) {
        const auto& entry = m_voicebank.entries[i];
        auto* item = new QListWidgetItem(
            QString("%1  [%2]")
                .arg(QString::fromStdString(entry.alias))
                .arg(QString::fromStdString(entry.wavFile)));
        item->setData(Qt::UserRole, static_cast<int>(i));
        m_otoList->addItem(item);
    }
}

void MainWindow::onLoadOtoIni() {
    const QString path = QFileDialog::getOpenFileName(this, T("Load oto.ini"), QString(), T("oto.ini (oto.ini);;INI (*.ini);;All Files (*)"));
    if (path.isEmpty()) return;
    if (m_playing) onStop(); else stopRenderThread();

    m_otoFilePath = path.toStdString();
    m_voicebank.rootDir = std::filesystem::path(m_otoFilePath).parent_path().string();
    m_voicebank.entries = core::loadOtoIniFile(m_otoFilePath);
    m_vbCache.setVoicebank(m_voicebank);
    m_synth.clearCache();
    refreshOtoList();
    refreshCrossfades();
    statusBar()->showMessage(T("Loaded %1 oto.ini entries").arg(m_voicebank.entries.size()));
}

void MainWindow::onLoadVoicebankDir() {
    const QString dir = QFileDialog::getExistingDirectory(this, T("Select Voicebank Folder"));
    if (dir.isEmpty()) return;
    loadVoicebankDirectory(dir);
}

QString MainWindow::scanSingersFolder() {
    if (!m_singerCombo) return {};
    namespace fs = std::filesystem;

    // The chosen folder first. The others serve when it has no UTAU voicebank.
    std::vector<fs::path> candidates;
    if (!m_settings.singersDir.isEmpty()) {
        candidates.emplace_back(m_settings.singersDir.toStdString());
    }
    std::error_code ec;
    candidates.push_back(fs::current_path(ec) / "cantores");
    candidates.push_back(fs::path(QCoreApplication::applicationDirPath().toStdString()).parent_path() / "cantores");
    candidates.push_back(fs::path(QCoreApplication::applicationDirPath().toStdString()) / "cantores");
#ifdef Q_OS_MACOS
    candidates.push_back(fs::path(QDir::homePath().toStdString()) / "Library/OpenUtau/Singers");
#else
    candidates.push_back(fs::path(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation).toStdString())
                         / "OpenUtau/Singers");
#endif

    fs::path singersDir;
    std::vector<std::string> singers;
    for (const auto& c : candidates) {
        const fs::path root = fs::canonical(c, ec);
        if (ec) continue;
        singers = audio::findUtauSingers(root.string());
        if (!singers.empty()) {
            singersDir = root;
            break;
        }
    }

    {
        const QSignalBlocker blocker(m_singerCombo);
        m_singerCombo->clear();
        m_singerCombo->addItem(T("(Select Singer)"), QString());
        for (const auto& d : singers) {
            m_singerCombo->addItem(QString::fromStdString(fs::path(d).filename().string()), QString::fromStdString(d));
        }
        m_singerCombo->setCurrentIndex(std::max(0, m_singerCombo->findData(m_settings.lastVoicebankDir)));
    }

    if (m_settings.singersDir.isEmpty()) return {};
    QString warning;
    if (singers.empty()) {
        warning = T("No UTAU voicebank (oto.ini) in %1.").arg(m_settings.singersDir);
    } else if (singersDir != fs::canonical(m_settings.singersDir.toStdString(), ec)) {
        warning = T("No UTAU voicebank (oto.ini) in %1. Showing the ones in %2.")
                      .arg(m_settings.singersDir, QString::fromStdString(singersDir.string()));
    }
    if (!warning.isEmpty()) statusBar()->showMessage(warning);
    return warning;
}

void MainWindow::loadVoicebankDirectory(const QString& dir) {
    if (dir.isEmpty()) return;
    if (!audio::isUtauVoicebank(dir.toStdString())) {
        statusBar()->showMessage(T("No UTAU voicebank (oto.ini) in %1.").arg(dir));
        return;
    }
    if (m_playing) onStop(); else stopRenderThread();
    m_otoFilePath = (std::filesystem::path(dir.toStdString()) / "oto.ini").string();
    m_vbCache.loadDirectory(dir.toStdString(), m_voicebank);
    m_synth.clearCache();
    m_pianoRoll->setVoicebankName(QString::fromStdString(m_voicebank.name));

    if (!m_voicebank.imagePath.empty()) {
        const auto imgFull = std::filesystem::path(dir.toStdString()) / m_voicebank.imagePath;
        QPixmap pm(QString::fromStdString(imgFull.string()));
        if (!pm.isNull()) {
            m_vbIconLabel->setPixmap(pm.scaled(48, 48, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        }
    }

    m_settings.lastVoicebankDir = dir;
    m_settings.save();
    refreshOtoList();
    refreshCrossfades();
    statusBar()->showMessage(T("Voicebank '%1' loaded (%2 entries)")
                                 .arg(QString::fromStdString(m_voicebank.name))
                                 .arg(m_voicebank.entries.size()));
}

void MainWindow::onOtoItemClicked(QListWidgetItem* item) {
    if (!item) return;
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || static_cast<size_t>(idx) >= m_voicebank.entries.size()) return;

    const auto& entry = m_voicebank.entries[static_cast<size_t>(idx)];
    m_otoEditor->setEntry(entry, m_vbCache.getWav(entry.wavFile));
}

void MainWindow::onOtoItemActivated(QListWidgetItem* item) {
    if (!item) return;
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || static_cast<size_t>(idx) >= m_voicebank.entries.size()) return;

    const int id = m_pianoRoll->selectedNoteId();
    auto* existing = m_pianoRoll->findNoteById(id);
    if (!existing) return;

    core::Note updated = *existing;
    updated.lyric = m_voicebank.entries[static_cast<size_t>(idx)].alias;
    m_pianoRoll->updateNote(updated);
    syncInspectorFromNote(id);
}

void MainWindow::onOtoEntryEdited(const core::OtoEntry& updated) {
    const int row = m_otoList->currentRow();
    if (row >= 0 && static_cast<size_t>(row) < m_voicebank.entries.size()) {
        m_voicebank.entries[static_cast<size_t>(row)] = updated;
        if (auto* item = m_otoList->item(row)) {
            item->setText(QString("%1  [%2]")
                              .arg(QString::fromStdString(updated.alias))
                              .arg(QString::fromStdString(updated.wavFile)));
        }
        if (m_playing) onStop(); else stopRenderThread();
        m_vbCache.setVoicebank(m_voicebank);
        m_synth.clearCache();
        refreshCrossfades();
    }
}

void MainWindow::onOtoAuditionRequested(const core::OtoEntry& entry) {
    auto wav = m_vbCache.getWav(entry.wavFile);
    if (!wav) return;
    if (m_playing) onPause(); // the song would keep playing over it
    const auto rendered = m_synth.renderOtoPreview(entry, *wav, 60, 650.0);
    m_player.playBuffer(rendered.samples, rendered.sampleRate);
}

void MainWindow::onOtoSaveRequested() {
    if (m_otoFilePath.empty() && m_voicebank.rootDir.empty()) return;

    const int row = m_otoList->currentRow();
    if (row >= 0 && static_cast<size_t>(row) < m_voicebank.entries.size()) {
        m_voicebank.entries[static_cast<size_t>(row)] = m_otoEditor->entry();
    }

    namespace fs = std::filesystem;
    bool allSaved = true;
    if (!m_voicebank.rootDir.empty()) {
        std::map<fs::path, std::vector<core::OtoEntry>> grouped;
        for (const auto& e : m_voicebank.entries) {
            const fs::path rel(e.wavFile);
            const fs::path parent = rel.parent_path();
            core::OtoEntry local = e;
            local.wavFile = rel.filename().string();
            grouped[parent].push_back(std::move(local));
        }
        for (const auto& [subDir, entries] : grouped) {
            const fs::path target = subDir.empty()
                ? (fs::path(m_voicebank.rootDir) / "oto.ini")
                : (fs::path(m_voicebank.rootDir) / subDir / "oto.ini");
            if (!core::saveOtoIniFile(target.string(), entries)) {
                allSaved = false;
            }
        }
    } else {
        allSaved = core::saveOtoIniFile(m_otoFilePath, m_voicebank.entries);
    }

    if (m_playing) onStop(); else stopRenderThread();
    m_vbCache.setVoicebank(m_voicebank);
    m_synth.clearCache();
    refreshOtoList();
    if (row >= 0 && row < m_otoList->count()) {
        m_otoList->setCurrentRow(row);
    }
    m_pianoRoll->update();

    if (allSaved) {
        statusBar()->showMessage(T("Saved oto.ini and applied changes to voicebank and Piano Roll."));
    } else {
        QMessageBox::warning(this, T("Save Error"), T("Could not write one or more oto.ini files."));
    }
}

void MainWindow::openPrefixMapDialog() {
    if (m_playing) onStop(); else stopRenderThread();
    if (showPrefixMapDialog(this, m_voicebank, m_vbCache)) {
        m_synth.clearCache();
        refreshCrossfades();
        statusBar()->showMessage(T("Prefix map saved and applied."));
    }
}

} // namespace utau::ui
