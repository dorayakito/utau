// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.hpp"
#include "ui/Translator.hpp"
#include "audio/CrossfadeTools.hpp"
#include "core/JapanesePhonemizer.hpp"
#include "core/PitchCurve.hpp"
#include "tainah.h"
#include "ui/ColorThemeEditor.hpp"
#include "core/StringUtils.hpp"
#include "ui/MinimapWidget.hpp"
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
#include <QInputDialog>
#include <QMenu>
#include <QSignalBlocker>
#include <QMessageBox>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <optional>
#include <unordered_map>
#include <unordered_set>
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
    m_pianoRoll->setShowAliases(m_settings.showAliases);
    m_pianoRoll->setAliasSource([this](const QString& text, const core::Note& note, const std::string& previous, bool related) {
        std::vector<PianoRollWidget::AliasChoice> out;
        for (const auto& s : m_vbCache.suggestAliases(text.toStdString(), note.noteNum, previous, related, related ? 400 : 60)) {
            out.push_back({QString::fromStdString(s.alias), QString::fromStdString(s.wavFile)});
        }
        if (related && out.empty()) statusBar()->showMessage(T("The voicebank has no alias related to \"%1\".").arg(text));
        return out;
    });
    setupShortcuts();
    applySettings();
    const QString singersWarning = scanSingersFolder();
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

    statusBar()->showMessage(!singersWarning.isEmpty() ? singersWarning
        : T("Ready. Engine: %1 | Press F1 for shortcuts.").arg(QString::fromStdString(m_synth.resamplerName())));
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
    } else if (m_settings.wavtoolMode == 2) {
        m_synth.setWavtool(std::make_shared<audio::ClassicWavtool>());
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

void MainWindow::applyEnvelopeTool(EnvelopeTool tool) {
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) return;
    // One note is always selected (the first one, after opening a file), so a single note does not
    // say the user wants to limit the edit: that takes two or more.
    std::unordered_set<int> selected(m_pianoRoll->selectedNoteIds().begin(), m_pianoRoll->selectedNoteIds().end());
    if (selected.size() < 2) selected.clear();
    const auto timings = [&]() { return m_synth.computeNoteTimings(m_project, notes, m_vbCache); };

    QString message;
    switch (tool) {
    case EnvelopeTool::Acpt:
        message = T("ACPT: preutterance, overlap and STP written to %1 note(s).")
                      .arg(audio::applyAutoParameters(notes, timings(), selected));
        break;
    case EnvelopeTool::P2P3:
        message = T("P2P3: %1 crossfade(s) shaped.")
                      .arg(audio::shapeCrossfades(notes, timings(), audio::CrossfadePoints::P2P3, selected));
        break;
    case EnvelopeTool::P1P4:
        message = T("P1P4: %1 crossfade(s) shaped.")
                      .arg(audio::shapeCrossfades(notes, timings(), audio::CrossfadePoints::P1P4, selected));
        break;
    case EnvelopeTool::Opt: {
        audio::clearTimingParameters(notes, selected);
        audio::setCrossfadeLengths(notes, timings(), audio::CrossfadeLength::Balanced, 0.0, selected);
        audio::shapeCrossfades(notes, timings(), audio::CrossfadePoints::P2P3, selected);
        message = crossfadeSummary(notes, selected);
        break;
    }
    case EnvelopeTool::Reset:
        for (auto& n : notes) {
            if (selected.empty() || selected.count(n.id)) n.envelope = core::Envelope{};
        }
        audio::clearTimingParameters(notes, selected);
        message = T("Envelopes and crossfades reset to default.");
        break;
    }
    m_pianoRoll->replaceNotes(std::move(notes)); // keeps the selection, for the next button
    onNotesChanged();
    statusBar()->showMessage(message);
}

QString MainWindow::crossfadeSummary(const std::vector<core::Note>& notes, const std::unordered_set<int>& selected) {
    int count = 0;
    double low = 1e9, high = 0.0;
    for (const auto& t : m_synth.computeNoteTimings(m_project, notes, m_vbCache)) {
        if (t.prevNoteId < 0 || t.prevNoteId == t.noteId || t.crossfadeInSec <= 0.0) continue;
        if (!selected.empty() && !selected.count(t.noteId)) continue;
        ++count;
        low = std::min(low, t.crossfadeInSec * 1000.0);
        high = std::max(high, t.crossfadeInSec * 1000.0);
    }
    if (count == 0) return T("No crossfade here: the notes must touch each other.");
    return T("%1 crossfade(s), from %2 to %3 ms.").arg(count).arg(std::lround(low)).arg(std::lround(high));
}

void MainWindow::changeCrossfades(audio::CrossfadeLength mode, double value, int onlyNoteId) {
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) return;
    std::unordered_set<int> selected(m_pianoRoll->selectedNoteIds().begin(), m_pianoRoll->selectedNoteIds().end());
    if (onlyNoteId >= 0 && (selected.size() < 2 || !selected.count(onlyNoteId))) selected = {onlyNoteId};
    else if (selected.size() < 2) selected.clear();
    const auto timings = [&]() { return m_synth.computeNoteTimings(m_project, notes, m_vbCache); };
    if (mode == audio::CrossfadeLength::Balanced) {
        audio::setCrossfadeLengths(notes, timings(), audio::CrossfadeLength::Automatic, 0.0, selected);
    }
    audio::setCrossfadeLengths(notes, timings(), mode, value, selected);
    if (m_settings.envelopeLink) {
        // The envelopes follow the new lengths, as when dragging one.
        auto changed = timings();
        std::erase_if(changed, [&](const audio::NoteTiming& t) { return !selected.empty() && !selected.count(t.noteId); });
        audio::shapeCrossfades(notes, changed, audio::CrossfadePoints::P2P3);
    }
    const QString message = crossfadeSummary(notes, selected);
    m_pianoRoll->replaceNotes(std::move(notes));
    onNotesChanged();
    statusBar()->showMessage(message);
}

void MainWindow::applyEnvelopePreset(audio::EnvelopePreset preset) {
    auto notes = m_pianoRoll->notes();
    const std::unordered_set<int> selected(m_pianoRoll->selectedNoteIds().begin(), m_pianoRoll->selectedNoteIds().end());
    const int count = audio::applyEnvelopePreset(notes, preset, m_project.tempo, selected);
    if (count == 0) {
        statusBar()->showMessage(T("Select the notes first."));
        return;
    }
    m_pianoRoll->replaceNotes(std::move(notes));
    onNotesChanged();
    statusBar()->showMessage(T("Envelope shape applied to %1 note(s).").arg(count));
}

void MainWindow::fillCrossfadeMenu(QMenu* menu, int onlyNoteId) {
    using Length = audio::CrossfadeLength;
    const auto add = [&](QMenu* to, const QString& text, Length mode, double value = 0.0) {
        to->addAction(text, this, [this, mode, value, onlyNoteId]() { changeCrossfades(mode, value, onlyNoteId); });
    };
    add(menu, T("Optimize for the Note Lengths"), Length::Balanced);
    add(menu, T("Automatic (oto.ini)"), Length::Automatic);
    menu->addSeparator();
    add(menu, T("Longer (+10 ms)"), Length::Change, 10.0);
    add(menu, T("Shorter (-10 ms)"), Length::Change, -10.0);
    add(menu, T("Hard Cut (5 ms)"), Length::Fixed, 5.0);
    auto* fixed = menu->addMenu(T("Fixed Length"));
    for (int ms : {15, 30, 50, 80, 120}) add(fixed, T("%1 ms").arg(ms), Length::Fixed, ms);
    fixed->addSeparator();
    fixed->addAction(T("Other..."), this, [this, onlyNoteId]() {
        bool ok = false;
        const double ms = QInputDialog::getDouble(this, T("Fixed Length"), T("Crossfade length (ms):"), 60.0, 5.0, 500.0, 0, &ok);
        if (ok) changeCrossfades(audio::CrossfadeLength::Fixed, ms, onlyNoteId);
    });
    auto* percent = menu->addMenu(T("Part of the Shorter Note"));
    for (int pct : {10, 20, 30, 40, 50}) add(percent, QStringLiteral("%1%").arg(pct), Length::Percent, pct);

    menu->addSeparator();
    auto* shape = menu->addMenu(T("Envelope of the Selected Notes"));
    using Preset = audio::EnvelopePreset;
    const std::pair<QString, Preset> presets[] = {
        {T("Flat"), Preset::Flat},           {T("Soft Attack"), Preset::SoftAttack},
        {T("Soft Ending"), Preset::SoftEnding}, {T("Crescendo"), Preset::Crescendo},
        {T("Decrescendo"), Preset::Decrescendo}, {T("Accent"), Preset::Accent}};
    for (const auto& [name, preset] : presets) {
        shape->addAction(name, this, [this, p = preset]() { applyEnvelopePreset(p); });
    }
}

void MainWindow::applyBatchLyrics() {
    const std::vector<std::string> words = core::splitLyrics(m_batchLyricEdit->text().toStdString());
    if (words.empty()) return;
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) {
        int tick = 0, id = 1;
        const int len = m_lengthCombo ? m_lengthCombo->currentData().toInt() : 480;
        for (const auto& word : words) {
            core::Note n;
            n.id = id++;
            n.startTick = tick;
            n.lengthTicks = len;
            n.noteNum = 60;
            n.lyric = word;
            notes.push_back(n);
            tick += len;
        }
        m_pianoRoll->setNotes(std::move(notes));
        onNotesChanged();
        return;
    }
    const auto& selected = m_pianoRoll->selectedNoteIds();
    std::vector<core::Note*> targets;
    for (auto& n : notes) {
        if (selected.empty() || selected.count(n.id) > 0) targets.push_back(&n);
    }
    std::stable_sort(targets.begin(), targets.end(),
                     [](const core::Note* a, const core::Note* b) { return a->startTick < b->startTick; });
    const size_t count = std::min(words.size(), targets.size());
    for (size_t i = 0; i < count; ++i) {
        if (!words[i].empty()) targets[i]->lyric = words[i];
    }
    m_pianoRoll->replaceNotes(std::move(notes)); // keeps the selection, to go on editing
    onNotesChanged();
    statusBar()->showMessage(words.size() > count
        ? T("Lyrics written to %1 note(s); %2 left over: select more notes.").arg(count).arg(words.size() - count)
        : T("Lyrics written to %1 note(s).").arg(count));
}

void MainWindow::syncBatchLyrics() {
    const auto& selected = m_pianoRoll->selectedNoteIds();
    if (selected.empty()) {
        // Lyrics typed with nothing selected are meant for the whole layer: keep them.
        if (!m_batchLyricEdit->isModified()) m_batchLyricEdit->clear();
        return;
    }
    std::vector<const core::Note*> notes;
    for (const auto& n : m_pianoRoll->notes()) {
        if (selected.count(n.id) > 0) notes.push_back(&n);
    }
    std::stable_sort(notes.begin(), notes.end(),
                     [](const core::Note* a, const core::Note* b) { return a->startTick < b->startTick; });
    std::vector<std::string> lyrics;
    for (const auto* n : notes) lyrics.push_back(n->lyric);
    m_batchLyricEdit->setText(QString::fromStdString(core::joinLyrics(lyrics)));
    m_batchLyricEdit->setCursorPosition(0);
}

void MainWindow::onOpenSettings() {
    SettingsDialog dlg(m_settings, this);
    if (dlg.exec() != QDialog::Accepted) return;

    m_settings = dlg.settings();
    m_settings.save();
    applySettings();
    if (!scanSingersFolder().isEmpty()) return; // the warning matters more than the summary below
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
    if (m_settings.followPlayhead && !m_minimap->isDragging()) m_pianoRoll->followPlayhead();
}

void MainWindow::onNoteSelected(int noteId) {
    syncInspectorFromNote(noteId);
}

void MainWindow::refreshCrossfades() {
    if (!m_pianoRoll) return;
    const double ticksPerSec = std::max(20.0, m_project.tempo) / 60.0 * core::kTicksPerBeat;
    std::vector<PianoRollWidget::Crossfade> out;
    std::unordered_map<int, PianoRollWidget::NoteAlias> aliases;
    const bool hasVoice = !m_vbCache.isEmpty();
    m_noteTimings.clear();
    for (const auto& t : m_synth.computeNoteTimings(m_project, m_pianoRoll->notes(), m_vbCache)) {
        if (hasVoice) {
            // A note with a VC transition comes twice: the transition, then the note itself.
            auto& a = aliases[t.noteId];
            const QString name = t.sampled ? QString::fromStdString(t.alias) : T("no alias");
            // The folder prefix of multi-pitch banks ("F4_か" in F4/) would fill short notes.
            QString shortName = name;
            const QString prefix = QString::fromStdString(t.wavFile).section('/', 0, 0) + '_';
            if (name.startsWith(prefix) && name.size() > prefix.size()) shortName = name.mid(prefix.size());
            a.label += (a.label.isEmpty() ? QString() : QStringLiteral(" › ")) + shortName;
            a.detail += (a.detail.isEmpty() ? QString() : QStringLiteral("\n")) +
                (t.sampled ? QStringLiteral("%1  (%2)").arg(name, QString::fromStdString(t.wavFile))
                           : T("Not in the voicebank: the built-in vowel sings it"));
            a.missing = a.missing || !t.sampled;
            for (int id : t.tiedNoteIds) aliases[id] = {QStringLiteral("…"), T("Holds %1").arg(name), false};
        }
        auto [timing, added] = m_noteTimings.try_emplace(t.noteId);
        if (added) timing->second.overlapMs = (t.crossfadeInSec > 0.0 ? t.crossfadeInSec : t.overlapSec) * 1000.0;
        timing->second.preutterMs = t.preutterSec * 1000.0;
        // Between a transition and its own syllable there is nothing to edit.
        if (t.prevNoteId < 0 || t.prevNoteId == t.noteId || t.crossfadeInSec <= 0.0) continue;
        PianoRollWidget::Crossfade xf;
        xf.prevNoteId = t.prevNoteId;
        xf.nextNoteId = t.noteId;
        xf.startTick = t.actualStartSec * ticksPerSec;
        xf.endTick = (t.actualStartSec + t.crossfadeInSec) * ticksPerSec;
        xf.explicitLength = t.explicitOverlap;
        out.push_back(xf);
    }
    m_pianoRoll->setCrossfades(std::move(out));
    m_pianoRoll->setNoteAliases(std::move(aliases));
    syncAliasLabel();
    syncTimingFields();
}

void MainWindow::syncAliasLabel() {
    const auto* alias = m_pianoRoll->noteAlias(m_pianoRoll->selectedNoteId());
    m_aliasLabel->setText(alias ? alias->detail : QStringLiteral("–"));
}

void MainWindow::syncTimingFields() {
    const auto* note = m_pianoRoll->findNoteById(m_pianoRoll->selectedNoteId());
    const auto it = note ? m_noteTimings.find(note->id) : m_noteTimings.end();
    const auto show = [&](QDoubleSpinBox* box, const std::optional<double>& value, double automatic) {
        const QSignalBlocker blocker(box);
        box->setEnabled(note != nullptr);
        box->setProperty("autoValue", automatic);
        box->setSpecialValueText(it == m_noteTimings.end() ? T("Auto") : T("Auto (%1 ms)").arg(std::lround(automatic)));
        box->setValue(value ? std::max(*value, box->minimum() + 1.0) : box->minimum());
    };
    const NoteTimingMs timing = it == m_noteTimings.end() ? NoteTimingMs{} : it->second;
    show(m_preutterSpin, note ? note->preUtteranceOverrideMs : std::nullopt, timing.preutterMs);
    show(m_overlapSpin, note ? note->voiceOverlapOverrideMs : std::nullopt, timing.overlapMs);
    const QSignalBlocker blocker(m_stpSpin);
    m_stpSpin->setEnabled(note != nullptr);
    m_stpSpin->setValue(note ? note->stpMs : 0.0);
    for (const QDoubleSpinBox* box : {m_preutterSpin, m_overlapSpin, m_stpSpin}) m_inspectorShown[box] = box->value();
}

void MainWindow::onNotesChanged() {
    pushUndoSnapshot();
    refreshCrossfades();
    syncInspectorFromNote(m_pianoRoll->selectedNoteId());
}

void MainWindow::syncInspectorFromNote(int noteId) {
    syncBatchLyrics();
    syncAliasLabel();
    syncTimingFields();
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
    for (const QSpinBox* box : {m_noteNumSpin, m_lengthSpin, m_intensitySpin, m_velocitySpin, m_modulationSpin}) {
        m_inspectorShown[box] = box->value();
    }
    for (const QDoubleSpinBox* box : {m_portamentoSpin, m_vibratoSpin, m_vibDepthSpin, m_vibPeriodSpin, m_vibFadeInSpin,
                                      m_vibFadeOutSpin, m_vibPhaseSpin, m_vibOffsetSpin, m_vibVolLinkSpin}) {
        m_inspectorShown[box] = box->value();
    }
    m_updatingInspector = false;
}

void MainWindow::onInspectorEdited() {
    if (m_updatingInspector) return;
    const int activeId = m_pianoRoll->selectedNoteId();
    const auto* active = m_pianoRoll->findNoteById(activeId);
    if (!active) return;

    // Only what was edited here is written: the other values of each selected note stay its own,
    // and the rounding of the boxes never alters a note.
    const auto edited = [this](const auto* box) {
        const auto it = m_inspectorShown.find(box);
        return it == m_inspectorShown.end() || std::abs(it->second - box->value()) > 1e-6;
    };
    const auto store = [&](const auto* box, auto& value) {
        if (edited(box)) value = box->value();
    };
    const auto storeTiming = [&](const QDoubleSpinBox* box, std::optional<double>& value) {
        if (!edited(box)) return;
        if (box->value() <= box->minimum()) value.reset();
        else value = std::max(0.0, box->value());
    };
    const std::string lyric = m_lyricEdit->text().toStdString();
    const std::string flags = m_noteFlagsEdit->text().toStdString();
    const bool lyricEdited = lyric != active->lyric;
    const bool flagsEdited = flags != active->flags;

    const auto& selected = m_pianoRoll->selectedNoteIds();
    std::vector<core::Note> notes = m_pianoRoll->notes();
    bool changed = false;
    for (auto& n : notes) {
        if (n.id != activeId && selected.count(n.id) == 0) continue;
        const core::Note before = n;
        // Lyric, pitch and length are the melody: they belong to the active note alone.
        if (n.id == activeId) {
            if (lyricEdited) n.lyric = lyric;
            store(m_noteNumSpin, n.noteNum);
            store(m_lengthSpin, n.lengthTicks);
        }
        store(m_intensitySpin, n.intensity);
        store(m_velocitySpin, n.velocity);
        store(m_modulationSpin, n.modulation);
        if (edited(m_portamentoSpin)) {
            const double port = m_portamentoSpin->value();
            if (n.pitchPoints.size() == 1) {
                n.pbsTimeMs = -port * 0.5;
                n.pitchPoints[0].widthMs = std::max(1.0, port);
            }
            n.portamentoMs = port;
        }
        store(m_vibratoSpin, n.vibratoLengthPct);
        store(m_vibDepthSpin, n.vibratoDepthCents);
        store(m_vibPeriodSpin, n.vibratoPeriodMs);
        store(m_vibFadeInSpin, n.vbrFadeInPct);
        store(m_vibFadeOutSpin, n.vbrFadeOutPct);
        store(m_vibPhaseSpin, n.vbrPhasePct);
        store(m_vibOffsetSpin, n.vbrPitchOffsetPct);
        store(m_vibVolLinkSpin, n.vibratoVolLinkPct);
        if (flagsEdited) n.flags = flags;
        storeTiming(m_preutterSpin, n.preUtteranceOverrideMs);
        storeTiming(m_overlapSpin, n.voiceOverlapOverrideMs);
        store(m_stpSpin, n.stpMs);
        changed = changed || !(n == before);
    }
    if (!changed) return;
    m_pianoRoll->replaceNotes(std::move(notes)); // keeps the selection
    onNotesChanged(); // one undo step for all of them
}

void MainWindow::onNoteAuditionRequested(const core::Note& note) {
    if (m_playing || !m_settings.auditionOnClick) return;
    if (note.lyric == "R" || note.lyric == "r" || note.lyric.empty()) return;
    core::Note preview = note;
    if (core::isContinuationLyric(note.lyric)) {
        // Play the vowel this note is holding.
        std::vector<core::Note> sorted = m_pianoRoll->notes();
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const core::Note& a, const core::Note& b) { return a.startTick < b.startTick; });
        size_t i = 0;
        while (i < sorted.size() && sorted[i].id != note.id) ++i;
        while (core::isTiedToPrevious(sorted, i, m_project.tempo)) --i;
        if (i < sorted.size()) {
            const std::string vowel = core::extractTrailingVowel(sorted[i].lyric);
            preview.lyric = vowel.empty() ? sorted[i].lyric : vowel;
        }
    }
    const auto rendered = m_synth.renderNotePreview(preview, m_project, m_vbCache, 240.0);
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
