// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Models.hpp"
#include "core/WavFile.hpp"

#include <QWidget>
#include <memory>

class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace utau::ui {

class OtoWaveformWidget;

class OtoEditorWidget : public QWidget {
    Q_OBJECT

public:
    explicit OtoEditorWidget(QWidget* parent = nullptr);

    void setEntry(const core::OtoEntry& entry, std::shared_ptr<const core::WavData> wav);
    const core::OtoEntry& entry() const { return m_entry; }

    void audition(); ///< Plays the slice being edited

signals:
    void entryChanged(const core::OtoEntry& updated);
    void auditionRequested(const core::OtoEntry& entry);
    void saveRequested();

private slots:
    void onSpinEdited();

private:
    void syncControls();

    core::OtoEntry m_entry;
    std::shared_ptr<const core::WavData> m_wav;

    OtoWaveformWidget* m_waveform = nullptr;
    QLabel* m_fileLabel = nullptr;
    QLineEdit* m_aliasEdit = nullptr;
    QDoubleSpinBox* m_offsetSpin = nullptr;
    QDoubleSpinBox* m_consonantSpin = nullptr;
    QDoubleSpinBox* m_cutoffSpin = nullptr;
    QDoubleSpinBox* m_preutterSpin = nullptr;
    QDoubleSpinBox* m_overlapSpin = nullptr;
    QPushButton* m_auditionBtn = nullptr;
    QPushButton* m_saveBtn = nullptr;

    bool m_updating = false;
};

} // namespace utau::ui
