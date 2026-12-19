// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <unordered_set>
#include <unordered_map>
#include "audio/CrossfadeTools.hpp"
#include "audio/AudioPlayer.hpp"
#include "audio/SynthEngine.hpp"
#include "audio/VoicebankCache.hpp"
#include "core/Models.hpp"
#include "core/UtauPlugin.hpp"
#include "ui/SettingsDialog.hpp"

#include <QMainWindow>

#include <memory>
#include <atomic>
#include <thread>
#include <vector>

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QHBoxLayout;
class QAction;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QProgressBar;
class QSpinBox;
class QTabWidget;
class QTimer;
class RenderProgressOverlay;

namespace utau::core {
class OnnxModel;
}

namespace utau::core::autopitch {
struct Curve;
}

namespace utau::ui {

class FeatureManager;

class OtoEditorWidget;
class MinimapWidget;
class PianoRollWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;

private slots:
    void onNewProject();
    void onOpenUst();
    void onImportUstx();
    void onSaveUst();
    void onSaveUstAs();
    void onAutosave();
    void onExportWav();
    void onLoadOtoIni();
    void onLoadVoicebankDir();
    void onOpenSettings();
    void onUndo();
    void onRedo();
    void onPlayToggle();
    void onStop();
    void onPause();
    void onPlaybackTick();
    void onNoteSelected(int noteId);
    void onNotesChanged();
    void onInspectorEdited();
    void onOtoItemClicked(QListWidgetItem* item);
    void onOtoItemActivated(QListWidgetItem* item);
    void onOtoEntryEdited(const core::OtoEntry& updated);
    void onOtoAuditionRequested(const core::OtoEntry& entry);
    void onOtoSaveRequested();
    void onNoteAuditionRequested(const core::Note& note);
    void onKeyAuditionRequested(int midiNote);

private:
    void setupMenuBar();
    void buildFileMenu();
    void buildEditMenu();
    void buildViewMenu();
    void buildToolsMenu();
    void buildHelpMenu();
    void setupToolBar();
    void buildToolBarRow1(QWidget* headerWidget, QHBoxLayout* row1);
    void buildToolBarRow2(QWidget* headerWidget, QHBoxLayout* row2);
    void setupCentralUi();
    QWidget* buildLaneBar(QWidget* parent);
    /// Lists in the lane selector the flags the current resampler understands.
    void rebuildFlagLanes();
    QWidget* buildSidePanel();
    QGroupBox* createLayersPanel(QWidget* parent);
    void onLayerContextMenu(const QPoint& pos);
    void onLayerDoubleClicked(QListWidgetItem* item);
    bool chooseLayerColor(int idx); ///< Opens the color picker; true if the color changed
    void setupShortcuts();
    void applySettings();
    void loadDemoProject();
    void openUstPath(const QString& path);
    bool saveUstToPath(const QString& path);
    bool maybeSaveChanges();
    void setDirty(bool dirty);
    void updateWindowTitle();
    void refreshRecentMenu();
    void syncInspectorFromNote(int noteId);
    void pushUndoSnapshot();
    void resetHistory();
    void applyProjectToUi();
    void restoreHistoryState(core::Project state);
    void refreshOtoList();
    /// Fills the singer list. Returns a warning, also shown, if the chosen folder has no UTAU voicebank.
    QString scanSingersFolder();
    void loadVoicebankDirectory(const QString& dir);
    void applyMode2PointsToSelected();
    void clearPitchOnSelected();
    /// The classic UTAU envelope buttons. They act on the selected notes when there are two or
    /// more, and on the whole layer otherwise.
    enum class EnvelopeTool { Acpt, P2P3, P1P4, Opt, Reset };
    void applyEnvelopeTool(EnvelopeTool tool);
    /// Crossfade lengths of the same notes; `onlyNoteId` limits it to the crossfade into that note
    /// (or to the selection it is part of).
    void changeCrossfades(audio::CrossfadeLength mode, double value, int onlyNoteId = -1);
    void applyEnvelopePreset(audio::EnvelopePreset preset);
    void fillCrossfadeMenu(QMenu* menu, int onlyNoteId = -1);
    QString crossfadeSummary(const std::vector<core::Note>& notes, const std::unordered_set<int>& selected);
    std::uint64_t cacheUsageBytes() const;
    void clearAllCaches();
    void applyBatchLyrics();
    void syncBatchLyrics(); ///< Shows the lyrics of the selected notes in the Lyric field
    void syncActiveTrackFromRoll();
    void switchActiveTrack(int index);
    void refreshLayersList();
    void updateGhostTracks();
    void syncAliasLabel();
    void syncTimingFields(); ///< Preutterance, overlap and STP of the selected note
    void refreshCrossfades();
    void showVoicebankProfile();
    void refreshPluginsMenu();
    void buildFeaturesMenu();
    void refreshFeaturesMenu();
    void runHarmonyGenerator();
    void runAutoPitch();
    /// Lets the user shape the predicted curve, previewing it on the piano roll, and applies it.
    void refineAutoPitch(const core::autopitch::Curve& curve, double tempo);
    void runUtauPlugin(const core::UtauPluginInfo& plugin);
    void openPrefixMapDialog();
    void stopRenderThread();
    void haltPlayback();
    int currentPlaybackTick() const;
    void setupRenderProgressBar();
    void updateRenderProgress();

    core::Project m_project;
    core::Voicebank m_voicebank;
    std::string m_otoFilePath;
    QString m_currentUstPath;
    bool m_isDirty = false;
    AppSettings m_settings;

    audio::VoicebankCache m_vbCache;
    audio::SynthEngine m_synth;
    audio::AudioPlayer m_player;

    QMenu* m_recentMenu = nullptr;
    QMenu* m_pluginsMenu = nullptr;
    FeatureManager* m_features = nullptr;
    QMenu* m_featuresMenu = nullptr;
    /// AutoPitch model, loaded on first use (by the worker thread) and kept for later runs.
    std::shared_ptr<std::unique_ptr<core::OnnxModel>> m_autoPitchModel;
    bool m_autoPitchRunning = false;
    QTabWidget* m_tabs = nullptr;
    PianoRollWidget* m_pianoRoll = nullptr;
    MinimapWidget* m_minimap = nullptr;
    OtoEditorWidget* m_otoEditor = nullptr;
    QTimer* m_playTimer = nullptr;
    QTimer* m_autosaveTimer = nullptr;
    bool m_playing = false;
    int m_playStartTick = 0;
    std::atomic<bool> m_renderCancel{false};
    std::thread m_renderThread;
    audio::RenderProgress m_renderProgress; ///< Written by the render thread, polled by the UI
    RenderProgressOverlay* m_renderOverlay = nullptr;
    QTimer* m_renderBarHideTimer = nullptr;

    std::vector<core::Project> m_undoStack;
    std::vector<core::Project> m_redoStack;
    core::Project m_lastCommitted; ///< Last state recorded in history (diff base for the next step)
    bool m_applyingHistory = false;

    QLabel* m_vbIconLabel = nullptr;
    QComboBox* m_toolCombo = nullptr;
    QComboBox* m_paramCombo = nullptr;
    QDoubleSpinBox* m_bpmSpin = nullptr;
    QComboBox* m_snapCombo = nullptr;
    QComboBox* m_lengthCombo = nullptr;
    QLineEdit* m_batchLyricEdit = nullptr;
    QCheckBox* m_mode2Check = nullptr;
    QLineEdit* m_globalFlagsEdit = nullptr;

    QLineEdit* m_lyricEdit = nullptr;
    QLabel* m_aliasLabel = nullptr;
    QDoubleSpinBox* m_preutterSpin = nullptr;
    QDoubleSpinBox* m_overlapSpin = nullptr;
    QDoubleSpinBox* m_stpSpin = nullptr;
    QAction* m_minimapAct = nullptr;
    struct NoteTimingMs { double preutterMs = 0.0, overlapMs = 0.0; };
    std::unordered_map<int, NoteTimingMs> m_noteTimings; ///< What each note is rendered with
    QSpinBox* m_noteNumSpin = nullptr;
    QSpinBox* m_lengthSpin = nullptr;
    QSpinBox* m_intensitySpin = nullptr;
    QSpinBox* m_velocitySpin = nullptr;
    QSpinBox* m_modulationSpin = nullptr;
    QDoubleSpinBox* m_portamentoSpin = nullptr;
    QDoubleSpinBox* m_vibratoSpin = nullptr;      ///< Length (% of the note tail)
    QDoubleSpinBox* m_vibDepthSpin = nullptr;     ///< Depth (cents)
    QDoubleSpinBox* m_vibPeriodSpin = nullptr;    ///< Period (ms)
    QDoubleSpinBox* m_vibFadeInSpin = nullptr;    ///< Fade-in (% of vibrato)
    QDoubleSpinBox* m_vibFadeOutSpin = nullptr;   ///< Fade-out (% of vibrato)
    QDoubleSpinBox* m_vibPhaseSpin = nullptr;     ///< Phase (%)
    QDoubleSpinBox* m_vibOffsetSpin = nullptr;    ///< Pitch offset (% of depth)
    QDoubleSpinBox* m_vibVolLinkSpin = nullptr;   ///< Volume link (-100..100%, OpenUtau volLink)
    QLineEdit* m_noteFlagsEdit = nullptr;

    QListWidget* m_otoList = nullptr;
    QListWidget* m_layersList = nullptr;
    QComboBox* m_singerCombo = nullptr;
    bool m_updatingInspector = false;
    /// Value each inspector box got from the active note; a box that differs was edited by the user.
    std::unordered_map<const QObject*, double> m_inspectorShown;
};

} // namespace utau::ui
