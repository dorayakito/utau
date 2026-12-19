// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MinimapWidget.hpp"
#include "ui/PianoRollWidget.hpp"
#include "ui/Translator.hpp"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace utau::ui {

namespace {
constexpr double kEdgeGrabPx = 5.0;
constexpr double kMinPitchSpan = 24.0;
constexpr double kPadPx = 3.0; ///< Around the map, so that the box is never cut at the borders
constexpr double kVerticalSlop = 6.0; ///< Sideways drags do not change the pitch until this much
} // namespace

MinimapWidget::MinimapWidget(PianoRollWidget* roll, QWidget* parent)
    : QWidget(parent), m_roll(roll) {
    setMapHeight(64);
    setMouseTracking(true);
    setToolTip(T("Click or drag to move through the song, drag the sides of the box to zoom"));
    connect(m_roll, &PianoRollWidget::viewPainted, this, &MinimapWidget::syncWithRoll);
}

MinimapWidget::State MinimapWidget::readState() const {
    const auto view = m_roll->viewRange();
    State s;
    s.content = m_roll->overviewRevision();
    s.playhead = m_roll->playheadTick();
    s.start = view.startTick;
    s.end = view.endTick;
    s.top = view.topPitch;
    s.bottom = view.bottomPitch;
    s.extent = m_drag != Drag::None
        ? m_dragExtent
        : std::max({1.0, static_cast<double>(m_roll->contentEndTick()), view.endTick, static_cast<double>(s.playhead)});
    return s;
}

void MinimapWidget::syncWithRoll() {
    if (isVisible() && !(readState() == m_shown)) update();
}

double MinimapWidget::xOf(double tick, double extent) const { return kPadPx + tick / extent * (width() - 2.0 * kPadPx); }
double MinimapWidget::tickAt(double x, double extent) const { return (x - kPadPx) / std::max(1.0, width() - 2.0 * kPadPx) * extent; }

double MinimapWidget::yOf(double pitch) const {
    return kPadPx + (m_highPitch - pitch) / (m_highPitch - m_lowPitch) * (height() - 2.0 * kPadPx);
}

double MinimapWidget::pitchAt(double y) const {
    return m_highPitch - (y - kPadPx) / (height() - 2.0 * kPadPx) * (m_highPitch - m_lowPitch);
}

QRectF MinimapWidget::viewBox(const State& s) const {
    const double x1 = xOf(s.start, s.extent);
    const double x2 = std::max(x1 + 4.0, xOf(s.end, s.extent));
    // While dragging the scale is held, so the box can reach past it: keep it whole inside.
    const double y1 = std::clamp(yOf(s.top), 1.5, height() - 8.0);
    const double y2 = std::clamp(yOf(s.bottom), y1 + 5.0, height() - 2.5);
    return QRectF(QPointF(x1, y1), QPointF(x2, y2)).intersected(QRectF(1.0, 1.0, width() - 2.0, height() - 3.0));
}

bool MinimapWidget::fitPitchRange(const State& s) {
    double low = s.bottom, high = s.top;
    const auto measure = [&](const std::vector<core::Note>& notes) {
        for (const auto& n : notes) {
            if (n.lyric == "R" || n.lyric == "r") continue;
            low = std::min(low, n.noteNum - 1.5);
            high = std::max(high, n.noteNum + 1.5);
        }
    };
    measure(m_roll->notes());
    for (const auto& g : m_roll->ghostTracks()) measure(g.notes);
    const double extra = std::max(0.0, kMinPitchSpan - (high - low)) / 2.0;
    low -= extra;
    high += extra;
    if (low == m_lowPitch && high == m_highPitch) return false;
    m_lowPitch = low;
    m_highPitch = high;
    return true;
}

void MinimapWidget::renderContent(const State& s) {
    const qreal dpr = devicePixelRatioF();
    m_content = QPixmap(size() * dpr);
    m_content.setDevicePixelRatio(dpr);
    const auto style = m_roll->overviewStyle();
    m_content.fill(style.background);

    QPainter p(&m_content);
    // Bar lines, thinned out until they are readable.
    constexpr int kBar = core::kTicksPerBeat * 4;
    int step = kBar;
    while (xOf(step, s.extent) - xOf(0, s.extent) < 28.0) step *= 2;
    QColor bar = style.line;
    bar.setAlpha(80); // quieter than the notes and the playhead
    p.setPen(QPen(bar, 0));
    for (double tick = step; tick < s.extent; tick += step) {
        const double x = std::floor(xOf(tick, s.extent)) + 0.5;
        p.drawLine(QPointF(x, 0), QPointF(x, height()));
    }

    const double noteH = std::max(2.0, yOf(0.0) - yOf(1.0));
    const auto draw = [&](const std::vector<core::Note>& notes, const QColor& color) {
        for (const auto& n : notes) {
            if (n.lyric == "R" || n.lyric == "r") continue;
            const double x = xOf(n.startTick, s.extent);
            // A width is a difference of positions: xOf() alone includes the margin.
            const double w = std::max(1.0 / dpr, xOf(n.startTick + n.lengthTicks, s.extent) - x - 0.4);
            p.fillRect(QRectF(x, yOf(n.noteNum) - noteH / 2.0, w, noteH), color);
        }
    };
    for (const auto& g : m_roll->ghostTracks()) {
        QColor c = g.color;
        c.setAlphaF(static_cast<float>(0.45 * std::clamp(g.opacity, 0.1, 1.0)));
        draw(g.notes, c);
    }
    draw(m_roll->notes(), style.note);
    m_contentState = s;
}

void MinimapWidget::paintEvent(QPaintEvent* /*event*/) {
    const State s = readState();
    const bool refit = m_drag == Drag::None && fitPitchRange(s);
    if (refit || m_content.isNull() || m_content.size() != size() * devicePixelRatioF() ||
        m_contentState.content != s.content || m_contentState.extent != s.extent) {
        renderContent(s);
    }
    m_shown = s;

    const auto style = m_roll->overviewStyle();
    QPainter p(this);
    p.drawPixmap(0, 0, m_content);

    const QRectF box = viewBox(s);
    p.setRenderHint(QPainter::Antialiasing);
    QColor shade = style.frame;
    shade.setAlpha(style.dark ? 70 : 38);
    QPainterPath outside;
    outside.addRect(QRectF(rect()));
    QPainterPath inside;
    inside.addRect(box);
    p.fillPath(outside.subtracted(inside), shade);
    p.setPen(QPen(style.accent, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawRect(box);

    const double px = std::clamp(xOf(s.playhead, s.extent), 0.5, width() - 0.5);
    p.setPen(QPen(style.playhead, 2.0));
    p.drawLine(QPointF(px, 0), QPointF(px, height()));

    p.setPen(QPen(style.line, 1));
    p.drawLine(0, height() - 1, width(), height() - 1);
}

MinimapWidget::Drag MinimapWidget::hitTest(const QPointF& pos, const State& s) const {
    const QRectF box = viewBox(s);
    // The sides work at any height, and leave room to grab the middle of a small box.
    const double inner = std::min(kEdgeGrabPx, box.width() / 4.0);
    if (pos.x() >= box.left() - kEdgeGrabPx && pos.x() <= box.left() + inner) return Drag::LeftEdge;
    if (pos.x() >= box.right() - inner && pos.x() <= box.right() + kEdgeGrabPx) return Drag::RightEdge;
    return Drag::Move;
}

void MinimapWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    State s = readState();
    const QPointF pos = event->position();
    m_dragExtent = s.extent;
    m_drag = hitTest(pos, s);
    m_pressPos = pos;
    m_dragVertical = false;
    if (m_drag == Drag::Move) {
        if (!viewBox(s).contains(pos)) {
            // Outside the box: bring the view here first, then keep dragging it.
            m_roll->scrollViewTo(tickAt(pos.x(), s.extent) - (s.end - s.start) / 2.0);
            m_roll->scrollViewToPitch(pitchAt(pos.y()) + (s.top - s.bottom) / 2.0);
            s = readState();
        }
        m_dragTick = tickAt(pos.x(), s.extent) - s.start;
        m_dragPitch = pitchAt(pos.y()) - s.top;
        setCursor(Qt::ClosedHandCursor);
    }
    update();
    event->accept();
}

void MinimapWidget::mouseMoveEvent(QMouseEvent* event) {
    const QPointF pos = event->position();
    const State s = readState();
    const double tick = std::max(0.0, tickAt(pos.x(), s.extent));
    switch (m_drag) {
    case Drag::None: {
        const Drag over = hitTest(pos, s);
        setCursor(over == Drag::Move ? (viewBox(s).contains(pos) ? Qt::OpenHandCursor : Qt::PointingHandCursor)
                                     : Qt::SizeHorCursor);
        return;
    }
    case Drag::Move:
        m_roll->scrollViewTo(tick - m_dragTick);
        if (std::abs(pos.y() - m_pressPos.y()) > kVerticalSlop) m_dragVertical = true;
        if (m_dragVertical) m_roll->scrollViewToPitch(pitchAt(pos.y()) - m_dragPitch);
        break;
    case Drag::LeftEdge:
        m_roll->zoomViewTo(std::min(tick, s.end - 1.0), s.end, true);
        break;
    case Drag::RightEdge:
        m_roll->zoomViewTo(s.start, std::max(tick, s.start + 1.0), false);
        break;
    }
    update();
}

void MinimapWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || m_drag == Drag::None) return;
    m_drag = Drag::None;
    mouseMoveEvent(event); // cursor for what is under the mouse now
    update();
}

void MinimapWidget::setMapHeight(int height) {
    setFixedHeight(height);
}

void MinimapWidget::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    const std::pair<QString, int> sizes[] = {{T("Small"), 44}, {T("Medium"), 64}, {T("Large"), 110}};
    for (const auto& [name, h] : sizes) {
        auto* act = menu.addAction(name, this, [this, h = h]() {
            setMapHeight(h);
            emit heightChosen(h);
        });
        act->setCheckable(true);
        act->setChecked(height() == h);
    }
    menu.addSeparator();
    menu.addAction(T("Hide Minimap"), this, &MinimapWidget::hideRequested);
    menu.exec(event->globalPos());
}

void MinimapWidget::wheelEvent(QWheelEvent* event) {
    const State s = readState();
    const QPoint d = event->pixelDelta().isNull() ? event->angleDelta() / 8 : event->pixelDelta();
    const double delta = d.y() != 0 ? d.y() : d.x();
    if (delta == 0.0) {
        event->ignore();
        return;
    }
    const double span = s.end - s.start;
    if (event->modifiers() & Qt::ControlModifier) {
        const double newSpan = span * std::pow(1.15, -delta / 15.0);
        const double middle = (s.start + s.end) / 2.0;
        m_roll->zoomViewTo(std::max(0.0, middle - newSpan / 2.0), std::max(0.0, middle - newSpan / 2.0) + newSpan, false);
    } else {
        m_roll->scrollViewTo(s.start - delta / 15.0 * span / 8.0);
    }
    update();
    event->accept();
}

} // namespace utau::ui
