// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractSlider>

namespace utau::ui {

/// Rotary control. Drag up or down to turn it (Shift: finer), wheel and arrow keys to step,
/// double-click to go back to the default value.
class KnobWidget : public QAbstractSlider {
    Q_OBJECT

public:
    explicit KnobWidget(QWidget* parent = nullptr);
    void setDefaultValue(int value) { m_default = value; }
    /// Enabled and disabled together with `box`.
    void followEnabled(QWidget* box);
    QSize sizeHint() const override { return {46, 46}; }
    QSize minimumSizeHint() const override { return {40, 40}; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void sliderChange(SliderChange change) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    int m_default = 0;
    double m_dragValue = 0.0; ///< Unrounded, so slow drags add up
    double m_lastY = 0.0;
};

} // namespace utau::ui
