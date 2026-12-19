// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.hpp"
#include "ui/Translator.hpp"
#include "core/PitchCurve.hpp"
#include "tainah.h"
#include "ui/ColorThemeEditor.hpp"
#include "ui/PianoRollWidget.hpp"
#include "ui/RenderProgressOverlay.hpp"
#include "ui/VoicebankDialogs.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QPalette>
#include <QStyle>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace utau::ui {

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    resize(1220, 740);

    m_settings = AppSettings::load();

    m_playTimer = new QTimer(this);
    m_playTimer->setTimerType(Qt::PreciseTimer);
    m_playTimer->setInterval(16);
    connect(m_playTimer, &QTimer::timeout, this, &MainWindow::onPlaybackTick);

    setupMenuBar();
    setupToolBar();
    setupCentralUi();
    setupRenderProgressBar();
    m_pianoRoll->setEnvelopeLink(m_settings.envelopeLink);
    m_pianoRoll->setFollowContinuous(m_settings.followContinuous);
    setupShortcuts();
    applySettings();
    scanSingersFolder();
    loadDemoProject();

    if (!m_settings.lastVoicebankDir.isEmpty() && QFileInfo::exists(m_settings.lastVoicebankDir)) {
        loadVoicebankDirectory(m_settings.lastVoicebankDir);
        const int idx = m_singerCombo->findData(m_settings.lastVoicebankDir);
        if (idx >= 0) {
            m_singerCombo->blockSignals(true);
            m_singerCombo->setCurrentIndex(idx);
            m_singerCombo->blockSignals(false);
        }
    }

    statusBar()->showMessage(T("Ready. Engine: %1 | Press F1 for shortcuts.")
                                 .arg(QString::fromStdString(m_synth.resamplerName())));
    QTimer::singleShot(0, m_pianoRoll, [this]() {
        m_pianoRoll->setFocus(Qt::OtherFocusReason);
    });
}

void MainWindow::setupRenderProgressBar() {
    // Floating panel over the piano roll (classic UTAU render dialog style)
    m_renderOverlay = new RenderProgressOverlay(this);
    m_renderOverlay->hide();

    m_renderBarHideTimer = new QTimer(this);
    m_renderBarHideTimer->setSingleShot(true);
    m_renderBarHideTimer->setInterval(500);
    connect(m_renderBarHideTimer, &QTimer::timeout, this, [this]() {
        m_renderOverlay->hide();
        m_renderProgress.total.store(0, std::memory_order_relaxed);
    });
}

void MainWindow::updateRenderProgress() {
    if (!m_renderOverlay) return;
    const int total = m_renderProgress.total.load(std::memory_order_relaxed);
    if (total <= 0) {
        if (!m_renderBarHideTimer->isActive()) m_renderOverlay->hide();
        return;
    }
    const int done = std::clamp(m_renderProgress.done.load(std::memory_order_relaxed), 0, total);
    m_renderOverlay->setProgress(QString::fromStdString(m_renderProgress.currentAlias()), done, total);
    m_renderOverlay->placeAtTopCenter(m_pianoRoll, m_pianoRoll->rect());
    if (done >= total) {
        if (!m_renderBarHideTimer->isActive()) m_renderBarHideTimer->start();
    } else {
        m_renderBarHideTimer->stop();
    }
    m_renderOverlay->show();
    m_renderOverlay->raise();
}

MainWindow::~MainWindow() {
    stopRenderThread();
    m_player.stop();
}

void MainWindow::stopRenderThread() {
    m_renderCancel.store(true, std::memory_order_release);
    if (m_renderThread.joinable()) {
        m_renderThread.join();
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (maybeSaveChanges()) {
        m_settings.save();
        event->accept();
    } else {
        event->ignore();
    }
}

void MainWindow::changeEvent(QEvent* event) {
    // "Automatic" picks the piano roll theme from the system's light/dark mode, so follow a switch.
    if (event->type() == QEvent::PaletteChange && m_pianoRoll && m_settings.colorTheme.isEmpty()) {
        m_pianoRoll->setColorTheme(findColorTheme(m_settings.colorTheme));
    }
    QMainWindow::changeEvent(event);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_vbIconLabel && event->type() == QEvent::MouseButtonPress) {
        showVoicebankProfile();
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}


void MainWindow::applySettings() {
    const core::ColorTheme theme = findColorTheme(m_settings.colorTheme);
    m_pianoRoll->setColorTheme(theme); // the rest of the window keeps the system style and colors
    if (m_playing) onStop(); else stopRenderThread();
    m_synth.setF0Method(m_settings.f0Method);
    m_synth.setMaxPsolaStretch(m_settings.maxPsolaStretch);
    m_synth.setMinCrossfadeMs(m_settings.minCrossfadeMs);
    m_synth.setNoteCacheLimitMb(m_settings.noteCacheMb);
    lt_cache_set_disk_limit(static_cast<uint64_t>(m_settings.diskCacheMb) * 1024 * 1024);
    m_player.setOutputDevice(m_settings.audioDevice.toStdString());
    m_player.setStreamPrimeSec(m_settings.streamPrimeSec);

    if (!m_autosaveTimer) {
        m_autosaveTimer = new QTimer(this);
        connect(m_autosaveTimer, &QTimer::timeout, this, &MainWindow::onAutosave);
    }
    m_autosaveTimer->stop();
    if (m_settings.autosaveMinutes > 0) {
        m_autosaveTimer->setInterval(m_settings.autosaveMinutes * 60 * 1000);
        m_autosaveTimer->start();
    }
    if (m_settings.resamplerMode == 2 && !m_settings.externalResamplerPath.isEmpty()) {
        m_synth.setResampler(std::make_shared<audio::ExternalResampler>(m_settings.externalResamplerPath.toStdString()));
    } else if (m_settings.resamplerMode == 1) {
        m_synth.setResampler(std::make_shared<audio::BuiltinResampler>());
    } else if (m_settings.resamplerMode == 3) {
        m_synth.setResampler(std::make_shared<audio::W4uResampler>());
    } else if (m_settings.resamplerMode == 4) {
        m_synth.setResampler(std::make_shared<audio::MacresResampler>());
    } else {
        m_synth.setResampler(std::make_shared<audio::TainahResampler>());
    }
    rebuildFlagLanes();

    if (m_settings.wavtoolMode == 1 && !m_settings.externalWavtoolPath.isEmpty()) {
        m_synth.setWavtool(std::make_shared<audio::ExternalWavtool>(m_settings.externalWavtoolPath.toStdString()));
    } else {
        m_synth.setWavtool(std::make_shared<audio::BuiltinWavtool>());
    }
}

void MainWindow::applyMode2PointsToSelected() {
    auto* n = m_pianoRoll->findNoteById(m_pianoRoll->selectedNoteId());
    if (!n) return;
    const core::Note* prev = nullptr;
    for (const auto& candidate : m_pianoRoll->notes()) {
        if (candidate.startTick < n->startTick && (!prev || candidate.startTick > prev->startTick)) {
            prev = &candidate;
        }
    }
    core::Note updated = *n;
    core::ensureDefaultMode2Points(updated, prev);
    m_pianoRoll->updateNote(updated);
}

void MainWindow::clearPitchOnSelected() {
    auto* n = m_pianoRoll->findNoteById(m_pianoRoll->selectedNoteId());
    if (!n) return;
    core::Note updated = *n;
    updated.pitchPoints.clear();
    updated.pitchBend.clear();
    m_pianoRoll->updateNote(updated);
}

void MainWindow::applyAutoCrossfade() {
    auto notes = m_pianoRoll->notes();
    if (notes.size() < 2) return;

    // Shape both envelopes over the crossfade the engine will actually render.
    const auto timings = m_synth.computeNoteTimings(m_project, notes, m_vbCache);
    const auto& selIds = m_pianoRoll->selectedNoteIds();
    const bool onlySelected = !selIds.empty();
    auto findNote = [&notes](int id) -> core::Note* {
        for (auto& n : notes) if (n.id == id) return &n;
        return nullptr;
    };

    int appliedCount = 0;
    for (const auto& t : timings) {
        if (t.prevNoteId < 0 || t.crossfadeInSec <= 0.0) continue;
        if (onlySelected && selIds.count(t.noteId) == 0 && selIds.count(t.prevNoteId) == 0) continue;
        core::Note* prev = findNote(t.prevNoteId);
        core::Note* cur = findNote(t.noteId);
        if (!prev || !cur) continue;
        const double ovlMs = t.crossfadeInSec * 1000.0;
        cur->envelope.p1 = 0.0;
        cur->envelope.p2 = ovlMs;
        cur->envelope.v1 = 0.0;
        cur->envelope.v2 = 100.0;
        prev->envelope.p4 = 0.0;
        prev->envelope.p3 = ovlMs;
        prev->envelope.v3 = 100.0;
        prev->envelope.v4 = 0.0;
        ++appliedCount;
    }
    m_pianoRoll->setNotes(std::move(notes));
    onNotesChanged();
    statusBar()->showMessage(T("Auto crossfade (ACPT) applied to %1 transition(s).").arg(appliedCount));
}

void MainWindow::resetAllEnvelopes() {
    auto notes = m_pianoRoll->notes();
    for (auto& n : notes) {
        n.envelope = core::Envelope{};
    }
    m_pianoRoll->setNotes(std::move(notes));
    onNotesChanged();
    statusBar()->showMessage(T("Envelopes reset to default."));
}

void MainWindow::applyBatchLyrics() {
    const QStringList tokens = m_batchLyricEdit->text().split(' ', Qt::SkipEmptyParts);
    if (tokens.isEmpty()) return;
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) {
        int tick = 0, id = 1;
        const int len = m_lengthCombo ? m_lengthCombo->currentData().toInt() : 480;
        for (const auto& tok : tokens) {
            core::Note n;
            n.id = id++;
            n.startTick = tick;
            n.lengthTicks = len;
            n.noteNum = 60;
            n.lyric = tok.toStdString();
            notes.push_back(n);
            tick += len;
        }
    } else {
        size_t tIdx = 0;
        const auto& sel = m_pianoRoll->selectedNoteIds();
        for (auto& n : notes) {
            if ((sel.empty() || sel.count(n.id) > 0) && tIdx < static_cast<size_t>(tokens.size())) {
                n.lyric = tokens[static_cast<int>(tIdx++)].toStdString();
            }
        }
    }
    m_pianoRoll->setNotes(std::move(notes));
    onNotesChanged();
}

void MainWindow::onOpenSettings() {
    SettingsDialog dlg(m_settings, this);
    if (dlg.exec() != QDialog::Accepted) return;

    m_settings = dlg.settings();
    m_settings.save();
    applySettings();
    scanSingersFolder();
    statusBar()->showMessage(T("Settings saved. Resampler: %1 | Wavtool: %2")
                                 .arg(QString::fromStdString(m_synth.resamplerName()))
                                 .arg(QString::fromStdString(m_synth.wavtoolName())));
}

void MainWindow::onPlayToggle() {
    if (m_playing) {
        onPause();
        return;
    }

    syncActiveTrackFromRoll();
    bool hasAnyNotes = false;
    for (const auto& t : m_project.tracks) {
        if (!t.notes.empty()) {
            hasAnyNotes = true;
            break;
        }
    }
    if (!hasAnyNotes) {
        statusBar()->showMessage(T("No notes to play."));
        return;
    }

    stopRenderThread();
    m_playStartTick = m_pianoRoll->playheadTick();
    if (!m_player.startStream(audio::SynthEngine::kDefaultSampleRate, 2)) {
        QMessageBox::warning(this, T("Audio Error"), T("Failed to initialize audio device (PulseAudio/PipeWire/ALSA)."));
        return;
    }

    m_playing = true;
    m_pianoRoll->setPlaybackActive(true);
    m_playTimer->start();
    if (m_settings.followPlayhead) m_pianoRoll->followPlayhead(true);
    m_renderCancel.store(false, std::memory_order_release);
    const core::Project projSnap = m_project;
    const int startTick = m_playStartTick;
    m_renderProgress.reset();
    m_renderThread = std::thread([this, projSnap, startTick]() {
        m_synth.renderProjectStreaming(
            projSnap, m_vbCache, startTick, m_renderCancel,
            [this](std::vector<float>&& chunk) {
                if (!m_renderCancel.load(std::memory_order_acquire)) {
                    m_player.pushStreamSamples(chunk);
                }
            },
            &m_renderProgress);
        m_player.finishStream();
    });
    statusBar()->showMessage(T("Playing (%1)...").arg(QString::fromStdString(m_synth.resamplerName())));
}

int MainWindow::currentPlaybackTick() const {
    const double elapsedSec = static_cast<double>(m_player.currentSample()) / std::max(1, m_player.sampleRate());
    const double beats = elapsedSec * (m_project.tempo / 60.0);
    return m_playStartTick + static_cast<int>(beats * core::kTicksPerBeat);
}

void MainWindow::haltPlayback() {
    m_playing = false;
    m_pianoRoll->setPlaybackActive(false);
    m_playTimer->stop();
    stopRenderThread();
    m_player.stop();
    m_renderBarHideTimer->stop();
    m_renderOverlay->hide();
    m_renderProgress.reset();
}

void MainWindow::onPause() {
    if (!m_playing) return;
    const int tick = currentPlaybackTick(); // read before the device is stopped
    haltPlayback();
    m_playStartTick = tick;
    m_pianoRoll->setPlayheadTick(tick);
    const double sec = tick / static_cast<double>(core::kTicksPerBeat) * 60.0 / std::max(20.0, m_project.tempo);
    statusBar()->showMessage(T("Paused at %1:%2")
                                 .arg(static_cast<int>(sec) / 60)
                                 .arg(QString::number(std::fmod(sec, 60.0), 'f', 2).rightJustified(5, '0')));
}

void MainWindow::onStop() {
    haltPlayback();
    m_playStartTick = 0;
    m_pianoRoll->setPlayheadTick(0);
    if (m_settings.followPlayhead) m_pianoRoll->followPlayhead(true);
    statusBar()->showMessage(T("Stopped."));
}

void MainWindow::onPlaybackTick() {
    if (!m_player.isPlaying()) {
        onStop();
        return;
    }
    updateRenderProgress();
    m_pianoRoll->setPlayheadTick(currentPlaybackTick());
    if (m_settings.followPlayhead) m_pianoRoll->followPlayhead();
}

void MainWindow::onNoteSelected(int noteId) {
    syncInspectorFromNote(noteId);
}

void MainWindow::refreshCrossfades() {
    if (!m_pianoRoll) return;
    const double ticksPerSec = std::max(20.0, m_project.tempo) / 60.0 * core::kTicksPerBeat;
    std::vector<PianoRollWidget::Crossfade> out;
    for (const auto& t : m_synth.computeNoteTimings(m_project, m_pianoRoll->notes(), m_vbCache)) {
        if (t.prevNoteId < 0 || t.crossfadeInSec <= 0.0) continue;
        PianoRollWidget::Crossfade xf;
        xf.prevNoteId = t.prevNoteId;
        xf.nextNoteId = t.noteId;
        xf.startTick = t.actualStartSec * ticksPerSec;
        xf.endTick = (t.actualStartSec + t.crossfadeInSec) * ticksPerSec;
        xf.explicitLength = t.explicitOverlap;
        out.push_back(xf);
    }
    m_pianoRoll->setCrossfades(std::move(out));
}

void MainWindow::onNotesChanged() {
    pushUndoSnapshot();
    refreshCrossfades();
    syncInspectorFromNote(m_pianoRoll->selectedNoteId());
}

void MainWindow::syncInspectorFromNote(int noteId) {
    m_updatingInspector = true;
    const auto* note = m_pianoRoll->findNoteById(noteId);
    const bool hasNote = (note != nullptr);

    m_lyricEdit->setEnabled(hasNote);
    m_noteNumSpin->setEnabled(hasNote);
    m_lengthSpin->setEnabled(hasNote);
    m_intensitySpin->setEnabled(hasNote);
    m_velocitySpin->setEnabled(hasNote);
    m_modulationSpin->setEnabled(hasNote);
    m_portamentoSpin->setEnabled(hasNote);
    for (QDoubleSpinBox* box : {m_vibratoSpin, m_vibDepthSpin, m_vibPeriodSpin, m_vibFadeInSpin,
                                m_vibFadeOutSpin, m_vibPhaseSpin, m_vibOffsetSpin, m_vibVolLinkSpin}) {
        box->setEnabled(hasNote);
    }
    m_noteFlagsEdit->setEnabled(hasNote);

    if (hasNote) {
        m_lyricEdit->setText(QString::fromStdString(note->lyric));
        m_noteNumSpin->setValue(note->noteNum);
        m_lengthSpin->setValue(note->lengthTicks);
        m_intensitySpin->setValue(note->intensity);
        m_velocitySpin->setValue(note->velocity);
        m_modulationSpin->setValue(note->modulation);
        m_portamentoSpin->setValue(note->portamentoMs);
        m_vibratoSpin->setValue(note->vibratoLengthPct);
        m_vibDepthSpin->setValue(note->vibratoDepthCents);
        m_vibPeriodSpin->setValue(note->vibratoPeriodMs);
        m_vibFadeInSpin->setValue(note->vbrFadeInPct);
        m_vibFadeOutSpin->setValue(note->vbrFadeOutPct);
        m_vibPhaseSpin->setValue(note->vbrPhasePct);
        m_vibOffsetSpin->setValue(note->vbrPitchOffsetPct);
        m_vibVolLinkSpin->setValue(note->vibratoVolLinkPct);
        m_noteFlagsEdit->setText(QString::fromStdString(note->flags));
    } else {
        m_lyricEdit->clear();
        m_noteFlagsEdit->clear();
    }
    m_updatingInspector = false;
}

void MainWindow::onInspectorEdited() {
    if (m_updatingInspector) return;
    const int id = m_pianoRoll->selectedNoteId();
    auto* existing = m_pianoRoll->findNoteById(id);
    if (!existing) return;

    core::Note updated = *existing;
    updated.lyric = m_lyricEdit->text().toStdString();
    updated.noteNum = m_noteNumSpin->value();
    updated.lengthTicks = m_lengthSpin->value();
    updated.intensity = m_intensitySpin->value();
    updated.velocity = m_velocitySpin->value();
    updated.modulation = m_modulationSpin->value();
    const double newPort = m_portamentoSpin->value();
    if (std::abs(newPort - updated.portamentoMs) > 0.01 && updated.pitchPoints.size() == 1) {
        updated.pbsTimeMs = -newPort * 0.5;
        updated.pitchPoints[0].widthMs = std::max(1.0, newPort);
    }
    updated.portamentoMs = newPort;
    updated.vibratoLengthPct = m_vibratoSpin->value();
    updated.vibratoDepthCents = m_vibDepthSpin->value();
    updated.vibratoPeriodMs = m_vibPeriodSpin->value();
    updated.vbrFadeInPct = m_vibFadeInSpin->value();
    updated.vbrFadeOutPct = m_vibFadeOutSpin->value();
    updated.vbrPhasePct = m_vibPhaseSpin->value();
    updated.vbrPitchOffsetPct = m_vibOffsetSpin->value();
    updated.vibratoVolLinkPct = m_vibVolLinkSpin->value();
    updated.flags = m_noteFlagsEdit->text().toStdString();

    m_pianoRoll->updateNote(updated);
}

void MainWindow::onNoteAuditionRequested(const core::Note& note) {
    if (m_playing || !m_settings.auditionOnClick) return;
    if (note.lyric == "R" || note.lyric == "r" || note.lyric.empty()) return;
    const auto rendered = m_synth.renderNotePreview(note, m_project, m_vbCache, 240.0);
    m_player.playBuffer(rendered.samples, rendered.sampleRate);
}

void MainWindow::onKeyAuditionRequested(int midiNote) {
    if (m_playing || !m_settings.auditionOnClick) return;
    core::Note n;
    n.noteNum = midiNote;
    n.lyric = "a";
    n.lengthTicks = 240;
    const auto rendered = m_synth.renderNotePreview(n, m_project, m_vbCache, 200.0);
    m_player.playBuffer(rendered.samples, rendered.sampleRate);
}

} // namespace utau::ui
