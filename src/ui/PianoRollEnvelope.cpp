// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
// PianoRollWidget: crossfades and envelope editing.
#include "ui/PianoRollWidget.hpp"
#include "ui/Translator.hpp"
#include "core/PitchCurve.hpp"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace utau::ui {

// ---------------------------------------------------------------------------
// Crossfades & envelope editing
// ---------------------------------------------------------------------------

namespace {
constexpr int kHandleRadius = 5;
constexpr int kAdjacencyTicks = 10; ///< Notes this close are treated as connected
} // namespace

void PianoRollWidget::setCrossfades(std::vector<Crossfade> crossfades) {
    if (m_dragMode == DragMode::Crossfade) return; // keep the live drag preview
    m_crossfades = std::move(crossfades);
    update();
}

double PianoRollWidget::tickToXF(double tick) const {
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    return kKeyWidth + tick * pxPerTick - m_scrollX;
}

double PianoRollWidget::xToTickF(double x) const {
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    return (x - kKeyWidth + m_scrollX) / pxPerTick;
}

double PianoRollWidget::ticksToMs(double ticks) const {
    return ticks * 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
}

double PianoRollWidget::noteDurMs(const core::Note& note) const {
    return std::max(1.0, ticksToMs(note.lengthTicks));
}

QRect PianoRollWidget::paramLaneRect() const {
    const int gridBottom = viewportHeight() - kParamLaneHeight;
    return QRect(kKeyWidth, gridBottom, viewportWidth() - kKeyWidth, kParamLaneHeight);
}

// Lane mapping shared by drawing and editing: 0..150% spans the lane height.
QPointF PianoRollWidget::envelopeHandlePos(const core::Note& note, int pointIdx) const {
    const QRect area = paramLaneRect();
    const double durMs = noteDurMs(note);
    const auto pts = core::envelopePoints(note.envelope, durMs);
    const auto& pt = pts[static_cast<size_t>(std::clamp(pointIdx, 0, 6))];
    const double x1 = tickToXF(note.startTick);
    const double x2 = tickToXF(note.startTick + note.lengthTicks);
    const double frac = std::clamp(pt.timeMs / durMs, 0.0, 1.0);
    const double y = area.bottom() - 4 - (std::clamp(pt.value, 0.0, 1.5) / 1.5) * (area.height() - 10);
    return QPointF(x1 + frac * (x2 - x1), y);
}

bool PianoRollWidget::hitTestEnvelopePoint(const QPoint& pos, int& outNoteId, int& outPointIdx) const {
    double best = kHandleRadius + 2.0;
    outNoteId = -1;
    outPointIdx = -1;
    for (const auto& n : m_notes) {
        if (n.lyric == "R" || n.lyric == "r") continue;
        for (int idx = 1; idx <= 5; ++idx) {
            const QPointF hp = envelopeHandlePos(n, idx);
            const double d = std::hypot(hp.x() - pos.x(), hp.y() - pos.y());
            if (d < best) {
                best = d;
                outNoteId = n.id;
                outPointIdx = idx;
            }
        }
    }
    return outNoteId >= 0;
}

double PianoRollWidget::crossfadeHandleY() const {
    return viewportHeight() - kParamLaneHeight + 14.0;
}

int PianoRollWidget::hitTestCrossfadeHandle(const QPoint& pos) const {
    if (m_paramMode != ParamMode::Crossfade || pos.y() < viewportHeight() - kParamLaneHeight) return -1;
    for (size_t i = 0; i < m_crossfades.size(); ++i) {
        const auto& xf = m_crossfades[i];
        // The whole lane height around the crossfade end grabs it, not only the diamond.
        const double hx = std::max(tickToXF(xf.startTick) + 2.0, tickToXF(xf.endTick));
        if (std::abs(hx - pos.x()) <= kHandleRadius + 3) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

core::Note* PianoRollWidget::adjacentNote(const core::Note& note, bool next) {
    core::Note* best = nullptr;
    for (auto& n : m_notes) {
        if (n.id == note.id || n.lyric == "R" || n.lyric == "r") continue;
        const int gap = next ? n.startTick - (note.startTick + note.lengthTicks)
                             : note.startTick - (n.startTick + n.lengthTicks);
        if (std::abs(gap) <= kAdjacencyTicks) {
            if (!best || (next ? n.startTick < best->startTick : n.startTick > best->startTick)) best = &n;
        }
    }
    return best;
}

void PianoRollWidget::setEnvelopePointFromPos(core::Note& note, int pointIdx, const QPoint& pos) {
    const QRect area = paramLaneRect();
    const double durMs = noteDurMs(note);
    const double x1 = tickToXF(note.startTick);
    const double x2 = tickToXF(note.startTick + note.lengthTicks);
    const double tMs = std::clamp((pos.x() - x1) / std::max(1.0, x2 - x1), 0.0, 1.0) * durMs;
    const double pct = std::clamp((area.bottom() - 4.0 - pos.y()) / std::max(1, area.height() - 10) * 150.0,
                                  0.0, 150.0);
    auto& e = note.envelope;
    switch (pointIdx) {
    case 1: e.p1 = tMs; e.v1 = pct; break;
    case 2: e.p2 = std::max(0.0, tMs - e.p1); e.v2 = pct; break;
    case 3: e.p5 = std::max(0.0, tMs - e.p1 - e.p2); e.v5 = pct; break;
    case 4: e.p3 = std::max(0.0, (durMs - e.p4) - tMs); e.v3 = pct; break;
    case 5: e.p4 = std::max(0.0, durMs - tMs); e.v4 = pct; break;
    default: break;
    }
}

// Link: a note's fade-out (points 4/5) and the next note's fade-in (points 2/1) mirror
// each other, so both sides of the junction form one continuous crossfade.
void PianoRollWidget::linkEnvelopeNeighbors(const core::Note& edited, int pointIdx) {
    if (!m_envelopeLink) return;
    if (pointIdx == 4 || pointIdx == 5) {
        if (auto* nxt = adjacentNote(edited, true)) {
            nxt->envelope.p1 = edited.envelope.p4;
            nxt->envelope.v1 = edited.envelope.v4;
            nxt->envelope.p2 = edited.envelope.p3;
            nxt->envelope.v2 = edited.envelope.v3;
        }
    } else if (pointIdx == 1 || pointIdx == 2) {
        if (auto* prv = adjacentNote(edited, false)) {
            prv->envelope.p4 = edited.envelope.p1;
            prv->envelope.v4 = edited.envelope.v1;
            prv->envelope.p3 = edited.envelope.p2;
            prv->envelope.v3 = edited.envelope.v2;
        }
    }
}

void PianoRollWidget::setCrossfadeLength(int crossfadeIdx, double lengthMs) {
    if (crossfadeIdx < 0 || crossfadeIdx >= static_cast<int>(m_crossfades.size())) return;
    auto& xf = m_crossfades[static_cast<size_t>(crossfadeIdx)];
    auto* next = findNoteById(xf.nextNoteId);
    if (!next) return;
    const double ms = std::clamp(lengthMs, 0.0, noteDurMs(*next) * 0.75);
    next->voiceOverlapOverrideMs = ms;
    xf.explicitLength = true;
    xf.endTick = xf.startTick + ms * (std::max(20.0, m_tempo) * core::kTicksPerBeat) / 60000.0;
    if (m_envelopeLink) {
        next->envelope.p1 = 0.0;
        next->envelope.p2 = ms;
        if (auto* prev = findNoteById(xf.prevNoteId)) {
            prev->envelope.p4 = 0.0;
            prev->envelope.p3 = ms;
        }
    }
}

void PianoRollWidget::drawCrossfadeLane(QPainter& p, const QRect& area) {
    // Footer lane: each transition is an X (outgoing note fades out, incoming fades in), so the
    // overlap stays readable without covering the notes and the pitch curve in the grid.
    if (m_crossfades.empty()) return;
    p.save();
    p.setClipRect(area);
    p.setRenderHint(QPainter::Antialiasing, true);
    const double top = crossfadeHandleY();
    const double bottom = area.bottom() - 8.0;
    QFont f = p.font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    p.setFont(f);

    for (size_t i = 0; i < m_crossfades.size(); ++i) {
        const auto& xf = m_crossfades[i];
        if (xf.endTick <= xf.startTick) continue;
        const double x1 = tickToXF(xf.startTick);
        const double x2 = std::max(x1 + 2.0, tickToXF(xf.endTick));
        if (x2 < area.left() - 40 || x1 > area.right()) continue;
        const bool active = static_cast<int>(i) == m_dragCrossfadeIdx;

        const QColor line = xf.explicitLength ? QColor(214, 102, 20) : QColor(232, 150, 60);
        QColor fill = line;
        fill.setAlpha(active ? 60 : 34);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawPolygon(QPolygonF({QPointF(x1, top), QPointF(x2, bottom), QPointF(x1, bottom)}));
        p.drawPolygon(QPolygonF({QPointF(x1, bottom), QPointF(x2, top), QPointF(x2, bottom)}));

        p.setPen(QPen(line, 1.4));
        p.drawLine(QPointF(x1, top), QPointF(x2, bottom));
        p.drawLine(QPointF(x1, bottom), QPointF(x2, top));

        // Drag handle at the crossfade end
        const QPointF h(x2, top);
        const QPolygonF diamond({h + QPointF(0, -kHandleRadius), h + QPointF(kHandleRadius, 0),
                                 h + QPointF(0, kHandleRadius), h + QPointF(-kHandleRadius, 0)});
        p.setPen(QPen(QColor(90, 45, 10), 1.0));
        p.setBrush(line);
        p.drawPolygon(diamond);

        const QString ms = T("%1 ms").arg(std::lround(ticksToMs(xf.endTick - xf.startTick)));
        p.setPen(QColor(90, 45, 10));
        p.drawText(QPointF(x2 + 8, top + 4), ms);
    }
    p.restore();
}

} // namespace utau::ui
