// PianoRollWidget: painting (grid, keyboard, notes, pitch curves, parameter lanes).
#include "ui/PianoRollWidget.hpp"
#include "core/Vibrato.hpp"
#include "core/PitchCurve.hpp"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>

namespace utau::ui {

namespace {

bool isBlackKey(int midiNote) {
    const int pc = ((midiNote % 12) + 12) % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

QString noteName(int midiNote) {
    static constexpr std::array<const char*, 12> kNames = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int pc = ((midiNote % 12) + 12) % 12;
    const int octave = (midiNote / 12) - 1;
    return QString("%1%2").arg(kNames[pc]).arg(octave);
}

} // namespace

void PianoRollWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);

    const int vw = viewportWidth();
    const int vh = viewportHeight();
    const int gridBottom = vh - kParamLaneHeight;
    const QRect rulerArea(kKeyWidth, 0, vw - kKeyWidth, kRulerHeight);
    const QRect keyboardArea(0, kRulerHeight, kKeyWidth, gridBottom - kRulerHeight);
    const QRect gridArea(kKeyWidth, kRulerHeight, vw - kKeyWidth, gridBottom - kRulerHeight);
    const QRect paramArea(kKeyWidth, gridBottom, vw - kKeyWidth, kParamLaneHeight);

    p.fillRect(rect(), QColor(235, 238, 242));

    drawGrid(p, gridArea);
    drawNotes(p, gridArea);
    drawPitchCurves(p, gridArea);
    drawNoteLabels(p, gridArea);
    drawPlayhead(p, gridArea, rulerArea);
    drawRuler(p, rulerArea);
    drawKeyboard(p, keyboardArea);
    drawParamLane(p, paramArea);

    // Rubberband box selection
    if (m_dragMode == DragMode::RubberBand) {
        const QRect box = QRect(m_dragStartPos, m_dragCurPos).normalized().intersected(gridArea);
        p.fillRect(box, QColor(64, 156, 224, 48));
        p.setPen(QPen(QColor(36, 128, 200), 1, Qt::DashLine));
        p.drawRect(box);
    }

    // Top-left corner header (Voicebank name area like classic UTAU)
    p.fillRect(0, 0, kKeyWidth, kRulerHeight, QColor(232, 236, 242));
    p.setPen(QColor(145, 155, 168));
    p.drawRect(0, 0, kKeyWidth - 1, kRulerHeight - 1);
    p.setPen(QColor(24, 68, 168));
    p.drawText(QRect(4, 0, kKeyWidth - 8, kRulerHeight), Qt::AlignVCenter | Qt::AlignLeft, m_voicebankName);

    // Bottom-left parameter lane label + classic [!] [A] [w] [P] [~] badges
    p.fillRect(0, gridBottom, kKeyWidth, kParamLaneHeight, QColor(228, 231, 236));
    p.setPen(QColor(145, 155, 168));
    p.drawRect(0, gridBottom, kKeyWidth - 1, kParamLaneHeight - 1);
    QString modeLabel = "Intensity";
    QString rangeLabel = "0 – 200";
    if (m_paramMode == ParamMode::Velocity) { modeLabel = "Velocity"; }
    else if (m_paramMode == ParamMode::Modulation) { modeLabel = "Modulation"; }
    else if (m_paramMode == ParamMode::Envelope) { modeLabel = "Envelope"; rangeLabel = "volume · p1–p5"; }
    else if (m_paramMode == ParamMode::PitchBend) { modeLabel = "PitchBend"; rangeLabel = "±1200 ct"; }
    else if (m_paramMode == ParamMode::Crossfade) { modeLabel = "Crossfade"; rangeLabel = "ms"; }
    else if (m_paramMode == ParamMode::Flag) {
        modeLabel = m_flagLabel;
        rangeLabel = QString("%1 … %2").arg(m_flagMin).arg(m_flagMax);
    }
    p.save();
    QFont titleFont = p.font();
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(QColor(40, 48, 58));
    const QFontMetrics titleMetrics(titleFont);
    p.drawText(QRect(10, gridBottom + 10, kKeyWidth - 16, 18), Qt::AlignLeft | Qt::AlignVCenter,
               titleMetrics.elidedText(modeLabel, Qt::ElideRight, kKeyWidth - 16));
    QFont subFont = p.font();
    subFont.setBold(false);
    subFont.setPointSizeF(std::max(7.0, subFont.pointSizeF() * 0.88));
    p.setFont(subFont);
    p.setPen(QColor(112, 122, 136));
    const QFontMetrics subMetrics(subFont);
    p.drawText(QRect(10, gridBottom + 30, kKeyWidth - 16, 16), Qt::AlignLeft | Qt::AlignVCenter,
               subMetrics.elidedText(rangeLabel, Qt::ElideRight, kKeyWidth - 16));
    p.restore();
}

void PianoRollWidget::drawRuler(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);
    p.fillRect(area, QColor(246, 248, 250));

    const int startTick = std::max(0, xToTick(area.left()));
    const int endTick = xToTick(area.right()) + core::kTicksPerBeat;
    const int firstBeat = (startTick / core::kTicksPerBeat) * core::kTicksPerBeat;

    QFont f = p.font();
    f.setPointSize(8);
    p.setFont(f);

    for (int tick = firstBeat; tick <= endTick; tick += core::kTicksPerBeat) {
        const int x = tickToX(tick);
        const int beatIdx = tick / core::kTicksPerBeat;
        const bool isBar = (beatIdx % 4) == 0;

        p.setPen(isBar ? QColor(220, 60, 195) : QColor(175, 195, 225));
        p.drawLine(x, isBar ? 0 : area.height() / 2, x, area.bottom());

        if (isBar) {
            p.setPen(QColor(35, 40, 50));
            p.drawText(x + 4, 1, 48, 12, Qt::AlignVCenter | Qt::AlignLeft,
                       QString::number(beatIdx / 4));
            if (beatIdx == 0) {
                p.setPen(QColor(40, 85, 190));
                p.drawText(x + 4, 11, 64, 12, Qt::AlignVCenter | Qt::AlignLeft,
                           QString::number(m_tempo, 'f', 2));
            }
        }
    }

    p.setPen(QColor(150, 160, 175));
    p.drawLine(area.left(), area.bottom(), area.right(), area.bottom());
    p.restore();
}

void PianoRollWidget::drawKeyboard(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);

    QFont f = p.font();
    f.setPointSize(8);
    p.setFont(f);

    for (int note = kMinNote; note <= kMaxNote; ++note) {
        const int y = noteToY(note);
        if (y + m_rowHeight < area.top() || y > area.bottom()) continue;

        const bool black = isBlackKey(note);
        const QRect keyRect(0, y, kKeyWidth - 1, m_rowHeight);
        p.fillRect(keyRect, black ? QColor(68, 74, 82) : QColor(248, 249, 251));
        p.setPen(QColor(175, 182, 190));
        p.drawLine(0, y + m_rowHeight - 1, kKeyWidth - 1, y + m_rowHeight - 1);

        if ((note % 12) == 0) {
            p.setPen(QColor(45, 55, 68));
            p.drawText(keyRect.adjusted(4, 0, -6, 0), Qt::AlignVCenter | Qt::AlignRight, noteName(note));
        }
    }

    p.setPen(QColor(135, 145, 158));
    p.drawLine(kKeyWidth - 1, area.top(), kKeyWidth - 1, area.bottom());
    p.restore();
}

void PianoRollWidget::drawGrid(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);

    for (int note = kMinNote; note <= kMaxNote; ++note) {
        const int y = noteToY(note);
        if (y + m_rowHeight < area.top() || y > area.bottom()) continue;

        const QColor bg = isBlackKey(note) ? QColor(232, 236, 241) : QColor(248, 250, 252);
        p.fillRect(area.left(), y, area.width(), m_rowHeight, bg);

        p.setPen((note % 12) == 0 ? QColor(186, 196, 208) : QColor(220, 226, 232));
        p.drawLine(area.left(), y + m_rowHeight - 1, area.right(), y + m_rowHeight - 1);
    }

    const int startTick = std::max(0, xToTick(area.left()));
    const int endTick = xToTick(area.right()) + core::kTicksPerBeat;
    const int step = std::max(30, m_snapTicks <= 1 ? 120 : m_snapTicks);
    const int firstTick = (startTick / step) * step;

    for (int tick = firstTick; tick <= endTick; tick += step) {
        const int x = tickToX(tick);
        if (x < area.left() || x > area.right()) continue;

        const bool isBar = (tick % (core::kTicksPerBeat * 4)) == 0;
        const bool isBeat = (tick % core::kTicksPerBeat) == 0;

        if (isBar) {
            p.setPen(QColor(225, 65, 200)); // Iconic UTAU magenta bar lines
        } else if (isBeat) {
            p.setPen(QColor(168, 190, 226)); // Light blue beat lines
        } else {
            p.setPen(QColor(228, 232, 238));
        }
        p.drawLine(x, area.top(), x, area.bottom());
    }

    p.restore();
}

void PianoRollWidget::drawNotes(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);
    // Short rows (Alt+wheel zoom out): shrink the lyric font so it stays inside its note.
    if (QFontMetrics(p.font()).height() > m_rowHeight) {
        QFont small = p.font();
        small.setPixelSize(std::max(7, m_rowHeight - 1));
        p.setFont(small);
    }

    // Draw ghost notes from other visible arrangement layers first
    for (const auto& track : m_ghostTracks) {
        const double gOp = std::clamp(track.opacity, 0.1, 1.0);
        const QColor base = track.color.isValid() ? track.color : QColor(150, 160, 175);
        QColor gFill = base.lighter(150);
        gFill.setAlpha(static_cast<int>(std::round(70.0 * gOp)));
        QColor gBorder = base;
        gBorder.setAlpha(static_cast<int>(std::round(145.0 * gOp)));
        for (const auto& gn : track.notes) {
            const QRect r = noteRect(gn);
            if (!r.intersects(area)) continue;
            p.setBrush(gFill);
            p.setPen(QPen(gBorder, 1.0, Qt::DashLine));
            p.drawRect(r.adjusted(0, 0, -1, -1));
        }
    }

    QFont f = p.font();
    f.setPointSize(9);
    p.setFont(f);

    const double activeOp = std::clamp(m_activeTrackOpacity, 0.1, 1.0);
    const QColor activeBase = m_activeTrackColor.isValid() ? m_activeTrackColor : QColor(0, 165, 225);

    for (const auto& note : m_notes) {
        const QRect r = noteRect(note);
        if (!r.intersects(area)) continue;

        const bool selected = (m_selectedIds.count(note.id) > 0 || note.id == m_selectedNoteId);
        // Classic UTAU look: crisp outline with translucent fill + sloped envelope edges
        QColor fill = selected ? QColor(255, 210, 242) : activeBase.lighter(165);
        fill.setAlpha(static_cast<int>(std::round((selected ? 140.0 : 120.0) * activeOp)));
        QColor border = selected ? QColor(225, 30, 175) : activeBase;
        border.setAlpha(static_cast<int>(std::round(255.0 * (selected ? std::max(0.45, activeOp) : activeOp))));
        if (m_solidNotes) {
            fill = selected ? QColor(236, 96, 200) : activeBase.lighter(115);
            fill.setAlpha(255);
            border = selected ? QColor(160, 20, 120) : activeBase.darker(140);
        }

        p.setBrush(fill);
        p.setPen(QPen(border, 1.0));
        p.drawRect(r.adjusted(0, 0, -1, -1));

        // Draw classic UTAU volume envelope curve inside the note
        if (r.width() >= 12 && note.lyric != "R" && note.lyric != "r") {
            const double noteTempo = note.tempoOverride.value_or(m_tempo);
            const double durSec = std::max(0.01, (static_cast<double>(note.lengthTicks) / core::kTicksPerBeat) * (60.0 / std::max(20.0, noteTempo)));
            const double durMs = durSec * 1000.0;
            const auto pts = core::envelopePoints(note.envelope, durMs);
            QPolygonF envPoly;
            envPoly.reserve(static_cast<int>(pts.size()));
            for (const auto& pt : pts) {
                const double frac = std::clamp(pt.timeMs / std::max(1e-6, durMs), 0.0, 1.0);
                const double x = r.left() + frac * r.width();
                const double y = r.bottom() - std::clamp(pt.value, 0.0, 1.0) * (r.height() - 2) - 1.0;
                envPoly.append(QPointF(x, y));
            }
            QColor envCol(50, 75, 100, static_cast<int>(std::round(135.0 * activeOp)));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(envCol, 1.0));
            p.drawPolyline(envPoly);
        }
    }

    p.restore();
}

void PianoRollWidget::drawNoteLabels(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);

    QFont f = p.font();
    f.setPointSize(9);
    QFont smallFont = f;
    smallFont.setPointSize(7);

    for (const auto& note : m_notes) {
        const QRect r = noteRect(note);
        if (!r.intersects(area)) continue;

        const bool selected = (m_selectedIds.count(note.id) > 0 || note.id == m_selectedNoteId);
        const int slant = std::min(5, r.width() / 5);

        // Intensity number above note (classic UTAU)
        p.setFont(smallFont);
        p.setPen(selected ? QColor(200, 30, 150) : QColor(0, 135, 195));
        p.drawText(r.left(), r.top() - 12, 36, 12, Qt::AlignLeft | Qt::AlignBottom,
                   QString::number(note.intensity));

        // Lyric text drawn above pitch curves & shifted clear of any left-edge Mode2 dot
        p.setFont(f);
        int textLeft = r.left() + slant + 3;
        if (m_mode2 && !note.pitchPoints.empty() && r.width() > 36) {
            const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
            const double noteStartMs = note.startTick * msPerTick;
            double curMs = note.pbsTimeMs;
            auto nudgePastDot = [&](double relMs) {
                const int dotTick = static_cast<int>(std::round((noteStartMs + relMs) / msPerTick));
                const int dotX = tickToX(dotTick);
                if (dotX >= r.left() - 2 && dotX <= r.left() + 26 && dotX + 7 < r.right() - 14) {
                    textLeft = std::max(textLeft, dotX + 7);
                }
            };
            nudgePastDot(curMs);
            for (const auto& pt : note.pitchPoints) {
                curMs += pt.widthMs;
                nudgePastDot(curMs);
            }
        }
        const QRect textRect(textLeft, r.top(), std::max(8, r.right() - 4 - textLeft), r.height());
        const QString lyricStr = QString::fromStdString(note.lyric);
        p.setPen(QColor(248, 252, 255, 220));
        p.drawText(textRect.translated(1, 1), Qt::AlignVCenter | Qt::AlignLeft, lyricStr);
        p.setPen(QColor(15, 25, 40));
        p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, lyricStr);
    }

    p.restore();
}

void PianoRollWidget::drawPitchCurves(QPainter& p, const QRect& area) {
    if (m_notes.empty()) return;

    auto byStart = [](const core::Note& a, const core::Note& b) {
        return a.startTick < b.startTick;
    };
    std::vector<core::Note> sortedFallback;
    const std::vector<core::Note>* sortedPtr = &m_notes;
    if (!std::is_sorted(m_notes.begin(), m_notes.end(), byStart)) {
        sortedFallback = m_notes;
        std::stable_sort(sortedFallback.begin(), sortedFallback.end(), byStart);
        sortedPtr = &sortedFallback;
    }
    const std::vector<core::Note>& sorted = *sortedPtr;

    p.save();
    p.setClipRect(area);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor pitchColor(215, 65, 45); // UTAU classic red pitch line

    const double secPerBeat = 60.0 / std::max(20.0, m_tempo);
    const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);

    for (size_t idx = 0; idx < sorted.size(); ++idx) {
        const auto& note = sorted[idx];
        if (note.lyric == "R" || note.lyric == "r") continue;

        // Draw the whole span the curve occupies (pre-note portamento, points past the note end),
        // not just the note body, so nothing the synth renders is hidden.
        double minMs = 0.0;
        double maxMs = 0.0;
        core::pitchCurveExtentMs(sorted, idx, m_tempo, m_mode2, minMs, maxMs);
        auto xAtMs = [&](double ms) {
            return tickToX(static_cast<int>(std::lround(note.startTick + ms / msPerTick)));
        };
        const int xStart = xAtMs(minMs);
        const int xEnd = xAtMs(maxMs);
        if (xEnd < area.left() || xStart > area.right()) continue;

        const int clampedStart = std::max(area.left(), xStart);
        const int clampedEnd = std::min(area.right(), xEnd);
        if (clampedEnd <= clampedStart) continue;

        // Same curve the synth renders: bends and portamento plus the note's own vibrato.
        auto pitchAt = [&](double timeSec) {
            return core::evaluatePitchAtTime(sorted, idx, timeSec, m_tempo, m_mode2) +
                   core::vibratoCentsAtTime(note, timeSec, m_tempo) / 100.0;
        };
        QPainterPath path;
        bool first = true;
        for (int x = clampedStart; x <= clampedEnd; x += 3) {
            const int tick = xToTick(x);
            const double timeSec = (static_cast<double>(tick) / core::kTicksPerBeat) * secPerBeat;
            const double pitch = pitchAt(timeSec);
            const int y = pitchToY(pitch);
            if (first) {
                path.moveTo(x, y);
                first = false;
            } else {
                path.lineTo(x, y);
            }
        }
        if ((clampedEnd - clampedStart) % 3 != 0) {
            const int tick = xToTick(clampedEnd);
            const double timeSec = (static_cast<double>(tick) / core::kTicksPerBeat) * secPerBeat;
            path.lineTo(clampedEnd, pitchToY(pitchAt(timeSec)));
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(pitchColor, 1.8));
        p.drawPath(path);

        // Draw Mode2 draggable control points
        if (m_mode2 && !note.pitchPoints.empty()) {
            const double noteStartMs = note.startTick * msPerTick;
            auto drawDot = [&](int tick, double pitchVal, bool isStart) {
                const QPoint c(tickToX(tick), pitchToY(pitchVal));
                p.setBrush(isStart ? QColor(255, 236, 160) : QColor(255, 255, 255));
                p.setPen(QPen(QColor(190, 90, 60), 1.0));
                p.drawEllipse(c, 3, 3);
            };

            const int pbsTick = static_cast<int>(std::round((noteStartMs + note.pbsTimeMs) / msPerTick));
            drawDot(pbsTick, note.noteNum + note.pbsPitchSemis, true);

            double curMs = note.pbsTimeMs;
            for (const auto& pt : note.pitchPoints) {
                curMs += pt.widthMs;
                const int ptTick = static_cast<int>(std::round((noteStartMs + curMs) / msPerTick));
                drawDot(ptTick, note.noteNum + pt.pitchOffsetSemis, false);
            }
        }
    }

    p.restore();
}

namespace {

/// One value bar of a parameter lane: rounded, with a light vertical gradient. Positive bars are
/// blue and negative (bipolar) bars orange. Selected notes are drawn stronger.
void drawValueBar(QPainter& p, int x, int yTop, int yBottom, bool selected, bool negative) {
    const int w = 9;
    const QRect r(x, std::min(yTop, yBottom), w, std::max(2, std::abs(yBottom - yTop)));
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    if (negative) {
        g.setColorAt(0.0, selected ? QColor(246, 150, 92) : QColor(232, 176, 134));
        g.setColorAt(1.0, selected ? QColor(206, 102, 44) : QColor(190, 130, 88));
    } else {
        g.setColorAt(0.0, selected ? QColor(104, 188, 232) : QColor(164, 200, 224));
        g.setColorAt(1.0, selected ? QColor(34, 116, 178) : QColor(112, 156, 190));
    }
    QPainterPath path;
    path.addRoundedRect(QRectF(r), 3.0, 3.0);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillPath(path, g);
    p.setPen(QPen(QColor(30, 70, 100, selected ? 170 : 90), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.restore();
}

/// Numeric readout above a selected bar.
void drawValueReadout(QPainter& p, int x, int yAnchor, const QString& text) {
    p.save();
    QFont f = p.font();
    f.setBold(true);
    f.setPointSizeF(std::max(6.5, f.pointSizeF() * 0.8));
    p.setFont(f);
    const QRect box(x - 4, yAnchor - 15, 40, 13);
    p.setPen(QColor(36, 96, 140));
    p.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, text);
    p.restore();
}

} // namespace

void PianoRollWidget::drawEnvelopeLane(QPainter& p, const QRect& area) {
    for (const auto& note : m_notes) {
        const int x1 = tickToX(note.startTick);
        const int x2 = tickToX(note.startTick + note.lengthTicks);
        if (x2 < area.left() || x1 > area.right()) continue;

        const double durSec = (static_cast<double>(note.lengthTicks) / core::kTicksPerBeat) * (60.0 / std::max(20.0, m_tempo));
        QPainterPath envPath;
        bool first = true;
        for (int x = std::max(area.left(), x1); x <= std::min(area.right(), x2); x += 3) {
            const double frac = static_cast<double>(x - x1) / std::max(1, x2 - x1);
            const double val = core::evaluateEnvelopeAtTime(note.envelope, frac * durSec, durSec);
            const int y = area.bottom() - 4 - static_cast<int>((val / 1.5) * (area.height() - 10));
            if (first) {
                envPath.moveTo(x, y);
                first = false;
            } else {
                envPath.lineTo(x, y);
            }
        }
        const bool selected = (m_selectedIds.count(note.id) > 0 || note.id == m_selectedNoteId);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(selected ? QColor(36, 130, 195) : QColor(115, 165, 195), 2.0));
        p.drawPath(envPath);

        // Draggable envelope points (p1, p2, p5, p3, p4)
        if (x2 - x1 >= 24 && note.lyric != "R" && note.lyric != "r") {
            p.setPen(QPen(QColor(20, 70, 110), 1.0));
            for (int idx = 1; idx <= 5; ++idx) {
                const QPointF hp = envelopeHandlePos(note, idx);
                const bool active = (m_dragMode == DragMode::EnvelopePoint && m_dragNoteId == note.id &&
                                     m_dragPointIdx == idx);
                p.setBrush(active ? QColor(225, 30, 175)
                                  : (selected ? QColor(36, 130, 195) : QColor(255, 255, 255)));
                p.drawRect(QRectF(hp.x() - 3, hp.y() - 3, 6, 6));
            }
        }
    }
}

void PianoRollWidget::drawPitchBendLane(QPainter& p, const QRect& area) {
    const int midY = area.top() + area.height() / 2;
    const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
    p.setRenderHint(QPainter::Antialiasing, true);
    for (const auto& note : m_notes) {
        if (note.pitchBend.empty()) continue;
        const int x1 = tickToX(note.startTick);
        const int x2 = tickToX(note.startTick + note.lengthTicks);
        if (x2 < area.left() || x1 > area.right()) continue;

        // Sub-pixel coordinates: rounding each 5 ms sample to whole ticks/pixels makes steps.
        const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
        QPainterPath pbPath;
        bool first = true;
        double lastX = 0.0;
        for (size_t i = 0; i < note.pitchBend.size(); ++i) {
            const double tickOffset = (static_cast<double>(i) * 5.0 + note.pbStartMs) / msPerTick;
            const double x = tickToX(note.startTick) + tickOffset * pxPerTick;
            const double norm = std::clamp(note.pitchBend[i] / 1200.0, -1.0, 1.0);
            const double y = midY - norm * (area.height() * 0.44);
            if (first) {
                pbPath.moveTo(x, y);
                first = false;
            } else {
                pbPath.lineTo(x, y);
            }
            lastX = x;
        }
        if (!first) {
            QPainterPath fillPath = pbPath;
            fillPath.lineTo(lastX, midY);
            fillPath.lineTo(tickToX(note.startTick + static_cast<int>(note.pbStartMs / msPerTick)), midY);
            fillPath.closeSubpath();
            p.fillPath(fillPath, QColor(215, 65, 45, 34));
        }
        p.setPen(QPen(QColor(215, 65, 45), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(pbPath);
    }
}

void PianoRollWidget::drawFlagLane(QPainter& p, const QRect& area) {
    const int midY = area.top() + area.height() / 2;
    const bool bipolar = (m_flagMin < 0);
    for (const auto& note : m_notes) {
        const int x = tickToX(note.startTick);
        if (x < area.left() - 20 || x > area.right() + 20) continue;

        const double val = std::clamp(core::getFlagValue(note.flags, m_flagKey, 0.0),
                                      static_cast<double>(m_flagMin),
                                      static_cast<double>(m_flagMax));
        const bool selected = (m_selectedIds.count(note.id) > 0 || note.id == m_selectedNoteId);

        if (bipolar) {
            const double norm = val / static_cast<double>(std::max(1, std::max(-m_flagMin, m_flagMax)));
            const int barH = static_cast<int>(std::abs(norm) * (area.height() * 0.44));
            const int barY = (norm >= 0.0) ? (midY - barH) : midY;
            const int barBottom = (norm >= 0.0) ? midY : (midY + barH);
            drawValueBar(p, x, barY, barBottom, selected, norm < 0.0);
            if (selected) drawValueReadout(p, x, (norm >= 0.0) ? barY : barBottom, QString::number(static_cast<int>(std::round(val))));
        } else {
            const double ratio = (val - m_flagMin) / static_cast<double>(m_flagMax - m_flagMin);
            const int barH = static_cast<int>(ratio * (area.height() - 10));
            const int barY = area.bottom() - 4 - barH;
            drawValueBar(p, x, barY, area.bottom() - 4, selected, false);
            if (selected) drawValueReadout(p, x, barY, QString::number(static_cast<int>(std::round(val))));
        }
    }
}

void PianoRollWidget::drawAutomationLane(QPainter& p, const QRect& area) {
    // Automation drawn per note (Vocaloid / OpenUTAU style): the curve follows each note's own
    // points, and a handle sits at each note start. Velocity is a single value per note.
    auto valueOf = [&](const core::Note& n) {
        if (m_paramMode == ParamMode::Velocity) return static_cast<double>(n.velocity);
        return static_cast<double>(m_paramMode == ParamMode::Modulation ? n.modulation : n.intensity);
    };
    auto yOf = [&](double v) {
        const double ratio = std::clamp(v / 200.0, 0.0, 1.0);
        return static_cast<double>(area.bottom() - 4) - ratio * (area.height() - 10);
    };
    std::vector<const core::Note*> ordered;
    for (const auto& note : m_notes) {
        if (note.lyric == "R" || note.lyric == "r") continue;
        ordered.push_back(&note);
    }
    std::sort(ordered.begin(), ordered.end(), [](const core::Note* a, const core::Note* b) {
        return a->startTick < b->startTick;
    });
    const bool automated = (m_paramMode == ParamMode::Intensity || m_paramMode == ParamMode::Modulation);
    auto curveOf = [&](const core::Note& n) -> const std::vector<core::ValuePoint>& {
        return (m_paramMode == ParamMode::Modulation) ? n.modulationCurve : n.intensityCurve;
    };
    // Value of the note at `offsetMs` from its start: its curve, or the scalar when it has none.
    auto valueAt = [&](const core::Note& n, double offsetMs) {
        const auto& pts = curveOf(n);
        const double base = valueOf(n);
        if (!automated || pts.empty()) return base;
        if (offsetMs <= pts.front().offsetMs) return pts.front().value;
        if (offsetMs >= pts.back().offsetMs) return pts.back().value;
        for (size_t i = 1; i < pts.size(); ++i) {
            if (offsetMs > pts[i].offsetMs) continue;
            const double f = (offsetMs - pts[i-1].offsetMs) / std::max(1e-6, pts[i].offsetMs - pts[i-1].offsetMs);
            return pts[i-1].value + (pts[i].value - pts[i-1].value) * f;
        }
        return base;
    };
    if (!ordered.empty()) {
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath curve;
        QPainterPath fill;
        bool started = false;
        double lastX = 0.0, firstX = 0.0;
        for (const core::Note* np : ordered) {
            const core::Note& n = *np;
            const double x0 = tickToX(n.startTick);
            const double x1 = tickToX(n.startTick + n.lengthTicks);
            const double noteStartMs = ticksToMs(n.startTick);
            const double noteLenMs = ticksToMs(n.startTick + n.lengthTicks) - noteStartMs;
            const int samples = std::max(2, static_cast<int>((x1 - x0) / 3.0));
            for (int k = 0; k <= samples; ++k) {
                const double f = static_cast<double>(k) / samples;
                const double x = x0 + (x1 - x0) * f;
                const double y = yOf(valueAt(n, noteLenMs * f));
                if (!started) {
                    curve.moveTo(x, y);
                    firstX = x;
                    started = true;
                } else if (x >= lastX) {
                    curve.lineTo(x, y);
                }
                lastX = x;
            }
        }
        fill = curve;
        fill.lineTo(lastX, area.bottom());
        fill.lineTo(firstX, area.bottom());
        fill.closeSubpath();
        QLinearGradient fillGrad(0, area.top(), 0, area.bottom());
        fillGrad.setColorAt(0.0, QColor(86, 160, 212, 120));
        fillGrad.setColorAt(1.0, QColor(86, 160, 212, 18));
        p.fillPath(fill, fillGrad);
        p.setPen(QPen(QColor(38, 118, 176), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(curve);

        for (const core::Note* np : ordered) {
            const core::Note& n = *np;
            const bool selected = (m_selectedIds.count(n.id) > 0 || n.id == m_selectedNoteId);
            const double x1 = tickToX(n.startTick);
            const double y = yOf(valueAt(n, 0.0));
            p.setPen(QPen(selected ? QColor(20, 92, 150) : QColor(70, 120, 160), 1.2));
            p.setBrush(selected ? QColor(104, 188, 232) : QColor(255, 255, 255));
            p.drawEllipse(QPointF(x1, y), selected ? 4.0 : 3.0, selected ? 4.0 : 3.0);
            if (selected) drawValueReadout(p, static_cast<int>(x1), static_cast<int>(y), QString::number(static_cast<int>(valueOf(n))));
        }
    }
}

void PianoRollWidget::drawParamLane(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);
    QLinearGradient laneBg(area.topLeft(), area.bottomLeft());
    laneBg.setColorAt(0.0, QColor(246, 248, 251));
    laneBg.setColorAt(1.0, QColor(234, 238, 243));
    p.fillRect(area, laneBg);

    const int midY = area.top() + area.height() / 2;
    // Quarter gridlines (dotted) and a solid baseline, so values can be read against them.
    p.setPen(QPen(QColor(208, 215, 224), 1, Qt::DotLine));
    for (int q = 1; q <= 3; ++q) {
        if (q == 2) continue;
        const int y = area.top() + area.height() * q / 4;
        p.drawLine(area.left(), y, area.right(), y);
    }
    p.setPen(QPen(QColor(178, 188, 200), 1));
    p.drawLine(area.left(), midY, area.right(), midY);

    if (m_paramMode == ParamMode::Envelope) {
        drawEnvelopeLane(p, area);
    } else if (m_paramMode == ParamMode::PitchBend) {
        drawPitchBendLane(p, area);
    } else if (m_paramMode == ParamMode::Flag) {
        drawFlagLane(p, area);
    } else if (m_paramMode == ParamMode::Crossfade) {
        drawCrossfadeLane(p, area);
    } else {
        drawAutomationLane(p, area);
    }
    p.setPen(QColor(145, 155, 168));
    p.drawLine(area.left(), area.top(), area.right(), area.top());
    p.restore();
}

void PianoRollWidget::drawPlayhead(QPainter& p, const QRect& gridArea, const QRect& rulerArea) {
    const int x = tickToX(m_playheadTick);
    if (x < gridArea.left() || x > gridArea.right()) return;

    p.setPen(QPen(QColor(218, 56, 56), 2));
    p.drawLine(x, rulerArea.top(), x, gridArea.bottom());
}

} // namespace utau::ui
