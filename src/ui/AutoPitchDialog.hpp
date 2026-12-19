// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/AutoPitch.hpp"

#include <QDialog>

#include <functional>

class QComboBox;
class QGridLayout;
class QPushButton;
class QSlider;

namespace utau::ui {

/// Shapes the curve AutoPitch predicted before it is applied. The owner previews every change on
/// the piano roll (shapeChanged) and plays it back (listenClicked).
class AutoPitchDialog : public QDialog {
    Q_OBJECT
public:
    /// `selectedCount`: notes selected in the piano roll, offered as the scope when there are any.
    explicit AutoPitchDialog(int selectedCount, QWidget* parent = nullptr);

    core::autopitch::Shape shape() const;
    bool onlySelected() const;
    void setPlaying(bool playing);
    void saveShape() const; ///< Remembered as the starting point of the next run

signals:
    void shapeChanged();
    void listenClicked();

private:
    QSlider* addSlider(QGridLayout* grid, const QString& label, const QString& tip, int min, int max,
                       const std::function<QString(int)>& format);
    void setShape(const core::autopitch::Shape& s);
    void onEdited();
    void syncPreset();

    QComboBox* m_scope = nullptr;
    QComboBox* m_preset = nullptr;
    QSlider* m_amount = nullptr;
    QSlider* m_phraseStart = nullptr;
    QSlider* m_transitions = nullptr;
    QSlider* m_sustain = nullptr;
    QSlider* m_phraseEnd = nullptr;
    QSlider* m_smooth = nullptr;
    QSlider* m_limit = nullptr;
    QPushButton* m_listen = nullptr;
    bool m_updating = false;
};

} // namespace utau::ui
