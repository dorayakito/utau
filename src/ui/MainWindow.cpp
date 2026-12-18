#include "ui/MainWindow.hpp"
#include "core/OtoParser.hpp"
#include "core/PitchCurve.hpp"
#include "ui/OtoEditorWidget.hpp"
#include "ui/PianoRollWidget.hpp"
#include "ui/WaveformWidget.hpp"
#include "ui/VoicebankDialogs.hpp"

#include <chrono>
#include <future>

#include <QAction>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QProgressBar>
#include <QMessageBox>
#include <QPixmap>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <filesystem>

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

    statusBar()->showMessage(QString("Ready. Engine: %1 | Press F1 for shortcuts.")
                                 .arg(QString::fromStdString(m_synth.resamplerName())));
    QTimer::singleShot(0, m_pianoRoll, [this]() {
        m_pianoRoll->setFocus(Qt::OtherFocusReason);
    });
}

void MainWindow::setupRenderProgressBar() {
    m_renderBar = new QProgressBar(this);
    m_renderBar->setFixedWidth(170);
    m_renderBar->setFixedHeight(14);
    m_renderBar->setTextVisible(true);
    m_renderBar->setAlignment(Qt::AlignCenter);
    m_renderBar->setFormat("Resampling %v/%m");
    m_renderBar->setStyleSheet(
        "QProgressBar { border: 1px solid #8A94A3; border-radius: 3px; background: #F2F4F7;"
        " color: #1B1F24; font-size: 10px; }"
        "QProgressBar::chunk { background: #00A5E1; border-radius: 2px; }");
    m_renderBar->hide();
    statusBar()->addPermanentWidget(m_renderBar);

    m_renderBarHideTimer = new QTimer(this);
    m_renderBarHideTimer->setSingleShot(true);
    m_renderBarHideTimer->setInterval(700);
    connect(m_renderBarHideTimer, &QTimer::timeout, this, [this]() {
        m_renderBar->hide();
        m_renderProgress.total.store(0, std::memory_order_relaxed);
    });
}

void MainWindow::updateRenderProgress() {
    if (!m_renderBar) return;
    const int total = m_renderProgress.total.load(std::memory_order_relaxed);
    if (total <= 0) {
        if (!m_renderBarHideTimer->isActive()) m_renderBar->hide();
        return;
    }
    const int done = std::clamp(m_renderProgress.done.load(std::memory_order_relaxed), 0, total);
    if (m_renderBar->maximum() != total) m_renderBar->setMaximum(total);
    m_renderBar->setValue(done);
    if (done >= total) {
        m_renderBar->setFormat("Resampled %m notes");
        if (!m_renderBarHideTimer->isActive()) m_renderBarHideTimer->start();
    } else {
        m_renderBarHideTimer->stop();
        m_renderBar->setFormat("Resampling %v/%m");
    }
    m_renderBar->show();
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

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_vbIconLabel && event->type() == QEvent::MouseButtonPress) {
        showVoicebankProfile();
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::showVoicebankProfile() {
    showVoicebankProfileDialog(this, m_voicebank, m_vbIconLabel ? m_vbIconLabel->pixmap() : QPixmap());
}

void MainWindow::applySettings() {
    if (m_playing) onStop(); else stopRenderThread();
    m_synth.setF0Method(m_settings.f0Method);
    if (m_settings.resamplerMode == 2 && !m_settings.externalResamplerPath.isEmpty()) {
        m_synth.setResampler(std::make_shared<audio::ExternalResampler>(m_settings.externalResamplerPath.toStdString()));
    } else if (m_settings.resamplerMode == 1) {
        m_synth.setResampler(std::make_shared<audio::BuiltinResampler>());
    } else {
        m_synth.setResampler(std::make_shared<audio::TainahResampler>());
    }

    if (m_settings.wavtoolMode == 1 && !m_settings.externalWavtoolPath.isEmpty()) {
        m_synth.setWavtool(std::make_shared<audio::ExternalWavtool>(m_settings.externalWavtoolPath.toStdString()));
    } else {
        m_synth.setWavtool(std::make_shared<audio::BuiltinWavtool>());
    }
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
    statusBar()->showMessage(QString("Auto crossfade (ACPT) applied to %1 transition(s).").arg(appliedCount));
}

void MainWindow::resetAllEnvelopes() {
    auto notes = m_pianoRoll->notes();
    for (auto& n : notes) {
        n.envelope = core::Envelope{};
    }
    m_pianoRoll->setNotes(std::move(notes));
    onNotesChanged();
    statusBar()->showMessage("Envelopes reset to default.");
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

void MainWindow::onLoadOtoIni() {
    const QString path = QFileDialog::getOpenFileName(this, "Load oto.ini", QString(), "oto.ini (oto.ini);;INI (*.ini);;All Files (*)");
    if (path.isEmpty()) return;
    if (m_playing) onStop(); else stopRenderThread();

    m_otoFilePath = path.toStdString();
    m_voicebank.rootDir = std::filesystem::path(m_otoFilePath).parent_path().string();
    m_voicebank.entries = core::loadOtoIniFile(m_otoFilePath);
    m_vbCache.setVoicebank(m_voicebank);
    m_synth.clearCache();
    refreshOtoList();
    refreshCrossfades();
    statusBar()->showMessage(QString("Loaded %1 oto.ini entries").arg(m_voicebank.entries.size()));
}

void MainWindow::onLoadVoicebankDir() {
    const QString dir = QFileDialog::getExistingDirectory(this, "Select Voicebank Folder");
    if (dir.isEmpty()) return;
    loadVoicebankDirectory(dir);
}

void MainWindow::scanSingersFolder() {
    if (!m_singerCombo) return;
    namespace fs = std::filesystem;

    std::vector<fs::path> candidates;
    if (!m_settings.singersDir.isEmpty()) {
        candidates.emplace_back(m_settings.singersDir.toStdString());
    }
    candidates.push_back(fs::current_path() / "cantores");
    candidates.push_back(fs::path(QCoreApplication::applicationDirPath().toStdString()).parent_path() / "cantores");
    candidates.push_back(fs::path(QCoreApplication::applicationDirPath().toStdString()) / "cantores");

    fs::path singersDir;
    for (const auto& c : candidates) {
        if (fs::exists(c) && fs::is_directory(c)) {
            singersDir = fs::canonical(c);
            break;
        }
    }

    m_singerCombo->blockSignals(true);
    m_singerCombo->clear();
    m_singerCombo->addItem("(Select Singer)", QString());
    if (!singersDir.empty()) {
        std::vector<fs::path> dirs;
        for (const auto& entry : fs::directory_iterator(singersDir)) {
            if (entry.is_directory()) {
                dirs.push_back(entry.path());
            }
        }
        std::sort(dirs.begin(), dirs.end());
        for (const auto& d : dirs) {
            m_singerCombo->addItem(QString::fromStdString(d.filename().string()),
                                   QString::fromStdString(d.string()));
        }
    }
    m_singerCombo->blockSignals(false);
}

void MainWindow::loadVoicebankDirectory(const QString& dir) {
    if (dir.isEmpty()) return;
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
    statusBar()->showMessage(QString("Voicebank '%1' loaded (%2 entries)")
                                 .arg(QString::fromStdString(m_voicebank.name))
                                 .arg(m_voicebank.entries.size()));
}

void MainWindow::onOpenSettings() {
    SettingsDialog dlg(m_settings, this);
    if (dlg.exec() != QDialog::Accepted) return;

    m_settings = dlg.settings();
    m_settings.save();
    applySettings();
    scanSingersFolder();
    statusBar()->showMessage(QString("Settings saved. Resampler: %1 | Wavtool: %2")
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
        statusBar()->showMessage("No notes to play.");
        return;
    }

    stopRenderThread();
    m_playStartTick = m_pianoRoll->playheadTick();
    if (!m_player.startStream(audio::SynthEngine::kDefaultSampleRate, 2)) {
        QMessageBox::warning(this, "Audio Error", "Failed to initialize audio device (PulseAudio/PipeWire/ALSA).");
        return;
    }

    m_playing = true;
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
    statusBar()->showMessage(QString("Playing (%1)...").arg(QString::fromStdString(m_synth.resamplerName())));
}

int MainWindow::currentPlaybackTick() const {
    const double elapsedSec = static_cast<double>(m_player.currentSample()) / std::max(1, m_player.sampleRate());
    const double beats = elapsedSec * (m_project.tempo / 60.0);
    return m_playStartTick + static_cast<int>(beats * core::kTicksPerBeat);
}

void MainWindow::haltPlayback() {
    m_playing = false;
    m_playTimer->stop();
    stopRenderThread();
    m_player.stop();
    m_renderBarHideTimer->stop();
    m_renderBar->hide();
    m_renderProgress.reset();
}

void MainWindow::onPause() {
    if (!m_playing) return;
    const int tick = currentPlaybackTick(); // read before the device is stopped
    haltPlayback();
    m_playStartTick = tick;
    m_pianoRoll->setPlayheadTick(tick);
    const double sec = tick / static_cast<double>(core::kTicksPerBeat) * 60.0 / std::max(20.0, m_project.tempo);
    statusBar()->showMessage(QString("Paused at %1:%2")
                                 .arg(static_cast<int>(sec) / 60)
                                 .arg(QString::number(std::fmod(sec, 60.0), 'f', 2).rightJustified(5, '0')));
}

void MainWindow::onStop() {
    haltPlayback();
    m_playStartTick = 0;
    m_pianoRoll->setPlayheadTick(0);
    if (m_waveform) m_waveform->setPlayheadSec(-1.0);
    if (m_settings.followPlayhead) m_pianoRoll->followPlayhead(true);
    if (m_waveDirty) refreshWaveform();
    statusBar()->showMessage("Stopped.");
}

void MainWindow::onPlaybackTick() {
    if (!m_player.isPlaying()) {
        onStop();
        return;
    }
    updateRenderProgress();
    m_pianoRoll->setPlayheadTick(currentPlaybackTick());
    if (m_waveform) {
        const double sec = currentPlaybackTick() / static_cast<double>(core::kTicksPerBeat) * 60.0 /
                           std::max(20.0, m_project.tempo);
        m_waveform->setPlayheadSec(sec);
    }
    if (m_settings.followPlayhead) m_pianoRoll->followPlayhead();
}

void MainWindow::onNoteSelected(int noteId) {
    syncInspectorFromNote(noteId);
}

void MainWindow::refreshWaveform() {
    if (!m_waveform) return;
    if (!m_waveDebounce) {
        m_waveDebounce = new QTimer(this);
        m_waveDebounce->setSingleShot(true);
        m_waveDebounce->setInterval(350);
        connect(m_waveDebounce, &QTimer::timeout, this, &MainWindow::startWaveformRender);
        m_wavePoll = new QTimer(this);
        m_wavePoll->setInterval(30);
        connect(m_wavePoll, &QTimer::timeout, this, &MainWindow::pollWaveform);
    }
    // Transition markers come from the same schedule the renderer uses, all layers.
    syncActiveTrackFromRoll();
    std::vector<double> onsets;
    std::vector<WaveformWidget::Band> bands;
    for (const auto& track : m_project.tracks) {
        for (const auto& t : m_synth.computeNoteTimings(m_project, track.notes, m_vbCache)) {
            onsets.push_back(t.actualStartSec);
            if (t.prevNoteId >= 0 && t.crossfadeInSec > 0.0) {
                bands.push_back({t.actualStartSec, t.actualStartSec + t.crossfadeInSec});
            }
        }
    }
    m_waveform->setTransitions(std::move(onsets), std::move(bands));
    m_waveDebounce->start();
}

void MainWindow::startWaveformRender() {
    if (m_playing || m_waveFuture.valid()) {
        m_waveDirty = true; // playback owns the voicebank now; re-render when it is free
        return;
    }
    m_waveDirty = false;
    const core::Project snap = m_project;
    m_waveFuture = std::async(std::launch::async, [this, snap]() {
        return m_synth.renderProject(snap, m_vbCache);
    });
    m_wavePoll->start();
}

void MainWindow::pollWaveform() {
    if (!m_waveFuture.valid() || m_waveFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    m_wavePoll->stop();
    const audio::RenderResult res = m_waveFuture.get();

    // Downsample to a fixed number of columns, keeping the loudest signed sample per column.
    constexpr size_t kColumns = 2048;
    const size_t ch = static_cast<size_t>(std::max(1, res.channels));
    const size_t frames = res.samples.size() / ch;
    std::vector<float> cols(kColumns, 0.0f);
    if (frames > 0) {
        for (size_t c = 0; c < kColumns; ++c) {
            const size_t a = c * frames / kColumns;
            const size_t b = std::max(a + 1, (c + 1) * frames / kColumns);
            float best = 0.0f;
            for (size_t f = a; f < b && f < frames; ++f) {
                float v = 0.0f;
                for (size_t k = 0; k < ch; ++k) v += res.samples[f * ch + k];
                v /= static_cast<float>(ch);
                if (std::abs(v) > std::abs(best)) best = v;
            }
            cols[c] = best;
        }
    }
    const double totalSec = frames / static_cast<double>(std::max(1, res.sampleRate));
    m_waveform->setWaveform(std::move(cols), totalSec);
    if (m_waveDirty && !m_playing) startWaveformRender();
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
    refreshWaveform();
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
    m_vibratoSpin->setEnabled(hasNote);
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
    updated.flags = m_noteFlagsEdit->text().toStdString();

    m_pianoRoll->updateNote(updated);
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
        statusBar()->showMessage("Saved oto.ini and applied changes to voicebank and Piano Roll.");
    } else {
        QMessageBox::warning(this, "Save Error", "Could not write one or more oto.ini files.");
    }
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

void MainWindow::refreshPluginsMenu() {
    if (!m_pluginsMenu) return;
    m_pluginsMenu->clear();

    const QString appPlugins = QCoreApplication::applicationDirPath() + "/plugins";
    const QString userPlugins = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/plugins";
    std::error_code ec;
    std::filesystem::create_directories(userPlugins.toStdString(), ec);

    const auto plugins = core::discoverUtauPlugins({appPlugins.toStdString(), userPlugins.toStdString()});
    if (plugins.empty()) {
        QAction* emptyAct = m_pluginsMenu->addAction("(No plugins found in plugins/)");
        emptyAct->setEnabled(false);
    } else {
        for (const auto& plug : plugins) {
            m_pluginsMenu->addAction(QString::fromStdString(plug.name), this, [this, plug]() {
                runUtauPlugin(plug);
            });
        }
    }
    m_pluginsMenu->addSeparator();
    m_pluginsMenu->addAction("Open User Plugins Folder", this, [userPlugins]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(userPlugins));
    });
    m_pluginsMenu->addAction("Reload Plugins", this, &MainWindow::refreshPluginsMenu);
}

void MainWindow::runUtauPlugin(const core::UtauPluginInfo& plugin) {
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) {
        statusBar()->showMessage("No notes for plugin.");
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

    const auto tmpFile = std::filesystem::temp_directory_path() / "utau_rt_plugin_tmp.ust";
    const auto cacheDir = std::filesystem::temp_directory_path() / "utau_rt_cache";
    std::error_code ec;
    std::filesystem::create_directories(cacheDir, ec);

    std::string err;
    if (!core::writePluginTempUst(tmpFile.string(), m_project, sorted, targetIndices,
                                  m_voicebank.rootDir, cacheDir.string(), plugin.ustVersion, &err)) {
        QMessageBox::warning(this, "Plugin Error", QString::fromStdString(err));
        return;
    }

    if (!core::executeUtauPlugin(plugin, tmpFile.string(), &err)) {
        QMessageBox::warning(this, "Plugin Execution Error", QString::fromStdString(err));
        return;
    }

    if (!core::applyPluginTempUst(tmpFile.string(), sorted, targetIndices, &err)) {
        QMessageBox::warning(this, "Plugin Output Error", QString::fromStdString(err));
        return;
    }

    m_pianoRoll->setNotes(std::move(sorted));
    onNotesChanged();
    statusBar()->showMessage(QString("Plugin '%1' applied.").arg(QString::fromStdString(plugin.name)));
}

void MainWindow::openPrefixMapDialog() {
    if (m_playing) onStop(); else stopRenderThread();
    if (showPrefixMapDialog(this, m_voicebank, m_vbCache)) {
        m_synth.clearCache();
        statusBar()->showMessage("Prefix map saved and applied.");
    }
}

} // namespace utau::ui
