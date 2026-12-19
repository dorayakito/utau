// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QSpinBox;

namespace utau::ui {

class ColorThemeEditor;

struct AppSettings {
    // Engine
    int resamplerMode = 0; // 0 = Tainah, 1 = Builtin TD-PSOLA, 2 = External, 3 = world4utau, 4 = macres
    QString externalResamplerPath;
    int wavtoolMode = 0;   // 0 = Smooth, 1 = External, 2 = Classic
    QString externalWavtoolPath;
    int f0Method = 2;      // 2 = DIO (fast), 1 = Harvest (accurate)
    double maxPsolaStretch = 1.5; ///< PSOLA stretch ceiling; above it the note uses Tainah. 0 = no limit
    double minCrossfadeMs = 0.0; ///< Lengthens shorter oto.ini overlaps up to this; 0 = use the oto.ini as it is
    int noteCacheMb = 128;        ///< Memory budget for rendered notes
    int diskCacheMb = 300;        ///< Disk budget for the voice analysis cache

    // Audio
    QString audioDevice;          ///< Output device name; empty = system default
    double streamPrimeSec = 1.5;  ///< Rendered audio required before playback starts

    // Editor
    double defaultTempo = 120.0;
    QString defaultFlags;
    bool auditionOnClick = true;
    bool followPlayhead = true;
    bool followContinuous = true; ///< Smooth scrolling instead of page flips
    bool showMinimap = true;
    int minimapHeight = 64;
    bool showAliases = true;
    bool envelopeLink = true;
    int undoSteps = 128;          ///< Undo history depth
    int autosaveMinutes = 0;      ///< 0 = autosave off

    // Colors
    QString colorTheme = "UTAU-RT"; ///< Piano roll theme name (see ColorThemeEditor)
    QString language;               ///< "" = system, "en", "pt_BR", "ja" (applied at startup)

    // Paths
    QString singersDir;
    QString lastVoicebankDir;
    QStringList recentProjects;

    static AppSettings load();
    void save() const;
    void addRecentProject(const QString& path);
};

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(const AppSettings& current, QWidget* parent = nullptr);
    AppSettings settings() const;

private:
    QWidget* buildRenderingTab(const AppSettings& current);
    QWidget* buildAdvancedTab(const AppSettings& current);
    QWidget* buildAppearanceTab(const AppSettings& current);
    QWidget* buildAudioTab(const AppSettings& current);
    QWidget* buildEditorTab(const AppSettings& current);
    QWidget* buildPathsTab(const AppSettings& current);

    AppSettings m_base;

    // Engine
    QComboBox* m_resampCombo = nullptr;
    QLineEdit* m_resampPathEdit = nullptr;
    QComboBox* m_wtCombo = nullptr;
    QLineEdit* m_wtPathEdit = nullptr;
    QComboBox* m_f0Combo = nullptr;
    QDoubleSpinBox* m_maxStretchSpin = nullptr;
    QDoubleSpinBox* m_minCrossfadeSpin = nullptr;
    QSpinBox* m_noteCacheSpin = nullptr;
    QSpinBox* m_diskCacheSpin = nullptr;

    // Audio
    QComboBox* m_deviceCombo = nullptr;
    QDoubleSpinBox* m_primeSpin = nullptr;

    // Editor
    QDoubleSpinBox* m_defaultTempoSpin = nullptr;
    QLineEdit* m_defaultFlagsEdit = nullptr;
    QCheckBox* m_auditionCheck = nullptr;
    QSpinBox* m_undoSpin = nullptr;
    QSpinBox* m_autosaveSpin = nullptr;

    // Paths
    QLineEdit* m_singersDirEdit = nullptr;

    // Colors
    ColorThemeEditor* m_themeEditor = nullptr;
    QComboBox* m_languageCombo = nullptr;
};

} // namespace utau::ui
