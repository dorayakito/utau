// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/HarmonyDialog.hpp"
#include "ui/Translator.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

namespace utau::ui {
namespace {

QString keyName(int key, bool minor) {
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return QString("%1 %2").arg(names[((key % 12) + 12) % 12], minor ? T("minor") : T("major"));
}

} // namespace

HarmonyDialog::HarmonyDialog(const core::harmony::KeyEstimate& detected, bool hasSelection, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(T("Harmony Generator"));
    auto* root = new QVBoxLayout(this);
    auto* intro = new QLabel(hasSelection ? T("Harmonies for the selected notes, as new layers.")
                                          : T("Harmonies for the whole layer, as new layers."), this);
    intro->setWordWrap(true);
    root->addWidget(intro);

    auto* form = new QFormLayout();
    m_voices = new QSpinBox(this);
    m_voices->setRange(1, 8);
    m_voices->setValue(2);
    form->addRow(T("Voices:"), m_voices);

    m_style = new QComboBox(this);
    for (const auto& s : core::harmony::styleNames()) m_style->addItem(T(s.c_str()), QString::fromStdString(s));
    form->addRow(T("Style:"), m_style);

    m_mode = new QComboBox(this);
    m_mode->addItem(T("Follow each note"));
    m_mode->addItem(T("Sustained choir pads"));
    form->addRow(T("Mode:"), m_mode);

    m_key = new QComboBox(this);
    m_key->addItem(T("Automatic (%1, %2%)").arg(keyName(detected.keyIndex, detected.minor))
                       .arg(std::lround(detected.confidence * 100)),
                   -1);
    for (int minor = 0; minor < 2; ++minor) {
        for (int k = 0; k < 12; ++k) m_key->addItem(keyName(k, minor), minor * 12 + k);
    }
    form->addRow(T("Key:"), m_key);

    m_window = new QComboBox(this);
    m_window->addItem(T("One bar"));
    m_window->addItem(T("Two beats"));
    m_window->addItem(T("One beat"));
    m_window->setCurrentIndex(1);
    form->addRow(T("Chord change:"), m_window);

    m_lyric = new QLineEdit(this);
    m_lyric->setPlaceholderText(T("same as the melody"));
    form->addRow(T("Lyric:"), m_lyric);
    m_blank = new QCheckBox(T("Leave lyrics empty"), this);
    form->addRow(QString(), m_blank);

    m_avoidCrossing = new QCheckBox(T("Keep voices from crossing"), this);
    m_avoidCrossing->setChecked(true);
    form->addRow(QString(), m_avoidCrossing);
    m_sevenths = new QCheckBox(T("Allow sevenths and sus chords"), this);
    m_sevenths->setChecked(true);
    form->addRow(QString(), m_sevenths);

    m_humanizeTiming = new QSpinBox(this);
    m_humanizeTiming->setRange(0, 60);
    m_humanizeTiming->setSuffix(" ticks");
    form->addRow(T("Loose timing:"), m_humanizeTiming);

    m_volume = new QDoubleSpinBox(this);
    m_volume->setRange(-24.0, 0.0);
    m_volume->setDecimals(1);
    m_volume->setValue(-5.0);
    m_volume->setSuffix(" dB");
    form->addRow(T("Volume:"), m_volume);
    root->addLayout(form);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    box->button(QDialogButtonBox::Ok)->setText(T("Generate"));
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(box);
}

core::harmony::Options HarmonyDialog::options() const {
    core::harmony::Options o;
    o.numVoices = m_voices->value();
    o.style = m_style->currentData().toString().toStdString();
    o.sustainedChoir = m_mode->currentIndex() == 1;
    const int key = m_key->currentData().toInt();
    o.useManualKey = key >= 0;
    if (key >= 0) {
        o.manualKeyIndex = key % 12;
        o.manualMinor = key >= 12;
    }
    o.windowSizeIndex = m_window->currentIndex();
    o.lyricReplacement = m_lyric->text().trimmed().toStdString();
    o.blankLyrics = m_blank->isChecked();
    o.avoidCrossing = m_avoidCrossing->isChecked();
    o.allowSevenths = o.allowSus = m_sevenths->isChecked();
    o.humanizeTiming = m_humanizeTiming->value();
    o.harmonyVolumeDb = m_volume->value();
    o.seed = QRandomGenerator::global()->generate();
    return o;
}

} // namespace utau::ui
