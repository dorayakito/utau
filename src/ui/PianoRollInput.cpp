// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
// PianoRollWidget: mouse, wheel and keyboard input.
#include "ui/PianoRollWidget.hpp"
#include "ui/Translator.hpp"
#include "core/PitchCurve.hpp"
#include <QScrollBar>

#include <QKeyEvent>
#include <QHelpEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QToolTip>
#include <QTreeWidget>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace utau::ui {

void PianoRollWidget::mousePressEvent(QMouseEvent* event) {
    const QPoint pos = event->pos();
    const int gridBottom = viewportHeight() - kParamLaneHeight;
    const bool leftButton = event->button() == Qt::LeftButton;

    if (leftButton && pos.x() >= kKeyWidth && pos.y() < kRulerHeight) {
        pressRuler(pos);
        return;
    }
    if (leftButton && pos.x() < kKeyWidth && pos.y() >= kRulerHeight && pos.y() < gridBottom) {
        emit keyAuditionRequested(yToNote(pos.y()));
        return;
    }
    // Crossfade handles live in the Crossfade lane of the footer.
    if (const int xfIdx = hitTestCrossfadeHandle(pos); xfIdx >= 0) {
        if (leftButton) {
            m_dragMode = DragMode::Crossfade;
            m_dragCrossfadeIdx = xfIdx;
            update();
            return;
        }
        if (event->button() == Qt::RightButton) {
            emit crossfadeMenuRequested(m_crossfades[static_cast<size_t>(xfIdx)].nextNoteId, mapToGlobal(pos));
            return;
        }
    }
    if (leftButton && pos.x() >= kKeyWidth && pos.y() >= gridBottom && pos.y() < viewportHeight()) {
        pressParamLane(event);
        return;
    }

    if (pos.x() < kKeyWidth || pos.y() < kRulerHeight || pos.y() >= gridBottom) {
        return;
    }

    if (event->button() == Qt::RightButton) {
        showGridContextMenu(pos);
        return;
    }
    if (!leftButton) return;

    if (m_tool == EditTool::DrawPitch) {
        beginDrawPitch(event);
        return;
    }
    if (m_tool == EditTool::DrawNote) {
        beginDrawNote(pos);
        return;
    }
    pressNoteOrPitchPoint(event);
}

void PianoRollWidget::pressRuler(const QPoint& pos) {
    m_playheadTick = snapTick(xToTick(pos.x()));
    emit playheadMoved(m_playheadTick);
    update();
}

void PianoRollWidget::pressParamLane(QMouseEvent* event) {
    const QPoint pos = event->pos();
    if (m_paramMode == ParamMode::Crossfade) return; // only its handles are editable (see mousePressEvent)
    if (m_paramMode != ParamMode::Envelope) {
        m_dragMode = DragMode::ParamEdit;
        m_lastParamTick = -1;
        mouseMoveEvent(event);
        return;
    }
    int envNoteId = -1, envIdx = -1;
    if (hitTestEnvelopePoint(pos, envNoteId, envIdx)) {
        m_dragMode = DragMode::EnvelopePoint;
        m_dragNoteId = envNoteId;
        m_dragPointIdx = envIdx;
        m_selectedNoteId = envNoteId;
        m_selectedIds = {envNoteId};
        emit noteSelected(envNoteId);
        update();
    }
}

void PianoRollWidget::showGridContextMenu(const QPoint& pos) {
    int ptNoteId = -1, ptIdx = -1;
    if (hitTestPitchPoint(pos, ptNoteId, ptIdx) && ptIdx >= 0) {
        if (auto* n = findNoteById(ptNoteId)) showPitchPointMenu(*n, ptIdx, pos);
        return;
    }

    const int clickTick = xToTick(pos.x());
    core::Note* targetNote = nullptr;
    for (auto& note : m_notes) {
        if (clickTick >= note.startTick && clickTick <= note.startTick + note.lengthTicks) {
            targetNote = &note;
            if (note.id == m_selectedNoteId) break;
        }
    }
    if (targetNote) showNoteMenu(*targetNote, pos);
}

void PianoRollWidget::showPitchPointMenu(core::Note& note, int ptIdx, const QPoint& pos) {
    core::Note* n = &note;
    QMenu menu(this);
    auto setCurve = [this, n, ptIdx](core::PitchCurveType ct) {
        n->pitchPoints[static_cast<size_t>(ptIdx)].curveType = ct;
        emit notesChanged();
        update();
    };
    menu.addAction(T("Curve: S-Curve"), [setCurve]() { setCurve(core::PitchCurveType::S); });
    menu.addAction(T("Curve: Linear"), [setCurve]() { setCurve(core::PitchCurveType::Linear); });
    menu.addAction(T("Curve: R-Curve (Ease-Out)"), [setCurve]() { setCurve(core::PitchCurveType::R); });
    menu.addAction(T("Curve: J-Curve (Ease-In)"), [setCurve]() { setCurve(core::PitchCurveType::J); });
    if (n->pitchPoints.size() > 1) {
        menu.addSeparator();
        menu.addAction(T("Delete Control Point"), [this, n, ptIdx]() {
            n->pitchPoints.erase(n->pitchPoints.begin() + ptIdx);
            emit notesChanged();
            update();
        });
    }
    menu.exec(mapToGlobal(pos));
}

void PianoRollWidget::showNoteMenu(core::Note& note, const QPoint& pos) {
    core::Note* targetNote = &note;
    QMenu menu(this);
    menu.addAction(T("Add Pitch Control Point Here"), [this, targetNote, pos]() {
        const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
        const double clickMs = (xToTick(pos.x()) - targetNote->startTick) * msPerTick;
        const double pitchOff = std::clamp(yToPitch(pos.y()) - targetNote->noteNum, -24.0, 24.0);
        if (targetNote->pitchPoints.empty()) {
            targetNote->pbsTimeMs = std::min(0.0, clickMs - 40.0);
            targetNote->pbsPitchSemis = 0.0;
            targetNote->pitchPoints.push_back({std::max(10.0, clickMs - targetNote->pbsTimeMs), pitchOff, core::PitchCurveType::S});
        } else {
            double endMs = targetNote->pbsTimeMs;
            for (const auto& pt : targetNote->pitchPoints) endMs += pt.widthMs;
            const double width = std::max(10.0, clickMs - endMs);
            targetNote->pitchPoints.push_back({width, pitchOff, core::PitchCurveType::S});
        }
        emit notesChanged();
        update();
    });
    menu.addAction(T("Reset Portamento"), [this, targetNote]() {
        targetNote->pitchPoints.clear();
        syncAutoMode2Connections();
        emit notesChanged();
        update();
    });
    menu.addAction(T("Clear PitchBend (Mode1)"), [this, targetNote]() {
        targetNote->pitchBend.clear();
        emit notesChanged();
        update();
    });
    menu.exec(mapToGlobal(pos));
}

void PianoRollWidget::beginDrawPitch(QMouseEvent* event) {
    const QPoint pos = event->pos();
    const int clickTick = xToTick(pos.x());
    int targetId = -1;
    // Find note at this horizontal tick (regardless of Y so pitch can be drawn above/below the note)
    for (const auto& note : m_notes) {
        if (clickTick >= note.startTick && clickTick <= note.startTick + note.lengthTicks) {
            targetId = note.id;
            if (note.id == m_selectedNoteId) break;
        }
    }
    if (targetId < 0 && m_selectedNoteId >= 0) {
        targetId = m_selectedNoteId;
    }
    if (targetId >= 0) {
        m_selectedNoteId = targetId;
        m_selectedIds = {targetId};
    }
    // Free draw: the stroke is not tied to one note, it can cross notes and start in a rest.
    m_dragMode = DragMode::DrawPitch;
    m_dragNoteId = targetId;
    m_lastPitchTick = -1.0;
    m_dragModified = false;
    if (targetId >= 0) emit noteSelected(targetId);
    mouseMoveEvent(event);
}

void PianoRollWidget::beginDrawNote(const QPoint& pos) {
    core::Note note;
    note.id = nextNoteId();
    note.startTick = snapTick(xToTick(pos.x()));
    note.lengthTicks = std::max(m_snapTicks, m_defaultLengthTicks);
    note.noteNum = yToNote(pos.y());
    note.lyric = "a";
    m_notes.push_back(note);
    m_selectedNoteId = note.id;
    m_selectedIds = {note.id};
    m_dragMode = DragMode::DrawNewNote;
    m_dragNoteId = note.id;
    m_dragStartPos = pos;
    m_dragModified = true;
    emit noteSelected(note.id);
    emit noteAuditionRequested(note);
    update();
}

void PianoRollWidget::pressNoteOrPitchPoint(QMouseEvent* event) {
    const QPoint pos = event->pos();

    // Mode2 pitch point hit takes priority over notes.
    int ptNoteId = -1, ptIdx = -1;
    if (hitTestPitchPoint(pos, ptNoteId, ptIdx)) {
        m_dragMode = DragMode::PitchPoint;
        m_dragNoteId = ptNoteId;
        m_dragPointIdx = ptIdx;
        m_selectedNoteId = ptNoteId;
        m_selectedIds = {ptNoteId};
        emit noteSelected(ptNoteId);
        update();
        return;
    }

    bool onRightEdge = false;
    const int hitId = hitTestNote(pos, onRightEdge);
    if (hitId >= 0) {
        if (event->modifiers() & Qt::ShiftModifier) {
            if (m_selectedIds.erase(hitId)) {
                m_selectedNoteId = m_selectedIds.empty() ? -1 : *m_selectedIds.begin();
                emit noteSelected(m_selectedNoteId);
                update();
                return;
            }
            m_selectedIds.insert(hitId);
        } else if (m_selectedIds.count(hitId) == 0) {
            m_selectedIds = {hitId};
        }
        m_selectedNoteId = hitId;
        emit noteSelected(hitId);

        if (const auto* n = findNoteById(hitId)) {
            m_dragNoteId = hitId;
            m_dragMode = onRightEdge ? DragMode::ResizeRight : DragMode::Move;
            m_dragStartPos = pos;
            m_dragOrigNotes = m_notes;
            m_dragOrigStartTick = n->startTick;
            m_dragOrigLengthTicks = n->lengthTicks;
            m_dragOrigNoteNum = n->noteNum;
            m_lastAuditionedPitch = n->noteNum;
            m_dragModified = false;
            emit noteAuditionRequested(*n);
        }
    } else {
        if (!(event->modifiers() & Qt::ShiftModifier)) {
            m_selectedIds.clear();
            m_selectedNoteId = -1;
            emit noteSelected(-1);
        }
        m_dragMode = DragMode::RubberBand;
        m_dragStartPos = pos;
        m_dragCurPos = pos;
    }
    update();
}

core::Note* PianoRollWidget::pitchBendOwnerAt(int tick) {
    core::Note* inside = nullptr;
    core::Note* next = nullptr;
    core::Note* prev = nullptr;
    for (auto& n : m_notes) {
        if (n.lyric == "R" || n.lyric == "r") continue;
        const int end = n.startTick + n.lengthTicks;
        if (tick >= n.startTick && tick < end) {
            if (!inside || n.startTick > inside->startTick) inside = &n;
        } else if (n.startTick > tick) {
            if (!next || n.startTick < next->startTick) next = &n;
        } else if (!prev || end > prev->startTick + prev->lengthTicks) {
            prev = &n;
        }
    }
    return inside ? inside : (next ? next : prev);
}

void PianoRollWidget::strokePitch(double tick0, double v0, double tick1, double v1,
                                  core::PitchStroke::Value kind) {
    const auto byStart = [](const core::Note& a, const core::Note& b) { return a.startTick < b.startTick; };
    if (!std::is_sorted(m_notes.begin(), m_notes.end(), byStart)) {
        std::stable_sort(m_notes.begin(), m_notes.end(), byStart);
    }
    m_pitchStroke.draw(m_notes, ticksToMs(tick0), v0, ticksToMs(tick1), v1, m_tempo, m_mode2, kind);
}

void PianoRollWidget::mouseMoveEvent(QMouseEvent* event) {
    const QPoint pos = event->pos();

    if (m_dragMode != DragMode::None && !(event->buttons() & Qt::LeftButton)) {
        endStaleDrag();
        return;
    }

    if (m_dragMode == DragMode::None) {
        updateHoverCursor(pos);
        return;
    }

    if (m_dragMode == DragMode::Crossfade) {
        if (m_dragCrossfadeIdx >= 0 && m_dragCrossfadeIdx < static_cast<int>(m_crossfades.size())) {
            const auto& xf = m_crossfades[static_cast<size_t>(m_dragCrossfadeIdx)];
            setCrossfadeLength(m_dragCrossfadeIdx, ticksToMs(std::max(0.0, xToTickF(pos.x()) - xf.startTick)));
            m_dragModified = true;
        }
        update();
        return;
    }

    if (m_dragMode == DragMode::EnvelopePoint) {
        if (auto* n = findNoteById(m_dragNoteId)) {
            setEnvelopePointFromPos(*n, m_dragPointIdx, pos);
            linkEnvelopeNeighbors(*n, m_dragPointIdx);
            m_dragModified = true;
        }
        update();
        return;
    }

    if (m_dragMode == DragMode::RubberBand) {
        dragRubberBand(pos);
        return;
    }

    if (m_dragMode == DragMode::ParamEdit) {
        dragParamLane(pos);
        return;
    }

    if (m_dragMode == DragMode::DrawPitch) {
        dragFreePitch(pos);
        return;
    }

    dragNote(pos);
}

void PianoRollWidget::endStaleDrag() {
    // The button was released outside the widget: finish the drag without a release event.
    m_pitchStroke.finish(m_notes, m_tempo, m_mode2);
    const bool wasModified = m_dragModified;
    m_dragMode = DragMode::None;
    m_dragNoteId = -1;
    m_dragPointIdx = -1;
    m_dragCrossfadeIdx = -1;
    m_lastPitchTick = -1.0;
    m_dragModified = false;
    setCursor(m_tool == EditTool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
    if (wasModified) emit notesChanged();
    update();
}

void PianoRollWidget::updateHoverCursor(const QPoint& pos) {
    const int gridBottom = viewportHeight() - kParamLaneHeight;
    int ptId = -1, ptIdx = -1;
    bool onRightEdge = false;
    const int hitId = hitTestNote(pos, onRightEdge);
    int envId = -1, envIdx = -1;
    if (hitTestCrossfadeHandle(pos) >= 0) {
        setCursor(Qt::SizeHorCursor);
    } else if (pos.y() >= gridBottom && m_paramMode == ParamMode::Envelope &&
               hitTestEnvelopePoint(pos, envId, envIdx)) {
        setCursor(Qt::SizeAllCursor);
    } else if (hitTestPitchPoint(pos, ptId, ptIdx)) {
        setCursor(Qt::PointingHandCursor);
    } else if (hitId >= 0 && onRightEdge) {
        setCursor(Qt::SizeHorCursor);
    } else if (hitId >= 0) {
        setCursor(Qt::OpenHandCursor);
    } else {
        setCursor(m_tool == EditTool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
    }
}

void PianoRollWidget::dragRubberBand(const QPoint& pos) {
    m_dragCurPos = pos;
    const QRect box = QRect(m_dragStartPos, m_dragCurPos).normalized();
    m_selectedIds.clear();
    m_selectedNoteId = -1;
    for (const auto& n : m_notes) {
        if (noteRect(n).intersects(box)) {
            m_selectedIds.insert(n.id);
            if (m_selectedNoteId < 0) m_selectedNoteId = n.id;
        }
    }
    update();
}

void PianoRollWidget::dragParamLane(const QPoint& pos) {
    const int gridBottom = viewportHeight() - kParamLaneHeight;
    const int clickTick = xToTick(pos.x());
    if (m_paramMode == ParamMode::PitchBend) {
        const int midY = gridBottom + kParamLaneHeight / 2;
        const double norm = std::clamp(static_cast<double>(midY - pos.y()) / (kParamLaneHeight * 0.44), -1.0, 1.0);
        const double cents = norm * 1200.0;
        if (m_lastParamTick < 0) {
            m_lastParamTick = clickTick;
            m_lastParamVal = cents;
        }
        strokePitch(m_lastParamTick, m_lastParamVal, clickTick, cents, core::PitchStroke::Value::BendCents);
        m_lastParamTick = clickTick;
        m_lastParamVal = cents;
        m_dragModified = true;
        update();
        return;
    }
    if (m_paramMode == ParamMode::Flag) {
        const double norm = 1.0 - std::clamp(static_cast<double>(pos.y() - gridBottom - 4) / (kParamLaneHeight - 10), 0.0, 1.0);
        const int newVal = static_cast<int>(std::round(m_flagMin + norm * (m_flagMax - m_flagMin)));
        for (auto& n : m_notes) {
            if (clickTick >= n.startTick && clickTick <= n.startTick + n.lengthTicks) {
                n.flags = core::setFlagValue(n.flags, m_flagKey, newVal);
                m_dragModified = true;
                update();
                break;
            }
        }
        return;
    }
    // Curve stroke: the pointer's value is interpolated tick by tick and written into the note
    // that owns each tick, so the drawn line continues across notes (as in the lane's curve).
    const double ratio = 1.0 - std::clamp(static_cast<double>(pos.y() - gridBottom - 4) / (kParamLaneHeight - 10), 0.0, 1.0);
    const double val = ratio * 200.0;
    if (m_lastParamTick < 0) {
        m_lastParamTick = clickTick;
        m_lastParamVal = val;
    }
    const int from = m_lastParamTick;
    const int span = std::abs(clickTick - from);
    const int step = (clickTick >= from) ? 1 : -1;
    const bool automated = (m_paramMode == ParamMode::Intensity || m_paramMode == ParamMode::Modulation);
    const int stride = std::max(1, span / 48);
    for (int k = 0; k <= span; k += stride) {
        const int cur = from + step * k;
        const double t = span > 0 ? static_cast<double>(k) / span : 1.0;
        const double vStroke = std::clamp(m_lastParamVal + (val - m_lastParamVal) * t, 0.0, 200.0);
        const int v = static_cast<int>(std::round(vStroke));
        core::Note* owner = pitchBendOwnerAt(cur);
        if (!owner) continue;
        if (automated) {
            auto& curve = (m_paramMode == ParamMode::Intensity) ? owner->intensityCurve : owner->modulationCurve;
            const double offset = ticksToMs(cur) - ticksToMs(owner->startTick);
            // Replace a point at (almost) the same time, then keep the curve sorted by time.
            curve.erase(std::remove_if(curve.begin(), curve.end(), [&](const core::ValuePoint& pt) {
                return std::abs(pt.offsetMs - offset) < 1.0;
            }), curve.end());
            const auto it = std::lower_bound(curve.begin(), curve.end(), offset,
                [](const core::ValuePoint& pt, double x) { return pt.offsetMs < x; });
            curve.insert(it, core::ValuePoint{offset, vStroke});
        } else if (m_paramMode == ParamMode::Velocity) {
            owner->velocity = v;
        }
    }
    m_lastParamTick = clickTick;
    m_lastParamVal = val;
    m_dragModified = true;
    update();
}

void PianoRollWidget::dragFreePitch(const QPoint& pos) {
    // Free pitch draw: the line follows the pointer whichever note owns each instant, so a stroke
    // crosses notes (and the glides between them) without a break.
    const double tick = xToTickF(pos.x());
    const double midi = yToPitch(pos.y());
    if (m_lastPitchTick < 0.0) {
        m_lastPitchTick = tick;
        m_lastPitchMidi = midi;
    }
    strokePitch(m_lastPitchTick, m_lastPitchMidi, tick, midi, core::PitchStroke::Value::MidiPitch);
    m_lastPitchTick = tick;
    m_lastPitchMidi = midi;
    m_dragModified = true;
    update();
}

void PianoRollWidget::dragNote(const QPoint& pos) {
    auto* n = findNoteById(m_dragNoteId);
    if (!n) return;

    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);

    if (m_dragMode == DragMode::DrawNewNote) {
        const int endTick = snapTick(xToTick(pos.x()));
        n->lengthTicks = std::max(m_snapTicks, endTick - n->startTick);
        m_dragModified = true;
        update();
        return;
    }

    if (m_dragMode == DragMode::PitchPoint) {
        const double noteStartMs = n->startTick * msPerTick;
        const double clickMs = xToTick(pos.x()) * msPerTick - noteStartMs;
        const double pitchOffset = std::clamp(yToPitch(pos.y()) - n->noteNum, -24.0, 24.0);
        if (m_dragPointIdx < 0) {
            n->pbsTimeMs = clickMs;
            n->pbsPitchSemis = pitchOffset;
        } else if (static_cast<size_t>(m_dragPointIdx) < n->pitchPoints.size()) {
            double prevMs = n->pbsTimeMs;
            for (int i = 0; i < m_dragPointIdx; ++i) {
                prevMs += n->pitchPoints[static_cast<size_t>(i)].widthMs;
            }
            n->pitchPoints[static_cast<size_t>(m_dragPointIdx)].widthMs = std::max(5.0, clickMs - prevMs);
            n->pitchPoints[static_cast<size_t>(m_dragPointIdx)].pitchOffsetSemis = pitchOffset;
        }
        m_dragModified = true;
        update();
        return;
    }

    const int deltaTicks = static_cast<int>(std::round((pos.x() - m_dragStartPos.x()) / pxPerTick));

    if (m_dragMode == DragMode::Move) {
        const int deltaRows = static_cast<int>(std::round(static_cast<double>(pos.y() - m_dragStartPos.y()) / m_rowHeight));
        const int snappedDeltaTicks = snapTick(m_dragOrigStartTick + deltaTicks) - m_dragOrigStartTick;
        for (size_t i = 0; i < m_notes.size() && i < m_dragOrigNotes.size(); ++i) {
            if (m_selectedIds.count(m_notes[i].id) > 0 || m_notes[i].id == m_dragNoteId) {
                m_notes[i].startTick = std::max(0, m_dragOrigNotes[i].startTick + snappedDeltaTicks);
                m_notes[i].noteNum = std::clamp(m_dragOrigNotes[i].noteNum - deltaRows, kMinNote, kMaxNote);
            }
        }
        if (n->noteNum != m_lastAuditionedPitch) {
            m_lastAuditionedPitch = n->noteNum;
            emit noteAuditionRequested(*n);
        }
    } else if (m_dragMode == DragMode::ResizeRight) {
        const int rawLen = m_dragOrigLengthTicks + deltaTicks;
        n->lengthTicks = std::max(m_snapTicks, snapTick(rawLen));
    }

    m_dragModified = true;
    update();
}

void PianoRollWidget::mouseReleaseEvent(QMouseEvent* /*event*/) {
    if (m_dragMode == DragMode::RubberBand) {
        if ((m_dragCurPos - m_dragStartPos).manhattanLength() <= 4) {
            m_playheadTick = snapTick(xToTick(m_dragStartPos.x()));
            emit playheadMoved(m_playheadTick);
        } else {
            emit noteSelected(m_selectedNoteId);
        }
    }
    if (m_dragMode != DragMode::None) {
        m_pitchStroke.finish(m_notes, m_tempo, m_mode2);
        const bool wasModified = m_dragModified;
        m_dragMode = DragMode::None;
        m_dragNoteId = -1;
        m_dragPointIdx = -1;
        m_dragCrossfadeIdx = -1;
        m_lastPitchTick = -1.0;
        m_dragModified = false;
        if (wasModified) {
            syncAutoMode2Connections();
        }
        updateScrollBars();
        setCursor(m_tool == EditTool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
        if (wasModified) {
            emit notesChanged();
        }
        update();
    }
}

void PianoRollWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const QPoint pos = event->pos();
    if (pos.x() < kKeyWidth || pos.y() < kRulerHeight || pos.y() > viewportHeight() - kParamLaneHeight) {
        return;
    }

    bool dummy = false;
    const int hitId = hitTestNote(pos, dummy);
    if (hitId >= 0) {
        beginInlineLyricEdit(hitId);
        return;
    }

    core::Note note;
    note.id = nextNoteId();
    note.startTick = snapTick(xToTick(pos.x()));
    note.lengthTicks = std::max(m_snapTicks, m_defaultLengthTicks);
    note.noteNum = yToNote(pos.y());
    note.lyric = "a";

    m_notes.push_back(note);
    syncAutoMode2Connections();
    m_selectedNoteId = note.id;
    m_selectedIds = {note.id};
    updateScrollBars();
    emit noteSelected(note.id);
    emit notesChanged();
    emit noteAuditionRequested(note);
    update();
}

void PianoRollWidget::zoomHorizontallyAt(double factor, double anchorX) {
    if (!(factor > 0.0) || !std::isfinite(factor)) return;
    const double oldPxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    const double anchorOffset = std::max(0.0, anchorX - kKeyWidth);
    const double anchorTick = (anchorOffset + m_scrollX) / oldPxPerTick;

    setHorizontalZoom(m_pixelsPerBeat * factor);

    // Keep the tick under the pointer fixed while zooming
    const double newPxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    m_hScroll->setValue(static_cast<int>(std::lround(anchorTick * newPxPerTick - anchorOffset)));
}

void PianoRollWidget::zoomVerticallyAt(double steps, double anchorY) {
    // Wheel deltas add up; each whole step scales the rows by ~12%, at least one pixel.
    m_rowZoomAccum += steps;
    int whole = static_cast<int>(m_rowZoomAccum);
    if (whole == 0) return;
    m_rowZoomAccum -= whole;

    const double anchorOffset = std::max(0.0, anchorY - kRulerHeight);
    const double anchorRow = (anchorOffset + m_scrollY) / m_rowHeight;
    int h = m_rowHeight;
    for (; whole != 0; whole += (whole > 0 ? -1 : 1)) {
        const int scaled = static_cast<int>(std::lround(h * (whole > 0 ? 1.12 : 1.0 / 1.12)));
        h = (whole > 0) ? std::max(h + 1, scaled) : std::min(h - 1, scaled);
    }
    h = std::clamp(h, kMinRowHeight, kMaxRowHeight);
    if (h == m_rowHeight) return;
    m_rowHeight = h;
    updateScrollBars();
    // Keep the pitch under the pointer fixed while zooming
    m_vScroll->setValue(static_cast<int>(std::lround(anchorRow * m_rowHeight - anchorOffset)));
    if (m_inlineEditNoteId >= 0) commitInlineLyricEdit();
    update();
}

void PianoRollWidget::wheelEvent(QWheelEvent* event) {
    // Trackpads report precise pixel deltas on both axes; mouse wheels report
    // angle deltas (120 per notch). Prefer pixels when available for smooth scrolling.
    const QPoint pixel = event->pixelDelta();
    const QPoint angle = event->angleDelta();
    const bool precise = !pixel.isNull();

    if (event->modifiers() & Qt::ControlModifier) {
        const double dy = precise ? pixel.y() : angle.y() / 8.0; // ~15 units per notch
        if (dy != 0.0) {
            zoomHorizontallyAt(std::pow(1.15, dy / 15.0), event->position().x());
        }
        event->accept();
        return;
    }

    if (event->modifiers() & Qt::AltModifier) {
        // Some platforms move an Alt+wheel delta to the horizontal axis; take whichever is set.
        const QPoint d = precise ? pixel : angle;
        const double raw = (d.y() != 0) ? d.y() : d.x();
        const double steps = precise ? raw / 15.0 : raw / 120.0; // one mouse notch = one step
        if (steps != 0.0) zoomVerticallyAt(steps, event->position().y());
        event->accept();
        return;
    }

    // Angle units are 1 px each, so one mouse notch (120 units) scrolls about 120 px.
    constexpr double kPreciseGain = 1.5;
    double dx = precise ? pixel.x() * kPreciseGain : angle.x();
    double dy = precise ? pixel.y() * kPreciseGain : angle.y();

    // Classic mouse wheels have no horizontal axis: Shift turns vertical into horizontal
    if ((event->modifiers() & Qt::ShiftModifier) && dx == 0.0) {
        dx = dy;
        dy = 0.0;
    }

    if (dx == 0.0 && dy == 0.0) {
        event->ignore();
        return;
    }
    if (dx != 0.0) m_hScroll->setValue(m_hScroll->value() - static_cast<int>(std::lround(dx)));
    if (dy != 0.0) m_vScroll->setValue(m_vScroll->value() - static_cast<int>(std::lround(dy)));
    event->accept();
}

bool PianoRollWidget::event(QEvent* event) {
    // Trackpad pinch gesture -> horizontal zoom around the fingers
    if (event->type() == QEvent::NativeGesture) {
        auto* gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            zoomHorizontallyAt(1.0 + gesture->value(), gesture->position().x());
            event->accept();
            return true;
        }
    }
    // Tab would move the focus to another widget before reaching keyPressEvent.
    if (event->type() == QEvent::KeyPress && m_selectedNoteId >= 0) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (!(key->modifiers() & ~Qt::ShiftModifier) && (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab)) {
            editAdjacentLyric(key->key() == Qt::Key_Backtab || (key->modifiers() & Qt::ShiftModifier) ? -1 : 1);
            return true;
        }
    }
    if (event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        bool onEdge = false;
        const NoteAlias* alias = help->pos().x() >= kKeyWidth ? noteAlias(hitTestNote(help->pos(), onEdge)) : nullptr;
        if (alias && m_dragMode == DragMode::None) QToolTip::showText(help->globalPos(), alias->detail, this);
        else QToolTip::hideText();
        return true;
    }
    return QOpenGLWidget::event(event);
}

bool PianoRollWidget::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Wheel && (watched == m_aliasList || watched == m_aliasList->viewport())) {
        // The list keeps the wheel even at its ends: what it leaves would scroll the piano roll.
        const auto* wheel = static_cast<QWheelEvent*>(event);
        QScrollBar* bar = m_aliasList->verticalScrollBar();
        const int rowHeight = std::max(1, m_aliasList->sizeHintForRow(0));
        const double px = wheel->pixelDelta().isNull() ? wheel->angleDelta().y() / 120.0 * 3.0 * rowHeight
                                                       : wheel->pixelDelta().y();
        m_aliasWheelPx += px;
        const int moved = static_cast<int>(m_aliasWheelPx);
        m_aliasWheelPx -= moved;
        bar->setValue(bar->value() - moved);
        event->accept();
        return true;
    }
    if (watched != m_inlineEdit || event->type() != QEvent::KeyPress) return QOpenGLWidget::eventFilter(watched, event);
    const auto* key = static_cast<QKeyEvent*>(event);
    switch (key->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter: // handled here: the line edit would pass it on, and Enter opens the editor
        commitInlineLyricEdit();
        return true;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        editAdjacentLyric(key->key() == Qt::Key_Backtab || (key->modifiers() & Qt::ShiftModifier) ? -1 : 1);
        return true;
    case Qt::Key_Down:
    case Qt::Key_Up:
        moveAliasChoice(key->key() == Qt::Key_Down ? 1 : -1);
        return true;
    case Qt::Key_PageDown:
    case Qt::Key_PageUp:
        moveAliasChoice(key->key() == Qt::Key_PageDown ? 9 : -9);
        return true;
    case Qt::Key_Escape: // leave the lyric as it was
        m_aliasList->hide();
        m_inlineEditNoteId = -1;
        m_inlineEdit->hide();
        setFocus();
        return true;
    default:
        return QOpenGLWidget::eventFilter(watched, event);
    }
}

void PianoRollWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_X && event->modifiers() == Qt::NoModifier) {
        setSolidNotes(!m_solidNotes);
        return;
    }
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        deleteSelectedNote();
        return;
    }
    if (event->key() == Qt::Key_V && event->modifiers() == Qt::NoModifier && m_selectedNoteId >= 0) {
        beginInlineLyricEdit(m_selectedNoteId);
        showAliasChoices(true);
        return;
    }
    if ((event->key() == Qt::Key_F2 || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        m_selectedNoteId >= 0) {
        beginInlineLyricEdit(m_selectedNoteId);
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_A) {
        selectAll();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_C) {
        copySelected();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_X) {
        cutSelected();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_V) {
        pasteClipboard();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_D) {
        duplicateSelected();
        return;
    }
    if (event->key() == Qt::Key_Home) {
        m_playheadTick = 0;
        emit playheadMoved(0);
        update();
        return;
    }
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
        const int dir = (event->key() == Qt::Key_Right) ? 1 : -1;
        if (event->modifiers() & Qt::ControlModifier) {
            bool resized = false;
            for (auto& n : m_notes) {
                if (m_selectedIds.count(n.id) > 0 || n.id == m_selectedNoteId) {
                    n.lengthTicks = std::max(m_snapTicks, n.lengthTicks + dir * m_snapTicks);
                    resized = true;
                }
            }
            if (resized) {
                updateScrollBars();
                emit notesChanged();
                update();
            }
            return;
        }
        if (!(event->modifiers() & Qt::AltModifier)) {
            selectAdjacentNote(dir, event->modifiers() & Qt::ShiftModifier);
            return;
        }
        const int step = (event->modifiers() & Qt::ShiftModifier) ? core::kTicksPerBeat : m_snapTicks;
        bool moved = false;
        for (auto& n : m_notes) {
            if (m_selectedIds.count(n.id) > 0 || n.id == m_selectedNoteId) {
                n.startTick = std::max(0, n.startTick + dir * step);
                moved = true;
            }
        }
        if (moved) {
            syncAutoMode2Connections();
            updateScrollBars();
            emit notesChanged();
            update();
        }
        return;
    }
    if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
        // Shift, Ctrl or Meta (Command) + Up/Down moves by one octave
        const bool octave = event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::MetaModifier);
        const int step = octave ? 12 : 1;
        const int dir = (event->key() == Qt::Key_Up) ? step : -step;
        bool moved = false;
        for (auto& n : m_notes) {
            if (m_selectedIds.count(n.id) > 0 || n.id == m_selectedNoteId) {
                n.noteNum = std::clamp(n.noteNum + dir, kMinNote, kMaxNote);
                moved = true;
            }
        }
        if (moved) {
            syncAutoMode2Connections();
            revealNote(m_selectedNoteId);
            emit notesChanged();
            update();
        }
        return;
    }
    QOpenGLWidget::keyPressEvent(event);
}

} // namespace utau::ui
