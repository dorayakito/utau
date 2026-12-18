#include "ui/SettingsDialog.hpp"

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
#include <QStandardPaths>
#include <QVBoxLayout>

namespace utau::ui {

AppSettings AppSettings::load() {
    QSettings qs("utau-rt", "utau-rt");
    AppSettings s;
    s.resamplerMode = qs.value("engine/resamplerMode", 0).toInt();
    s.externalResamplerPath = qs.value("engine/externalResamplerPath").toString();
    s.wavtoolMode = qs.value("engine/wavtoolMode", 0).toInt();
    s.externalWavtoolPath = qs.value("engine/externalWavtoolPath").toString();
    s.f0Method = qs.value("engine/f0Method", 2).toInt();
    s.defaultTempo = qs.value("general/defaultTempo", 120.0).toDouble();
    s.defaultFlags = qs.value("general/defaultFlags").toString();
    s.auditionOnClick = qs.value("general/auditionOnClick", true).toBool();
    s.followPlayhead = qs.value("view/followPlayhead", true).toBool();
    s.envelopeLink = qs.value("edit/envelopeLink", true).toBool();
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
    qs.setValue("general/defaultTempo", defaultTempo);
    qs.setValue("general/defaultFlags", defaultFlags);
    qs.setValue("general/auditionOnClick", auditionOnClick);
    qs.setValue("view/followPlayhead", followPlayhead);
    qs.setValue("edit/envelopeLink", envelopeLink);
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
    setMinimumWidth(520);

    auto* root = new QVBoxLayout(this);

    // Engine Group
    auto* engGroup = new QGroupBox("Synthesis Engine (Resampler & Wavtool)", this);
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

    // General & Paths Group
    auto* genGroup = new QGroupBox("General & Paths", this);
    auto* genForm = new QFormLayout(genGroup);

    m_defaultTempoSpin = new QDoubleSpinBox(genGroup);
    m_defaultTempoSpin->setRange(30.0, 300.0);
    m_defaultTempoSpin->setDecimals(1);
    m_defaultTempoSpin->setValue(current.defaultTempo);

    m_defaultFlagsEdit = new QLineEdit(current.defaultFlags, genGroup);
    m_defaultFlagsEdit->setPlaceholderText("e.g. g0B0");

    m_auditionCheck = new QCheckBox("Audition notes on click / pitch drag", genGroup);
    m_auditionCheck->setChecked(current.auditionOnClick);

    auto* singersRow = new QHBoxLayout();
    m_singersDirEdit = new QLineEdit(current.singersDir, genGroup);
    m_singersDirEdit->setPlaceholderText("Default (cantores/)");
    auto* singersBrowse = new QPushButton("Browse...", genGroup);
    singersRow->addWidget(m_singersDirEdit, 1);
    singersRow->addWidget(singersBrowse);
    connect(singersBrowse, &QPushButton::clicked, [this]() {
        const QString d = QFileDialog::getExistingDirectory(this, "Select Singers Folder");
        if (!d.isEmpty()) m_singersDirEdit->setText(d);
    });

    genForm->addRow("Default Tempo (BPM):", m_defaultTempoSpin);
    genForm->addRow("Default Global Flags:", m_defaultFlagsEdit);
    genForm->addRow("Singers Folder:", singersRow);
    genForm->addRow("", m_auditionCheck);
    root->addWidget(genGroup);

    const bool hasWine = !QStandardPaths::findExecutable("wine").isEmpty();
    auto* wineLabel = new QLabel(
        hasWine ? "Wine detected: Windows (.exe) resamplers and wavtools are supported."
                : "Note: 'wine' not found on PATH; only native Linux binaries can run.",
        this);
    wineLabel->setWordWrap(true);
    root->addWidget(wineLabel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

AppSettings SettingsDialog::settings() const {
    AppSettings out = m_base;
    out.resamplerMode = m_resampCombo->currentData().toInt();
    out.externalResamplerPath = m_resampPathEdit->text().trimmed();
    out.wavtoolMode = m_wtCombo->currentData().toInt();
    out.externalWavtoolPath = m_wtPathEdit->text().trimmed();
    out.f0Method = m_f0Combo->currentData().toInt();
    out.defaultTempo = m_defaultTempoSpin->value();
    out.defaultFlags = m_defaultFlagsEdit->text().trimmed();
    out.auditionOnClick = m_auditionCheck->isChecked();
    out.singersDir = m_singersDirEdit->text().trimmed();
    return out;
}

} // namespace utau::ui
