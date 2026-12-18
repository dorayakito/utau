#include "ui/MainWindow.hpp"
#include "core/UstParser.hpp"
#include "core/UstWriter.hpp"
#include "core/WavFile.hpp"
#include "ui/PianoRollWidget.hpp"
#include "tainah.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>
#include <QThread>

#include <atomic>
#include <filesystem>
#include <thread>

namespace utau::ui {

void MainWindow::loadDemoProject() {
    m_currentUstPath.clear();
    m_project = core::Project{};
    m_project.name = "Demo UTAU-RT";
    m_project.tempo = m_settings.defaultTempo;
    m_project.globalFlags = m_settings.defaultFlags.toStdString();

    const std::vector<std::pair<std::string, int>> demo = {
        {"a", 60}, {"i", 62}, {"u", 64}, {"e", 65}, {"o", 67}
    };
    int tick = 0, id = 1;
    for (const auto& [lyric, pitch] : demo) {
        core::Note n;
        n.id = id++;
        n.startTick = tick;
        n.lengthTicks = core::kTicksPerBeat;
        n.noteNum = pitch;
        n.lyric = lyric;
        n.intensity = 100 + (id % 3) * 15;
        m_project.activeTrack().notes.push_back(n);
        tick += core::kTicksPerBeat;
    }

    m_bpmSpin->blockSignals(true);
    m_bpmSpin->setValue(m_project.tempo);
    m_bpmSpin->blockSignals(false);
    m_globalFlagsEdit->blockSignals(true);
    m_globalFlagsEdit->setText(m_settings.defaultFlags);
    m_globalFlagsEdit->blockSignals(false);

    applyProjectToUi();
    resetHistory();
    setDirty(false);
}

void MainWindow::setDirty(bool dirty) {
    m_isDirty = dirty;
    updateWindowTitle();
}

void MainWindow::updateWindowTitle() {
    const QString fileLabel = m_currentUstPath.isEmpty()
        ? "Untitled"
        : QFileInfo(m_currentUstPath).fileName();
    setWindowTitle(QString("%1%2 - UTAU-RT").arg(m_isDirty ? "*" : "").arg(fileLabel));
}

void MainWindow::refreshRecentMenu() {
    if (!m_recentMenu) return;
    m_recentMenu->clear();
    if (m_settings.recentProjects.isEmpty()) {
        auto* emptyAct = m_recentMenu->addAction("(No recent projects)");
        emptyAct->setEnabled(false);
        return;
    }
    for (const QString& path : m_settings.recentProjects) {
        m_recentMenu->addAction(path, this, [this, path]() {
            if (maybeSaveChanges()) {
                openUstPath(path);
            }
        });
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction("Clear Recent Projects", this, [this]() {
        m_settings.recentProjects.clear();
        m_settings.save();
        refreshRecentMenu();
    });
}

bool MainWindow::maybeSaveChanges() {
    if (!m_isDirty) return true;
    const auto res = QMessageBox::question(
        this, "Unsaved Changes",
        "The current project has unsaved changes. Save before continuing?",
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (res == QMessageBox::Cancel) return false;
    if (res == QMessageBox::Save) {
        onSaveUst();
        return !m_isDirty;
    }
    return true;
}

namespace {

/// History compares project content only: switching the active layer is navigation, not an edit.
bool sameProjectContent(const core::Project& a, const core::Project& b) {
    if (a.activeTrackIndex == b.activeTrackIndex) return a == b;
    core::Project tmp = b;
    tmp.activeTrackIndex = a.activeTrackIndex;
    return a == tmp;
}

} // namespace

void MainWindow::pushUndoSnapshot() {
    if (m_applyingHistory) return;
    syncActiveTrackFromRoll();
    if (!sameProjectContent(m_lastCommitted, m_project)) {
        m_undoStack.push_back(m_lastCommitted);
        if (m_undoStack.size() > kMaxUndoSteps) {
            m_undoStack.erase(m_undoStack.begin());
        }
        m_redoStack.clear();
        m_lastCommitted = m_project;
        setDirty(true);
    }
}

void MainWindow::resetHistory() {
    syncActiveTrackFromRoll();
    m_undoStack.clear();
    m_redoStack.clear();
    m_lastCommitted = m_project;
}

void MainWindow::applyProjectToUi() {
    const bool prevApplying = m_applyingHistory;
    m_applyingHistory = true;
    m_project.normalizeTracks();

    m_bpmSpin->blockSignals(true);
    m_bpmSpin->setValue(m_project.tempo);
    m_bpmSpin->blockSignals(false);
    m_mode2Check->blockSignals(true);
    m_mode2Check->setChecked(m_project.mode2);
    m_mode2Check->blockSignals(false);
    m_globalFlagsEdit->blockSignals(true);
    m_globalFlagsEdit->setText(QString::fromStdString(m_project.globalFlags));
    m_globalFlagsEdit->blockSignals(false);

    m_pianoRoll->setTempo(m_project.tempo);
    m_pianoRoll->setMode2(m_project.mode2);
    refreshLayersList();
    const auto& active = m_project.activeTrack();
    m_pianoRoll->setNotes(active.notes);
    updateGhostTracks();
    refreshCrossfades();
    m_applyingHistory = prevApplying;
}

void MainWindow::onNewProject() {
    if (!maybeSaveChanges()) return;
    onStop();
    m_currentUstPath.clear();
    m_project = core::Project{};
    m_project.tempo = m_settings.defaultTempo;
    m_project.globalFlags = m_settings.defaultFlags.toStdString();
    applyProjectToUi();
    resetHistory();
    setDirty(false);
    statusBar()->showMessage("New project created.");
}

void MainWindow::onOpenUst() {
    if (!maybeSaveChanges()) return;
    const QString path = QFileDialog::getOpenFileName(this, "Open .ust File", QString(), "UTAU Sequence (*.ust);;All Files (*)");
    if (!path.isEmpty()) {
        openUstPath(path);
    }
}

void MainWindow::openUstPath(const QString& path) {
    if (!QFileInfo::exists(path)) {
        QMessageBox::warning(this, "File Not Found", QString("Could not find '%1'.").arg(path));
        m_settings.recentProjects.removeAll(path);
        m_settings.save();
        refreshRecentMenu();
        return;
    }

    onStop();
    m_currentUstPath = path;
    m_project = core::loadUstFile(path.toStdString());
    applyProjectToUi();
    resetHistory();

    m_settings.addRecentProject(path);
    m_settings.save();
    refreshRecentMenu();
    setDirty(false);
    size_t totalNotes = 0;
    for (const auto& t : m_project.tracks) totalNotes += t.notes.size();
    statusBar()->showMessage(QString("Loaded %1 (%2 notes, %3 layers)")
                                 .arg(path).arg(totalNotes).arg(m_project.tracks.size()));
}

void MainWindow::onSaveUst() {
    if (m_currentUstPath.isEmpty()) {
        onSaveUstAs();
        return;
    }
    saveUstToPath(m_currentUstPath);
}

void MainWindow::onSaveUstAs() {
    const QString path = QFileDialog::getSaveFileName(this, "Save .ust File", "project.ust", "UTAU Sequence (*.ust)");
    if (!path.isEmpty()) {
        saveUstToPath(path);
    }
}

bool MainWindow::saveUstToPath(const QString& path) {
    syncActiveTrackFromRoll();
    if (core::saveUstFile(path.toStdString(), m_project)) {
        m_currentUstPath = path;
        m_settings.addRecentProject(path);
        m_settings.save();
        refreshRecentMenu();
        setDirty(false);
        statusBar()->showMessage(QString("Project saved to %1").arg(path));
        return true;
    }
    QMessageBox::warning(this, "Save Error", "Could not write the .ust file.");
    return false;
}

void MainWindow::onExportWav() {
    const QString path = QFileDialog::getSaveFileName(this, "Export WAV", "output.wav", "WAV Audio (*.wav)");
    if (path.isEmpty()) return;

    onStop();
    syncActiveTrackFromRoll();

    // Render off the UI thread so the footer progress bar stays live; user input is
    // held back until the export finishes.
    audio::RenderResult rendered;
    std::atomic<bool> finished{false};
    m_renderProgress.reset();
    const core::Project projSnap = m_project;
    std::thread worker([&]() {
        rendered = m_synth.renderProject(projSnap, m_vbCache, 0, &m_renderProgress);
        finished.store(true, std::memory_order_release);
    });
    statusBar()->showMessage("Exporting WAV...");
    while (!finished.load(std::memory_order_acquire)) {
        updateRenderProgress();
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
        QThread::msleep(8);
    }
    worker.join();
    updateRenderProgress();

    std::string err;
    if (core::saveWavFile16(path.toStdString(), rendered.sampleRate, rendered.samples, &err, rendered.channels)) {
        statusBar()->showMessage(QString("Audio exported to %1").arg(path));
    } else {
        QMessageBox::warning(this, "WAV Export Error", QString::fromStdString(err));
    }
}

void MainWindow::restoreHistoryState(core::Project state) {
    m_project = std::move(state);
    applyProjectToUi();
    // The piano roll may normalize notes (auto Mode2 links); commit what it actually shows.
    syncActiveTrackFromRoll();
    m_lastCommitted = m_project;
    syncInspectorFromNote(m_pianoRoll->selectedNoteId());
    setDirty(true);
}

void MainWindow::onUndo() {
    pushUndoSnapshot(); // capture any pending uncommitted edit first
    if (m_undoStack.empty()) return;
    m_redoStack.push_back(m_project);
    core::Project prev = std::move(m_undoStack.back());
    m_undoStack.pop_back();
    restoreHistoryState(std::move(prev));
    statusBar()->showMessage("Undo.");
}

void MainWindow::onRedo() {
    pushUndoSnapshot();
    if (m_redoStack.empty()) return;
    m_undoStack.push_back(m_project);
    core::Project next = std::move(m_redoStack.back());
    m_redoStack.pop_back();
    restoreHistoryState(std::move(next));
    statusBar()->showMessage("Redo.");
}

namespace {
std::filesystem::path pluginCacheDir() { return std::filesystem::temp_directory_path() / "utau_rt_cache"; }

std::uint64_t directorySize(const std::filesystem::path& dir) {
    std::uint64_t total = 0;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir, ec)) {
        std::error_code fec;
        if (e.is_regular_file(fec)) total += e.file_size(fec);
    }
    return total;
}
} // namespace

std::uint64_t MainWindow::cacheUsageBytes() const {
    return lt_cache_disk_usage() + directorySize(pluginCacheDir()) + m_synth.cacheMemoryBytes();
}

void MainWindow::clearAllCaches() {
    if (m_playing) onStop(); else stopRenderThread();
    const double mb = cacheUsageBytes() / (1024.0 * 1024.0);
    m_synth.clearCache();
    lt_cache_clear_disk();
    std::error_code ec;
    std::filesystem::remove_all(pluginCacheDir(), ec);
    statusBar()->showMessage(QString("Cache cleared (%1 MB freed). Notes will be re-analyzed on the next render.")
                                 .arg(mb, 0, 'f', 1), 6000);
}

} // namespace utau::ui
