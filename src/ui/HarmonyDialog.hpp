// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/HarmonyGenerator.hpp"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QSpinBox;

namespace utau::ui {

/// Options for the harmony generator. The detected key is shown so a wrong guess is easy to spot.
class HarmonyDialog : public QDialog {
    Q_OBJECT
public:
    HarmonyDialog(const core::harmony::KeyEstimate& detected, bool hasSelection, QWidget* parent = nullptr);
    core::harmony::Options options() const;

private:
    QSpinBox* m_voices;
    QComboBox* m_style;
    QComboBox* m_mode;
    QComboBox* m_key;
    QComboBox* m_window;
    QLineEdit* m_lyric;
    QCheckBox* m_blank;
    QCheckBox* m_avoidCrossing;
    QCheckBox* m_sevenths;
    QSpinBox* m_humanizeTiming;
    QDoubleSpinBox* m_volume;
};

} // namespace utau::ui
