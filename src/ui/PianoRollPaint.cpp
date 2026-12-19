// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
// PianoRollWidget: painting (grid, keyboard, notes, pitch curves, parameter lanes).
#include "ui/PianoRollWidget.hpp"
#include "ui/Translator.hpp"
#include "core/Vibrato.hpp"
#include "core/PitchCurve.hpp"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>

namespace utau::ui {

namespace {

/// a*t + b*(1-t), per channel.
QColor mix(const QColor& a, const QColor& b, double t) {
    auto ch = [&](int x, int y) { return static_cast<int>(std::lround(x * t + y * (1.0 - t))); };
    return QColor(ch(a.red(), b.red()), ch(a.green(), b.green()), ch(a.blue(), b.blue()));
}

/// One device pixel wide whatever the screen scale: a plain 1 px pen is two pixels on a 2x
/// display, which made the grid and note outlines look heavy.
QPen hair(const QColor& c, Qt::PenStyle style = Qt::SolidLine) {
    QPen pen(c, 0, style);
    pen.setCosmetic(true);
    return pen;
}

/// A line a little more visible than `c` on its background (darker on light themes).
QColor stronger(const QColor& c, bool dark) {
    return dark ? c.lighter(135) : c.darker(118);
}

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

    p.fillRect(rect(), m_palette.canvas);
    const QColor frame = mix(m_palette.text, m_palette.panel, 0.4);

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
    p.fillRect(0, 0, kKeyWidth, kRulerHeight, m_palette.panel);
    p.setPen(frame);
    p.drawRect(0, 0, kKeyWidth - 1, kRulerHeight - 1);
    p.setPen(m_palette.tempoInitial);
    p.drawText(QRect(4, 0, kKeyWidth - 8, kRulerHeight), Qt::AlignVCenter | Qt::AlignLeft, m_voicebankName);

    // Bottom-left parameter lane label + classic [!] [A] [w] [P] [~] badges
    p.fillRect(0, gridBottom, kKeyWidth, kParamLaneHeight, m_palette.panel);
    p.setPen(frame);
    p.drawRect(0, gridBottom, kKeyWidth - 1, kParamLaneHeight - 1);
    QString modeLabel = T("Intensity");
    QString rangeLabel = "0 – 200";
    if (m_paramMode == ParamMode::Velocity) { modeLabel = T("Velocity"); }
    else if (m_paramMode == ParamMode::Modulation) { modeLabel = T("Modulation"); }
    else if (m_paramMode == ParamMode::Envelope) { modeLabel = T("Envelope"); rangeLabel = T("volume · p1–p5"); }
    else if (m_paramMode == ParamMode::PitchBend) { modeLabel = T("PitchBend"); rangeLabel = "±1200 ct"; }
    else if (m_paramMode == ParamMode::Crossfade) { modeLabel = T("Crossfade"); rangeLabel = "ms"; }
    else if (m_paramMode == ParamMode::Flag) {
        modeLabel = m_flagLabel;
        rangeLabel = QString("%1 … %2").arg(m_flagMin).arg(m_flagMax);
    }
    p.save();
    QFont titleFont = p.font();
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(m_palette.laneText);
    const QFontMetrics titleMetrics(titleFont);
    p.drawText(QRect(10, gridBottom + 10, kKeyWidth - 16, 18), Qt::AlignLeft | Qt::AlignVCenter,
               titleMetrics.elidedText(modeLabel, Qt::ElideRight, kKeyWidth - 16));
    QFont subFont = p.font();
    subFont.setBold(false);
    subFont.setPointSizeF(std::max(7.0, subFont.pointSizeF() * 0.88));
    p.setFont(subFont);
    p.setPen(mix(m_palette.laneText, m_palette.panel, 0.6));
    const QFontMetrics subMetrics(subFont);
    p.drawText(QRect(10, gridBottom + 30, kKeyWidth - 16, 16), Qt::AlignLeft | Qt::AlignVCenter,
               subMetrics.elidedText(rangeLabel, Qt::ElideRight, kKeyWidth - 16));
    p.restore();

    emit viewPainted();
}

QColor PianoRollWidget::noteBaseColor(const core::Note& note, bool selected) const {
    // UTAU: COLOR_NOTE_NOR / _SEL / _TOP (first of the selection), and the R* keys for rests.
    // A layer with its own color keeps it for unselected notes.
    const bool rest = note.lyric == "R" || note.lyric == "r";
    const bool top = selected && note.id == m_selectedNoteId && m_selectedIds.size() > 1;
    if (selected) {
        if (rest) return top ? m_palette.restTop : m_palette.restSel;
        return top ? m_palette.noteTop : m_palette.noteSel;
    }
    if (rest) return m_palette.rest;
    const bool customLayer = m_activeTrackColor.isValid() && m_activeTrackColor != QColor(0x00, 0xA5, 0xE1);
    return customLayer ? m_activeTrackColor : m_palette.note;
}

bool PianoRollWidget::isSounding(const core::Note& note) const {
    return m_playbackActive && note.lyric != "R" && note.lyric != "r" &&
           m_playheadTick >= note.startTick && m_playheadTick < note.startTick + note.lengthTicks;
}

QColor PianoRollWidget::noteTextColor(const core::Note& note, bool selected) const {
    if (isSounding(note)) return palette().color(QPalette::HighlightedText);
    if (!selected) return m_palette.noteText;
    const bool top = note.id == m_selectedNoteId && m_selectedIds.size() > 1;
    return top ? m_palette.noteTextTop : m_palette.noteTextSel;
}

void PianoRollWidget::drawRuler(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);
    p.fillRect(area, m_palette.rulerBack);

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

        p.setPen(hair(isBar ? m_palette.barLine : m_palette.beatLine));
        p.drawLine(x, isBar ? 0 : area.height() / 2, x, area.bottom());

        if (isBar) {
            p.setPen(m_palette.text);
            p.drawText(x + 4, 1, 48, 12, Qt::AlignVCenter | Qt::AlignLeft,
                       QString::number(beatIdx / 4));
            if (beatIdx == 0) {
                p.setPen(m_palette.tempoInitial);
                p.drawText(x + 4, 11, 64, 12, Qt::AlignVCenter | Qt::AlignLeft,
                           QString::number(m_tempo, 'f', 2));
            }
        }
    }

    p.setPen(hair(mix(m_palette.text, m_palette.rulerBack, 0.35)));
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
        p.fillRect(keyRect, black ? m_palette.blackKey : m_palette.whiteKey);
        p.setPen(hair(stronger(m_palette.rowDivider, m_palette.dark)));
        p.drawLine(0, y + m_rowHeight - 1, kKeyWidth - 1, y + m_rowHeight - 1);

        if ((note % 12) == 0) {
            p.setPen(m_palette.text);
            p.drawText(keyRect.adjusted(4, 0, -6, 0), Qt::AlignVCenter | Qt::AlignRight, noteName(note));
        }
    }

    p.setPen(hair(mix(m_palette.text, m_palette.whiteKey, 0.4)));
    p.drawLine(kKeyWidth - 1, area.top(), kKeyWidth - 1, area.bottom());
    p.restore();
}

void PianoRollWidget::drawGrid(QPainter& p, const QRect& area) {
    p.save();
    p.setClipRect(area);

    for (int note = kMinNote; note <= kMaxNote; ++note) {
        const int y = noteToY(note);
        if (y + m_rowHeight < area.top() || y > area.bottom()) continue;

        const QColor bg = isBlackKey(note) ? m_palette.rowBlack : m_palette.rowWhite;
        p.fillRect(area.left(), y, area.width(), m_rowHeight, bg);

        p.setPen(hair((note % 12) == 0 ? stronger(m_palette.rowDivider, m_palette.dark) : m_palette.rowDivider));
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
            p.setPen(hair(m_palette.barLine));  // COLOR_SEPA1 (classic UTAU magenta)
        } else if (isBeat) {
            p.setPen(hair(m_palette.beatLine)); // COLOR_SEPA2
        } else {
            p.setPen(hair(m_palette.rowDivider));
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
            p.setPen(hair(gBorder, Qt::DashLine));
            p.drawRect(r.adjusted(0, 0, -1, -1));
        }
    }

    QFont f = p.font();
    f.setPointSize(9);
    p.setFont(f);

    const double activeOp = std::clamp(m_activeTrackOpacity, 0.1, 1.0);
    const Ties ties = findTies();
    for (const auto& note : m_notes) {
        const QRect r = noteRect(note);
        if (!r.intersects(area)) continue;

        const bool selected = (m_selectedIds.count(note.id) > 0 || note.id == m_selectedNoteId);
        const bool sounding = isSounding(note);
        const QColor base = sounding ? palette().color(QPalette::Highlight) : noteBaseColor(note, selected);
        // Classic UTAU look: crisp outline with translucent fill + sloped envelope edges
        QColor fill = mix(base, m_palette.rowWhite, sounding ? 0.7 : selected ? 0.35 : 0.42);
        fill.setAlpha(static_cast<int>(std::round((sounding ? 245.0 : selected ? 210.0 : 190.0) * activeOp)));
        QColor border = base;
        border.setAlpha(static_cast<int>(std::round(255.0 * (selected ? std::max(0.45, activeOp) : activeOp))));
        if (m_solidNotes) {
            fill = base;
            border = m_palette.dark ? base.lighter(140) : base.darker(140);
        }

        p.setBrush(fill);
        p.setPen(hair(border));
        p.drawRect(r.adjusted(0, 0, -1, -1));

        // Draw classic UTAU volume envelope curve inside the note
        if (r.width() >= 12 && note.lyric != "R" && note.lyric != "r") {
            const double noteTempo = note.tempoOverride.value_or(m_tempo);
            const double durSec = std::max(0.01, (static_cast<double>(note.lengthTicks) / core::kTicksPerBeat) * (60.0 / std::max(20.0, noteTempo)));
            const double durMs = durSec * 1000.0;
            const auto pts = core::envelopePoints(ties.audible(note), durMs);
            QPolygonF envPoly;
            envPoly.reserve(static_cast<int>(pts.size()));
            for (const auto& pt : pts) {
                const double frac = std::clamp(pt.timeMs / std::max(1e-6, durMs), 0.0, 1.0);
                const double x = r.left() + frac * r.width();
                const double y = r.bottom() - std::clamp(pt.value, 0.0, 1.0) * (r.height() - 2) - 1.0;
                envPoly.append(QPointF(x, y));
            }
            QColor envCol = noteTextColor(note, selected);
            envCol.setAlpha(static_cast<int>(std::round(135.0 * activeOp)));
            p.setBrush(Qt::NoBrush);
            p.setPen(hair(envCol));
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
        p.setPen(noteBaseColor(note, selected));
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
        if (!isSounding(note)) { // the accent fill uses its own text color, no shadow
            QColor shadow = m_palette.rowWhite;
            shadow.setAlpha(220);
            p.setPen(shadow);
            p.drawText(textRect.translated(1, 1), Qt::AlignVCenter | Qt::AlignLeft, lyricStr);
        }
        p.setPen(noteTextColor(note, selected));
        p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, lyricStr);

        // oto.ini entries that sing it, under the note and no wider than it
        const NoteAlias* alias = m_showAliases ? noteAlias(note.id) : nullptr;
        if (alias && !alias->label.isEmpty() && r.width() >= 14) {
            p.setFont(smallFont);
            const QRect aliasRect(r.left() + 1, r.bottom() + 1, r.width() - 2, 12);
            const QString text = p.fontMetrics().elidedText(alias->label, Qt::ElideRight, aliasRect.width());
            p.setPen(m_palette.rowWhite);
            p.drawText(aliasRect.translated(1, 1), Qt::AlignLeft | Qt::AlignTop, text);
            p.setPen(alias->missing ? QColor(218, 56, 56) : m_palette.text);
            p.drawText(aliasRect, Qt::AlignLeft | Qt::AlignTop, text);
        }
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

    const double secPerBeat = 60.0 / std::max(20.0, m_tempo);
    const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);

    for (size_t idx = 0; idx < sorted.size(); ++idx) {
        const auto& note = sorted[idx];
        if (note.lyric == "R" || note.lyric == "r") continue;

        // Draw the span where this note owns the pitch: from its takeover (before the note start)
        // to the next note's, where that note's curve goes on from the same point.
        double minMs = 0.0;
        double maxMs = 0.0;
        core::pitchSpanMs(sorted, idx, m_tempo, m_mode2, minMs, maxMs);
        auto xAtMs = [&](double ms) {
            return tickToXF(note.startTick + ms / msPerTick);
        };
        const double xStart = xAtMs(minMs);
        const double xEnd = xAtMs(maxMs);
        if (xEnd < area.left() || xStart > area.right()) continue;

        const double clampedStart = std::max<double>(area.left(), xStart);
        const double clampedEnd = std::min<double>(area.right(), xEnd);
        if (clampedEnd <= clampedStart) continue;

        // Same curve the synth renders: bends and portamento plus the note's own vibrato.
        auto pitchAt = [&](double timeSec) {
            return core::evaluatePitchAtTime(sorted, idx, timeSec, m_tempo, m_mode2) +
                   core::vibratoCentsAtTime(note, timeSec, m_tempo) / 100.0;
        };
        // One sample per device pixel with fractional coordinates: rounding to whole ticks and
        // pixels every 3 px drew steep bends as visible stairs.
        const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
        const double step = 1.0 / std::max(1.0, devicePixelRatioF());
        auto pointAt = [&](double x) {
            const double tick = (x - kKeyWidth + m_scrollX) / pxPerTick;
            const double timeSec = (tick / core::kTicksPerBeat) * secPerBeat;
            return QPointF(x, pitchToYF(pitchAt(timeSec)));
        };
        QPainterPath path(pointAt(clampedStart));
        for (double x = clampedStart + step; x < clampedEnd; x += step) path.lineTo(pointAt(x));
        path.lineTo(pointAt(clampedEnd));
        p.setBrush(Qt::NoBrush);
        const bool noteSelected = m_selectedIds.count(note.id) > 0 || note.id == m_selectedNoteId;
        p.setPen(QPen(noteSelected ? m_palette.pitchSel : m_palette.pitch, noteSelected ? 1.4 : 1.1,
                      Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); // COLOR_PTCH_*
        p.drawPath(path);

        // Draw Mode2 draggable control points
        if (m_mode2 && !note.pitchPoints.empty()) {
            const double noteStartMs = note.startTick * msPerTick;
            auto drawDot = [&](int tick, double pitchVal, bool isStart) {
                const QPointF c(tickToX(tick), pitchToYF(pitchVal));
                p.setBrush(isStart ? QColor(255, 236, 160) : QColor(255, 255, 255));
                p.setPen(QPen(QColor(190, 90, 60), 1.0));
                p.drawEllipse(c, 3.0, 3.0);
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
    const Ties ties = findTies();
    for (const auto& note : m_notes) {
        const int x1 = tickToX(note.startTick);
        const int x2 = tickToX(note.startTick + note.lengthTicks);
        if (x2 < area.left() || x1 > area.right()) continue;

        const double durSec = (static_cast<double>(note.lengthTicks) / core::kTicksPerBeat) * (60.0 / std::max(20.0, m_tempo));
        const core::Envelope envelope = ties.audible(note);
        QPainterPath envPath;
        bool first = true;
        for (int x = std::max(area.left(), x1); x <= std::min(area.right(), x2); x += 3) {
            const double frac = static_cast<double>(x - x1) / std::max(1, x2 - x1);
            const double val = core::evaluateEnvelopeAtTime(envelope, frac * durSec, durSec);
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
                if (ties.hidesPoint(note.id, idx)) continue;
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

    std::vector<core::Note> sorted = m_notes;
    std::stable_sort(sorted.begin(), sorted.end(), [](const core::Note& a, const core::Note& b) {
        return a.startTick < b.startTick;
    });
    for (size_t idx = 0; idx < sorted.size(); ++idx) {
        const core::Note& note = sorted[idx];
        if (note.lyric == "R" || note.lyric == "r") continue;
        double minMs = 0.0, maxMs = 0.0;
        core::pitchSpanMs(sorted, idx, m_tempo, m_mode2, minMs, maxMs);
        auto bendAt = [&](double ms) { return core::effectiveBendCents(sorted, idx, ms, m_tempo, m_mode2); };
        // Nothing to show on a note without a bend, unless the previous one's carries into it.
        const bool carried = std::abs(bendAt(minMs)) > 0.05;
        if (note.pitchBend.empty() && !carried) continue;
        double from = minMs, to = maxMs;
        if (!carried) from = std::max(from, note.pbStartMs);
        if (!note.pitchBend.empty()) {
            to = std::min(to, std::max(note.pbStartMs + 5.0 * static_cast<double>(note.pitchBend.size() - 1),
                                       carried ? minMs + 200.0 : from));
        } else {
            to = std::min(to, minMs + 200.0); // the longest a carried bend lasts
        }
        auto xAt = [&](double ms) { return tickToXF(note.startTick + ms / msPerTick); };
        if (to <= from || xAt(to) < area.left() || xAt(from) > area.right()) continue;

        auto pointAt = [&](double ms) {
            const double norm = std::clamp(bendAt(ms) / 1200.0, -1.0, 1.0);
            return QPointF(xAt(ms), midY - norm * (area.height() * 0.44));
        };
        QPainterPath pbPath(pointAt(from));
        for (double ms = from + 5.0; ms < to; ms += 5.0) pbPath.lineTo(pointAt(ms));
        pbPath.lineTo(pointAt(to));

        QPainterPath fillPath = pbPath;
        fillPath.lineTo(xAt(to), midY);
        fillPath.lineTo(xAt(from), midY);
        fillPath.closeSubpath();
        p.fillPath(fillPath, QColor(215, 65, 45, 34));
        p.setPen(QPen(QColor(215, 65, 45), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(pbPath);
    }
}

void PianoRollWidget::drawFlagLane(QPainter& p, const QRect& area) {
    const int midY = area.top() + area.height() / 2;
    const bool bipolar = (m_flagMin < 0);
    const double absent = m_flagKey == 'P' ? 86.0 : 0.0; // what the engines use without the flag
    for (const auto& note : m_notes) {
        const int x = tickToX(note.startTick);
        if (x < area.left() - 20 || x > area.right() + 20) continue;

        const double val = std::clamp(core::getFlagValue(note.flags, m_flagKey, absent),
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
    laneBg.setColorAt(0.0, m_palette.laneBack);
    laneBg.setColorAt(1.0, m_palette.dark ? m_palette.laneBack.darker(110) : m_palette.laneBack.darker(104));
    p.fillRect(area, laneBg);

    const int midY = area.top() + area.height() / 2;
    // Quarter gridlines (dotted) and a solid baseline, so values can be read against them.
    p.setPen(hair(m_palette.laneLine, Qt::DotLine));
    for (int q = 1; q <= 3; ++q) {
        if (q == 2) continue;
        const int y = area.top() + area.height() * q / 4;
        p.drawLine(area.left(), y, area.right(), y);
    }
    p.setPen(hair(stronger(m_palette.laneLine, m_palette.dark)));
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
    p.setPen(mix(m_palette.laneText, m_palette.laneBack, 0.35));
    p.drawLine(area.left(), area.top(), area.right(), area.top());
    p.restore();
}

void PianoRollWidget::drawPlayhead(QPainter& p, const QRect& gridArea, const QRect& rulerArea) {
    const int x = tickToX(m_playheadTick);
    if (x < gridArea.left() || x > gridArea.right()) return;

    p.setPen(QPen(QColor(218, 56, 56), 1.0));
    p.drawLine(x, rulerArea.top(), x, gridArea.bottom());
}

} // namespace utau::ui
