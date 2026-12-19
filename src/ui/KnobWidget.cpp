// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/KnobWidget.hpp"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace utau::ui {

namespace {
constexpr double kStartDeg = 225.0; ///< Minimum, at the lower left; the sweep is clockwise
constexpr double kSweepDeg = 270.0;
constexpr double kDragPx = 160.0;   ///< Drag for the whole range
} // namespace

KnobWidget::KnobWidget(QWidget* parent) : QAbstractSlider(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::SizeVerCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void KnobWidget::followEnabled(QWidget* box) {
    setEnabled(box->isEnabled());
    box->installEventFilter(this);
}

bool KnobWidget::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::EnabledChange) setEnabled(static_cast<QWidget*>(watched)->isEnabled());
    return QAbstractSlider::eventFilter(watched, event);
}

void KnobWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double side = std::min(width(), height()) - 6.0;
    const QRectF ring(width() / 2.0 - side / 2.0, height() / 2.0 - side / 2.0, side, side);
    const auto degAt = [&](double value) {
        return kStartDeg - (value - minimum()) / std::max(1, maximum() - minimum()) * kSweepDeg;
    };
    const auto arc = [&](double fromDeg, double toDeg, const QColor& color) {
        p.setPen(QPen(color, 3.5, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(ring, static_cast<int>(std::lround(fromDeg * 16.0)), static_cast<int>(std::lround((toDeg - fromDeg) * 16.0)));
    };

    const QPalette::ColorGroup group = isEnabled() ? QPalette::Active : QPalette::Disabled;
    QColor track = palette().color(group, QPalette::WindowText);
    track.setAlpha(50);
    arc(kStartDeg, kStartDeg - kSweepDeg, track);
    const double deg = degAt(value());
    if (isEnabled()) {
        // Values on both sides of zero fill from the top.
        const double from = degAt(std::clamp(0, minimum(), maximum()));
        if (std::abs(deg - from) > 0.5) arc(from, deg, palette().color(QPalette::Highlight));
    }

    const QRectF face = ring.adjusted(5.0, 5.0, -5.0, -5.0);
    QColor fill = palette().color(group, QPalette::Button);
    if (isEnabled() && (underMouse() || isSliderDown())) fill = fill.lighter(112);
    p.setPen(QPen(hasFocus() ? palette().color(QPalette::Highlight) : track, 1.0));
    p.setBrush(fill);
    p.drawEllipse(face);

    const double rad = deg * std::numbers::pi / 180.0;
    const QPointF dir(std::cos(rad), -std::sin(rad));
    p.setPen(QPen(palette().color(group, QPalette::WindowText), 2.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(face.center() + dir * face.width() * 0.18, face.center() + dir * face.width() * 0.42);
}

void KnobWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    m_dragValue = value();
    m_lastY = event->position().y();
    setSliderDown(true);
    event->accept();
}

void KnobWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!isSliderDown()) return;
    const double fine = event->modifiers() & Qt::ShiftModifier ? 0.1 : 1.0;
    const double y = event->position().y();
    m_dragValue = std::clamp(m_dragValue + (m_lastY - y) / kDragPx * (maximum() - minimum()) * fine,
                             static_cast<double>(minimum()), static_cast<double>(maximum()));
    m_lastY = y;
    setSliderPosition(static_cast<int>(std::lround(m_dragValue)));
}

void KnobWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) setSliderDown(false);
}

void KnobWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    setSliderDown(false);
    setValue(m_default);
}

void KnobWidget::sliderChange(SliderChange change) {
    QAbstractSlider::sliderChange(change);
    update();
}

void KnobWidget::enterEvent(QEnterEvent* event) {
    QAbstractSlider::enterEvent(event);
    update();
}

void KnobWidget::leaveEvent(QEvent* event) {
    QAbstractSlider::leaveEvent(event);
    update();
}

} // namespace utau::ui
