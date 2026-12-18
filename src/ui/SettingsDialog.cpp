#include "ui/SettingsDialog.hpp"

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
    s.minCrossfadeMs = qs.value("engine/minCrossfadeMs", 30.0).toDouble();
    s.noteCacheMb = qs.value("cache/noteMb", 128).toInt();
    s.diskCacheMb = qs.value("cache/diskMb", 300).toInt();
    s.audioDevice = qs.value("audio/device").toString();
    s.streamPrimeSec = qs.value("audio/streamPrimeSec", 1.5).toDouble();
    s.defaultTempo = qs.value("general/defaultTempo", 120.0).toDouble();
    s.defaultFlags = qs.value("general/defaultFlags").toString();
    s.auditionOnClick = qs.value("general/auditionOnClick", true).toBool();
    s.followPlayhead = qs.value("view/followPlayhead", true).toBool();
    s.envelopeLink = qs.value("edit/envelopeLink", true).toBool();
    s.undoSteps = qs.value("edit/undoSteps", 128).toInt();
    s.autosaveMinutes = qs.value("edit/autosaveMinutes", 0).toInt();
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
    qs.setValue("engine/minCrossfadeMs", minCrossfadeMs);
    qs.setValue("cache/noteMb", noteCacheMb);
    qs.setValue("cache/diskMb", diskCacheMb);
    qs.setValue("audio/device", audioDevice);
    qs.setValue("audio/streamPrimeSec", streamPrimeSec);
    qs.setValue("general/defaultTempo", defaultTempo);
    qs.setValue("general/defaultFlags", defaultFlags);
    qs.setValue("general/auditionOnClick", auditionOnClick);
    qs.setValue("view/followPlayhead", followPlayhead);
    qs.setValue("edit/envelopeLink", envelopeLink);
    qs.setValue("edit/undoSteps", undoSteps);
    qs.setValue("edit/autosaveMinutes", autosaveMinutes);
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
    setWindowTitle("Settings - UTAU-RT");
    setMinimumWidth(560);

    auto* root = new QVBoxLayout(this);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(buildEngineTab(current), "Engine");
    tabs->addTab(buildAudioTab(current), "Audio");
    tabs->addTab(buildEditorTab(current), "Editor");
    tabs->addTab(buildPathsTab(current), "Paths");
    root->addWidget(tabs);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

QWidget* SettingsDialog::buildEngineTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* engGroup = new QGroupBox("Synthesis Engine (Resampler & Wavtool)", page);
    auto* engForm = new QFormLayout(engGroup);

    m_resampCombo = new QComboBox(engGroup);
    m_resampCombo->addItem("Tainah Engine (Native WORLD / LGPL-3.0)", 0);
    m_resampCombo->addItem("Built-in TD-PSOLA (.frq)", 1);
    m_resampCombo->addItem("External Executable (ELF or .exe)", 2);
    m_resampCombo->setCurrentIndex(std::clamp(current.resamplerMode, 0, 2));

    auto* resRow = new QHBoxLayout();
    m_resampPathEdit = new QLineEdit(current.externalResamplerPath, engGroup);
    auto* resBrowse = new QPushButton("Browse...", engGroup);
    resRow->addWidget(m_resampPathEdit, 1);
    resRow->addWidget(resBrowse);
    connect(resBrowse, &QPushButton::clicked, [this]() {
        const QString f = QFileDialog::getOpenFileName(this, "Select External Resampler");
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
    m_f0Combo->addItem("DIO (Fast, low latency)", 2);
    m_f0Combo->addItem("Harvest (High accuracy)", 1);
    m_f0Combo->setCurrentIndex(current.f0Method == 1 ? 1 : 0);

    m_wtCombo = new QComboBox(engGroup);
    m_wtCombo->addItem("wavtool-yawu (Native LGPL-3.0 + NCC Crossfade)", 0);
    m_wtCombo->addItem("External Executable (ELF or .exe)", 1);
    m_wtCombo->setCurrentIndex(std::clamp(current.wavtoolMode, 0, 1));

    auto* wtRow = new QHBoxLayout();
    m_wtPathEdit = new QLineEdit(current.externalWavtoolPath, engGroup);
    auto* wtBrowse = new QPushButton("Browse...", engGroup);
    wtRow->addWidget(m_wtPathEdit, 1);
    wtRow->addWidget(wtBrowse);
    connect(wtBrowse, &QPushButton::clicked, [this]() {
        const QString f = QFileDialog::getOpenFileName(this, "Select External Wavtool");
        if (!f.isEmpty()) m_wtPathEdit->setText(f);
    });
    auto syncWtEnabled = [this, wtBrowse]() {
        const bool ext = (m_wtCombo->currentData().toInt() == 1);
        m_wtPathEdit->setEnabled(ext);
        wtBrowse->setEnabled(ext);
    };
    connect(m_wtCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), syncWtEnabled);
    syncWtEnabled();

    engForm->addRow("Resampler:", m_resampCombo);
    engForm->addRow("Resampler Path:", resRow);
    engForm->addRow("Tainah F0 Method:", m_f0Combo);
    engForm->addRow("Wavtool:", m_wtCombo);
    engForm->addRow("Wavtool Path:", wtRow);
    root->addWidget(engGroup);

    auto* stretchGroup = new QGroupBox("Time-stretch", page);
    auto* stretchForm = new QFormLayout(stretchGroup);

    m_maxStretchSpin = new QDoubleSpinBox(stretchGroup);
    m_maxStretchSpin->setRange(0.0, 4.0);
    m_maxStretchSpin->setSingleStep(0.1);
    m_maxStretchSpin->setDecimals(2);
    m_maxStretchSpin->setSuffix(" x");
    m_maxStretchSpin->setSpecialValueText("No limit");
    m_maxStretchSpin->setValue(std::clamp(current.maxPsolaStretch, 0.0, 4.0));
    m_maxStretchSpin->setToolTip(
        "PSOLA repeats grains when it stretches a vowel far beyond its recorded length, which sounds grainy.\n"
        "Notes that need more stretch than this are rendered with Tainah instead. 0 = no limit.");

    m_minCrossfadeSpin = new QDoubleSpinBox(stretchGroup);
    m_minCrossfadeSpin->setRange(5.0, 120.0);
    m_minCrossfadeSpin->setSingleStep(5.0);
    m_minCrossfadeSpin->setDecimals(0);
    m_minCrossfadeSpin->setSuffix(" ms");
    m_minCrossfadeSpin->setValue(std::clamp(current.minCrossfadeMs, 5.0, 120.0));
    m_minCrossfadeSpin->setToolTip("Shortest automatic crossfade between adjacent notes (5 ms anti-click floor always applies).");

    stretchForm->addRow("Max PSOLA stretch:", m_maxStretchSpin);
    stretchForm->addRow("Min automatic crossfade:", m_minCrossfadeSpin);
    root->addWidget(stretchGroup);

    auto* cacheGroup = new QGroupBox("Cache", page);
    auto* cacheForm = new QFormLayout(cacheGroup);

    m_noteCacheSpin = new QSpinBox(cacheGroup);
    m_noteCacheSpin->setRange(16, 2048);
    m_noteCacheSpin->setSuffix(" MB");
    m_noteCacheSpin->setValue(std::clamp(current.noteCacheMb, 16, 2048));
    m_noteCacheSpin->setToolTip("Memory used by rendered notes. Least recently used notes are dropped first.");

    m_diskCacheSpin = new QSpinBox(cacheGroup);
    m_diskCacheSpin->setRange(16, 8192);
    m_diskCacheSpin->setSuffix(" MB");
    m_diskCacheSpin->setValue(std::clamp(current.diskCacheMb, 16, 8192));
    m_diskCacheSpin->setToolTip("Disk used by voice analysis files. Least recently used files are removed past this size.");

    cacheForm->addRow("Rendered notes (memory):", m_noteCacheSpin);
    cacheForm->addRow("Voice analysis (disk):", m_diskCacheSpin);
    root->addWidget(cacheGroup);

    auto* wineLabel = new QLabel(
        !QStandardPaths::findExecutable("wine").isEmpty()
            ? "Wine detected: Windows (.exe) resamplers and wavtools are supported."
            : "Note: 'wine' not found on PATH; only native Linux binaries can run.",
        page);
    wineLabel->setWordWrap(true);
    root->addWidget(wineLabel);
    root->addStretch(1);
    return page;
}

QWidget* SettingsDialog::buildAudioTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* outGroup = new QGroupBox("Playback", page);
    auto* outForm = new QFormLayout(outGroup);

    m_deviceCombo = new QComboBox(outGroup);
    m_deviceCombo->addItem("System default", QString());
    for (const std::string& name : audio::AudioPlayer::outputDevices()) {
        m_deviceCombo->addItem(QString::fromStdString(name), QString::fromStdString(name));
    }
    // Keep a saved device that is currently unplugged selectable, so opening Settings never drops it.
    if (!current.audioDevice.isEmpty() && m_deviceCombo->findData(current.audioDevice) < 0) {
        m_deviceCombo->addItem(current.audioDevice + " (not found)", current.audioDevice);
    }
    m_deviceCombo->setCurrentIndex(std::max(0, m_deviceCombo->findData(current.audioDevice)));

    m_primeSpin = new QDoubleSpinBox(outGroup);
    m_primeSpin->setRange(0.3, 4.0);
    m_primeSpin->setSingleStep(0.1);
    m_primeSpin->setDecimals(1);
    m_primeSpin->setSuffix(" s");
    m_primeSpin->setValue(std::clamp(current.streamPrimeSec, 0.3, 4.0));
    m_primeSpin->setToolTip("Audio rendered ahead before playback starts. Higher = fewer dropouts, more start delay.");

    outForm->addRow("Output device:", m_deviceCombo);
    outForm->addRow("Pre-buffer before play:", m_primeSpin);
    root->addWidget(outGroup);
    root->addStretch(1);
    return page;
}

QWidget* SettingsDialog::buildEditorTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* genGroup = new QGroupBox("Defaults", page);
    auto* genForm = new QFormLayout(genGroup);

    m_defaultTempoSpin = new QDoubleSpinBox(genGroup);
    m_defaultTempoSpin->setRange(30.0, 300.0);
    m_defaultTempoSpin->setDecimals(1);
    m_defaultTempoSpin->setValue(current.defaultTempo);

    m_defaultFlagsEdit = new QLineEdit(current.defaultFlags, genGroup);
    m_defaultFlagsEdit->setPlaceholderText("e.g. g0B0");

    m_auditionCheck = new QCheckBox("Audition notes on click / pitch drag", genGroup);
    m_auditionCheck->setChecked(current.auditionOnClick);

    genForm->addRow("Default Tempo (BPM):", m_defaultTempoSpin);
    genForm->addRow("Default Global Flags:", m_defaultFlagsEdit);
    genForm->addRow("", m_auditionCheck);
    root->addWidget(genGroup);

    auto* histGroup = new QGroupBox("History & Recovery", page);
    auto* histForm = new QFormLayout(histGroup);

    m_undoSpin = new QSpinBox(histGroup);
    m_undoSpin->setRange(16, 512);
    m_undoSpin->setValue(std::clamp(current.undoSteps, 16, 512));
    m_undoSpin->setToolTip("How many edits Undo can step back through.");

    m_autosaveSpin = new QSpinBox(histGroup);
    m_autosaveSpin->setRange(0, 60);
    m_autosaveSpin->setSuffix(" min");
    m_autosaveSpin->setSpecialValueText("Off");
    m_autosaveSpin->setValue(std::clamp(current.autosaveMinutes, 0, 60));
    m_autosaveSpin->setToolTip("Writes a recovery copy of unsaved changes at this interval. The project file itself is not changed.");

    histForm->addRow("Undo steps:", m_undoSpin);
    histForm->addRow("Autosave recovery copy every:", m_autosaveSpin);
    root->addWidget(histGroup);
    root->addStretch(1);
    return page;
}

QWidget* SettingsDialog::buildPathsTab(const AppSettings& current) {
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);

    auto* pathsGroup = new QGroupBox("Folders", page);
    auto* pathsForm = new QFormLayout(pathsGroup);

    auto* singersRow = new QHBoxLayout();
    m_singersDirEdit = new QLineEdit(current.singersDir, pathsGroup);
    m_singersDirEdit->setPlaceholderText("Default (cantores/)");
    auto* singersBrowse = new QPushButton("Browse...", pathsGroup);
    singersRow->addWidget(m_singersDirEdit, 1);
    singersRow->addWidget(singersBrowse);
    connect(singersBrowse, &QPushButton::clicked, [this]() {
        const QString d = QFileDialog::getExistingDirectory(this, "Select Singers Folder");
        if (!d.isEmpty()) m_singersDirEdit->setText(d);
    });

    pathsForm->addRow("Singers Folder:", singersRow);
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
    out.singersDir = m_singersDirEdit->text().trimmed();
    return out;
}

} // namespace utau::ui
