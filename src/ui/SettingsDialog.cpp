// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SettingsDialog.hpp"
#include "ui/Translator.hpp"
#include "ui/ColorThemeEditor.hpp"

#include "audio/AudioPlayer.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace utau::ui {

AppSettings AppSettings::load() {
    QSettings qs("utau-rt", "utau-rt");
    AppSettings s;
    s.resamplerMode = qs.value("engine/resamplerMode", 0).toInt();
    s.externalResamplerPath = qs.value("engine/externalResamplerPath").toString();
    s.wavtoolMode = qs.value("engine/wavtoolMode", 0).toInt();
    s.externalWavtoolPath = qs.value("engine/externalWavtoolPath").toString();
    s.f0Method = qs.value("engine/f0Method", 2).toInt();
    s.maxPsolaStretch = qs.value("engine/maxPsolaStretch", 1.5).toDouble();
    // The old key was always written, with 30 as its default: only another value was a choice.
    const double oldMinimum = qs.value("engine/minCrossfadeMs", 30.0).toDouble();
    s.minCrossfadeMs = qs.value("engine/otoCrossfadeFloorMs", oldMinimum == 30.0 ? 0.0 : oldMinimum).toDouble();
    s.noteCacheMb = qs.value("cache/noteMb", 128).toInt();
    s.diskCacheMb = qs.value("cache/diskMb", 300).toInt();
    s.audioDevice = qs.value("audio/device").toString();
    s.streamPrimeSec = qs.value("audio/streamPrimeSec", 1.5).toDouble();
    s.defaultTempo = qs.value("general/defaultTempo", 120.0).toDouble();
    s.defaultFlags = qs.value("general/defaultFlags").toString();
    s.auditionOnClick = qs.value("general/auditionOnClick", true).toBool();
    s.followPlayhead = qs.value("view/followPlayhead", true).toBool();
    s.showMinimap = qs.value("view/minimap", true).toBool();
    s.minimapHeight = std::clamp(qs.value("view/minimapHeight", 64).toInt(), 40, 160);
    s.showAliases = qs.value("view/aliases", true).toBool();
    s.followContinuous = qs.value("view/followContinuous", true).toBool();
    s.envelopeLink = qs.value("edit/envelopeLink", true).toBool();
    s.undoSteps = qs.value("edit/undoSteps", 128).toInt();
    s.autosaveMinutes = qs.value("edit/autosaveMinutes", 0).toInt();
    s.colorTheme = qs.value("ui/colorTheme", QString()).toString() /* empty = automatic */;
    s.language = qs.value("ui/language").toString();
    s.singersDir = qs.value("paths/singersDir").toString();
    s.lastVoicebankDir = qs.value("paths/lastVoicebankDir").toString();
    s.recentProjects = qs.value("files/recentProjects").toStringList();
    return s;
}

void AppSettings::save() const {
    QSettings qs("utau-rt", "utau-rt");
    qs.setValue("engine/resamplerMode", resamplerMode);
    qs.setValue("engine/externalResamplerPath", externalResamplerPath);
    qs.setValue("engine/wavtoolMode", wavtoolMode);
    qs.setValue("engine/externalWavtoolPath", externalWavtoolPath);
    qs.setValue("engine/f0Method", f0Method);
    qs.setValue("engine/maxPsolaStretch", maxPsolaStretch);
    qs.setValue("engine/otoCrossfadeFloorMs", minCrossfadeMs);
    qs.setValue("cache/noteMb", noteCacheMb);
    qs.setValue("cache/diskMb", diskCacheMb);
    qs.setValue("audio/device", audioDevice);
    qs.setValue("audio/streamPrimeSec", streamPrimeSec);
    qs.setValue("general/defaultTempo", defaultTempo);
    qs.setValue("general/defaultFlags", defaultFlags);
    qs.setValue("general/auditionOnClick", auditionOnClick);
    qs.setValue("view/followPlayhead", followPlayhead);
    qs.setValue("view/minimap", showMinimap);
    qs.setValue("view/minimapHeight", minimapHeight);
    qs.setValue("view/aliases", showAliases);
    qs.setValue("view/followContinuous", followContinuous);
    qs.setValue("edit/envelopeLink", envelopeLink);
    qs.setValue("edit/undoSteps", undoSteps);
    qs.setValue("edit/autosaveMinutes", autosaveMinutes);
    qs.setValue("ui/colorTheme", colorTheme);
    qs.setValue("ui/language", language);
    qs.setValue("paths/singersDir", singersDir);
    qs.setValue("paths/lastVoicebankDir", lastVoicebankDir);
    qs.setValue("files/recentProjects", recentProjects);
}

void AppSettings::addRecentProject(const QString& path) {
    if (path.isEmpty()) return;
    recentProjects.removeAll(path);
    recentProjects.prepend(path);
    while (recentProjects.size() > 8) {
        recentProjects.removeLast();
    }
}

SettingsDialog::SettingsDialog(const AppSettings& current, QWidget* parent)
    : QDialog(parent), m_base(current) {
    setWindowTitle(T("Settings - UTAU-RT"));
    setMinimumWidth(560);

    auto* root = new QVBoxLayout(this);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(buildAppearanceTab(current), T("Appearance"));
    tabs->addTab(buildRenderingTab(current), T("Rendering"));
    tabs->addTab(buildAudioTab(current), T("Audio"));
    tabs->addTab(buildEditorTab(current), T("Editor"));
    tabs->addTab(buildPathsTab(current), T("Paths"));
    tabs->addTab(buildAdvancedTab(current), T("Advanced"));
    root->addWidget(tabs);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
        m_themeEditor->commit(); // user themes are saved only on OK
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

QWidget* SettingsDialog::buildAppearanceTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* langRow = new QFormLayout();
    m_languageCombo = new QComboBox(page);
    int count = 0;
    const LanguageInfo* langs = languages(count);
    for (int i = 0; i < count; ++i) {
        const QString code = QString::fromUtf8(langs[i].code);
        m_languageCombo->addItem(code.isEmpty() ? T("System") : QString::fromUtf8(langs[i].nativeName), code);
    }
    m_languageCombo->setCurrentIndex(std::max(0, m_languageCombo->findData(current.language)));
    auto* restartNote = new QLabel(T("Applies after restart."), page);
    restartNote->setEnabled(false);
    auto* langLine = new QHBoxLayout();
    langLine->addWidget(m_languageCombo);
    langLine->addWidget(restartNote, 1);
    langRow->addRow(T("Language:"), langLine);
    root->addLayout(langRow);

    m_themeEditor = new ColorThemeEditor(current.colorTheme, page);
    root->addWidget(m_themeEditor, 1);
    return page;
}

QWidget* SettingsDialog::buildRenderingTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* engGroup = new QGroupBox(T("Engine"), page);
    auto* engForm = new QFormLayout(engGroup);

    m_resampCombo = new QComboBox(engGroup);
    m_resampCombo->addItem(T("Tainah (WORLD)"), 0);
    m_resampCombo->addItem(T("world4utau (w4u)"), 3);
    m_resampCombo->addItem(T("macres"), 4);
    m_resampCombo->addItem(T("TD-PSOLA"), 1);
    m_resampCombo->addItem(T("External"), 2);
    m_resampCombo->setCurrentIndex(std::max(0, m_resampCombo->findData(current.resamplerMode)));

    auto* resRow = new QHBoxLayout();
    m_resampPathEdit = new QLineEdit(current.externalResamplerPath, engGroup);
    auto* resBrowse = new QPushButton(T("Browse..."), engGroup);
    resRow->addWidget(m_resampPathEdit, 1);
    resRow->addWidget(resBrowse);
    connect(resBrowse, &QPushButton::clicked, [this]() {
        const QString f = QFileDialog::getOpenFileName(this, T("Select External Resampler"));
        if (!f.isEmpty()) m_resampPathEdit->setText(f);
    });
    auto syncResEnabled = [this, resBrowse]() {
        const bool ext = (m_resampCombo->currentData().toInt() == 2);
        m_resampPathEdit->setEnabled(ext);
        resBrowse->setEnabled(ext);
    };
    connect(m_resampCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), syncResEnabled);
    syncResEnabled();

    m_f0Combo = new QComboBox(engGroup);
    m_f0Combo->addItem(T("DIO (fast)"), 2);
    m_f0Combo->addItem(T("Harvest (accurate)"), 1);
    m_f0Combo->setCurrentIndex(current.f0Method == 1 ? 1 : 0);

    m_wtCombo = new QComboBox(engGroup);
    m_wtCombo->addItem(T("wavtool-yawu (smooth transitions)"), 0);
    m_wtCombo->addItem(T("wavtool-yawu (classic envelopes)"), 2);
    m_wtCombo->addItem(T("External"), 1);
    m_wtCombo->setCurrentIndex(std::max(0, m_wtCombo->findData(current.wavtoolMode)));

    auto* wtRow = new QHBoxLayout();
    m_wtPathEdit = new QLineEdit(current.externalWavtoolPath, engGroup);
    auto* wtBrowse = new QPushButton(T("Browse..."), engGroup);
    wtRow->addWidget(m_wtPathEdit, 1);
    wtRow->addWidget(wtBrowse);
    connect(wtBrowse, &QPushButton::clicked, [this]() {
        const QString f = QFileDialog::getOpenFileName(this, T("Select External Wavtool"));
        if (!f.isEmpty()) m_wtPathEdit->setText(f);
    });
    auto syncWtEnabled = [this, wtBrowse]() {
        const bool ext = (m_wtCombo->currentData().toInt() == 1);
        m_wtPathEdit->setEnabled(ext);
        wtBrowse->setEnabled(ext);
    };
    connect(m_wtCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), syncWtEnabled);
    syncWtEnabled();

    engForm->addRow(T("Resampler:"), m_resampCombo);
    engForm->addRow(T("Path:"), resRow);
    engForm->addRow(T("F0 method:"), m_f0Combo);
    engForm->addRow(T("Wavtool:"), m_wtCombo);
    engForm->addRow(T("Path:"), wtRow);
    root->addWidget(engGroup);

    auto* stretchGroup = new QGroupBox(T("Notes"), page);
    auto* stretchForm = new QFormLayout(stretchGroup);

    m_maxStretchSpin = new QDoubleSpinBox(stretchGroup);
    m_maxStretchSpin->setRange(0.0, 4.0);
    m_maxStretchSpin->setSingleStep(0.1);
    m_maxStretchSpin->setDecimals(2);
    m_maxStretchSpin->setSuffix(" x");
    m_maxStretchSpin->setSpecialValueText(T("No limit"));
    m_maxStretchSpin->setValue(std::clamp(current.maxPsolaStretch, 0.0, 4.0));
    m_maxStretchSpin->setToolTip(T("Longer stretches use Tainah."));

    m_minCrossfadeSpin = new QDoubleSpinBox(stretchGroup);
    m_minCrossfadeSpin->setRange(0.0, 120.0);
    m_minCrossfadeSpin->setSingleStep(5.0);
    m_minCrossfadeSpin->setDecimals(0);
    m_minCrossfadeSpin->setSuffix(" ms");
    m_minCrossfadeSpin->setSpecialValueText(T("From oto.ini"));
    m_minCrossfadeSpin->setValue(std::clamp(current.minCrossfadeMs, 0.0, 120.0));
    m_minCrossfadeSpin->setToolTip(T("Lengthens overlaps of the oto.ini that are shorter than this."));

    stretchForm->addRow(T("PSOLA stretch limit:"), m_maxStretchSpin);
    stretchForm->addRow(T("Min crossfade:"), m_minCrossfadeSpin);
    root->addWidget(stretchGroup);

    auto* wineLabel = new QLabel(
        !QStandardPaths::findExecutable("wine").isEmpty() ? T("Wine found: .exe tools work.")
                                                          : T("Wine not found: Linux tools only."),
        page);
    wineLabel->setEnabled(false);
    root->addWidget(wineLabel);
    root->addStretch(1);
    return page;
}

QWidget* SettingsDialog::buildAdvancedTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* cacheGroup = new QGroupBox(T("Cache"), page);
    auto* cacheForm = new QFormLayout(cacheGroup);

    m_noteCacheSpin = new QSpinBox(cacheGroup);
    m_noteCacheSpin->setRange(16, 2048);
    m_noteCacheSpin->setSuffix(" MB");
    m_noteCacheSpin->setValue(std::clamp(current.noteCacheMb, 16, 2048));


    m_diskCacheSpin = new QSpinBox(cacheGroup);
    m_diskCacheSpin->setRange(16, 8192);
    m_diskCacheSpin->setSuffix(" MB");
    m_diskCacheSpin->setValue(std::clamp(current.diskCacheMb, 16, 8192));


    cacheForm->addRow(T("Notes (memory):"), m_noteCacheSpin);
    cacheForm->addRow(T("Analysis (disk):"), m_diskCacheSpin);
    root->addWidget(cacheGroup);
    root->addStretch(1);
    return page;
}

QWidget* SettingsDialog::buildAudioTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* outGroup = new QGroupBox(T("Playback"), page);
    auto* outForm = new QFormLayout(outGroup);

    m_deviceCombo = new QComboBox(outGroup);
    m_deviceCombo->addItem(T("System default"), QString());
    for (const std::string& name : audio::AudioPlayer::outputDevices()) {
        m_deviceCombo->addItem(QString::fromStdString(name), QString::fromStdString(name));
    }
    // Keep a saved device that is currently unplugged selectable, so opening Settings never drops it.
    if (!current.audioDevice.isEmpty() && m_deviceCombo->findData(current.audioDevice) < 0) {
        m_deviceCombo->addItem(current.audioDevice + T(" (not found)"), current.audioDevice);
    }
    m_deviceCombo->setCurrentIndex(std::max(0, m_deviceCombo->findData(current.audioDevice)));

    m_primeSpin = new QDoubleSpinBox(outGroup);
    m_primeSpin->setRange(0.3, 4.0);
    m_primeSpin->setSingleStep(0.1);
    m_primeSpin->setDecimals(1);
    m_primeSpin->setSuffix(" s");
    m_primeSpin->setValue(std::clamp(current.streamPrimeSec, 0.3, 4.0));
    m_primeSpin->setToolTip(T("Higher: fewer dropouts, slower start."));

    outForm->addRow(T("Device:"), m_deviceCombo);
    outForm->addRow(T("Pre-buffer:"), m_primeSpin);
    root->addWidget(outGroup);
    root->addStretch(1);
    return page;
}

QWidget* SettingsDialog::buildEditorTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* genGroup = new QGroupBox(T("Defaults"), page);
    auto* genForm = new QFormLayout(genGroup);

    m_defaultTempoSpin = new QDoubleSpinBox(genGroup);
    m_defaultTempoSpin->setRange(30.0, 300.0);
    m_defaultTempoSpin->setDecimals(1);
    m_defaultTempoSpin->setValue(current.defaultTempo);

    m_defaultFlagsEdit = new QLineEdit(current.defaultFlags, genGroup);
    m_auditionCheck = new QCheckBox(T("Play notes on click"), genGroup);
    m_auditionCheck->setChecked(current.auditionOnClick);

    genForm->addRow(T("Tempo (BPM):"), m_defaultTempoSpin);
    genForm->addRow(T("Flags:"), m_defaultFlagsEdit);
    genForm->addRow("", m_auditionCheck);
    root->addWidget(genGroup);

    auto* histGroup = new QGroupBox(T("History"), page);
    auto* histForm = new QFormLayout(histGroup);

    m_undoSpin = new QSpinBox(histGroup);
    m_undoSpin->setRange(16, 512);
    m_undoSpin->setValue(std::clamp(current.undoSteps, 16, 512));

    m_autosaveSpin = new QSpinBox(histGroup);
    m_autosaveSpin->setRange(0, 60);
    m_autosaveSpin->setSuffix(" min");
    m_autosaveSpin->setSpecialValueText(T("Off"));
    m_autosaveSpin->setValue(std::clamp(current.autosaveMinutes, 0, 60));
    m_autosaveSpin->setToolTip(T("Saves a recovery copy; the project file is not changed."));

    histForm->addRow(T("Undo steps:"), m_undoSpin);
    histForm->addRow(T("Autosave:"), m_autosaveSpin);
    root->addWidget(histGroup);
    root->addStretch(1);
    return page;
}

QWidget* SettingsDialog::buildPathsTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* pathsGroup = new QGroupBox(T("Folders"), page);
    auto* pathsForm = new QFormLayout(pathsGroup);

    auto* singersRow = new QHBoxLayout();
    m_singersDirEdit = new QLineEdit(current.singersDir, pathsGroup);

    auto* singersBrowse = new QPushButton(T("Browse..."), pathsGroup);
    singersRow->addWidget(m_singersDirEdit, 1);
    singersRow->addWidget(singersBrowse);
    connect(singersBrowse, &QPushButton::clicked, [this]() {
        const QString d = QFileDialog::getExistingDirectory(this, T("Select Singers Folder"));
        if (!d.isEmpty()) m_singersDirEdit->setText(d);
    });

    pathsForm->addRow(T("Singers:"), singersRow);
    root->addWidget(pathsGroup);
    root->addStretch(1);
    return page;
}

AppSettings SettingsDialog::settings() const {
    AppSettings out = m_base;
    out.resamplerMode = m_resampCombo->currentData().toInt();
    out.externalResamplerPath = m_resampPathEdit->text().trimmed();
    out.wavtoolMode = m_wtCombo->currentData().toInt();
    out.externalWavtoolPath = m_wtPathEdit->text().trimmed();
    out.f0Method = m_f0Combo->currentData().toInt();
    out.maxPsolaStretch = m_maxStretchSpin->value();
    out.minCrossfadeMs = m_minCrossfadeSpin->value();
    out.noteCacheMb = m_noteCacheSpin->value();
    out.diskCacheMb = m_diskCacheSpin->value();
    out.audioDevice = m_deviceCombo->currentData().toString();
    out.streamPrimeSec = m_primeSpin->value();
    out.defaultTempo = m_defaultTempoSpin->value();
    out.defaultFlags = m_defaultFlagsEdit->text().trimmed();
    out.auditionOnClick = m_auditionCheck->isChecked();
    out.undoSteps = m_undoSpin->value();
    out.autosaveMinutes = m_autosaveSpin->value();
    out.colorTheme = m_themeEditor->activeThemeName();
    out.language = m_languageCombo->currentData().toString();
    out.singersDir = m_singersDirEdit->text().trimmed();
    return out;
}

} // namespace utau::ui
