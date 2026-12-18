#include "ui/PianoRollWidget.hpp"
#include "core/PitchCurve.hpp"

#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScrollBar>
#include <QWheelEvent>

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

PianoRollWidget::PianoRollWidget(QWidget* parent)
    : QOpenGLWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(640, 420);

    m_hScroll = new QScrollBar(Qt::Horizontal, this);
    m_vScroll = new QScrollBar(Qt::Vertical, this);

    connect(m_hScroll, &QScrollBar::valueChanged, this, [this](int val) {
        m_scrollX = val;
        update();
    });
    connect(m_vScroll, &QScrollBar::valueChanged, this, [this](int val) {
        m_scrollY = val;
        update();
    });

    m_inlineEdit = new QLineEdit(this);
    m_inlineEdit->hide();
    connect(m_inlineEdit, &QLineEdit::returnPressed, this, &PianoRollWidget::commitInlineLyricEdit);
    connect(m_inlineEdit, &QLineEdit::editingFinished, this, &PianoRollWidget::commitInlineLyricEdit);
}

void PianoRollWidget::setNotes(std::vector<core::Note> notes) {
    m_notes = std::move(notes);
    syncAutoMode2Connections();
    m_selectedIds.clear();
    m_selectedNoteId = m_notes.empty() ? -1 : m_notes.front().id;
    if (m_selectedNoteId >= 0) {
        m_selectedIds.insert(m_selectedNoteId);
    }
    updateScrollBars();
    emit noteSelected(m_selectedNoteId);
    update();
}

void PianoRollWidget::setEditTool(EditTool tool) {
    m_tool = tool;
    setCursor(tool == EditTool::DrawPitch || tool == EditTool::DrawNote ? Qt::CrossCursor : Qt::ArrowCursor);
}

void PianoRollWidget::setParamMode(ParamMode mode) {
    m_paramMode = mode;
    update();
}

void PianoRollWidget::setFlagLane(char flagKey, const QString& label, int minVal, int maxVal) {
    m_paramMode = ParamMode::Flag;
    m_flagKey = flagKey;
    m_flagLabel = label;
    m_flagMin = minVal;
    m_flagMax = std::max(minVal + 1, maxVal);
    update();
}

void PianoRollWidget::setSnapTicks(int ticks) {
    m_snapTicks = std::max(1, ticks);
    update();
}

void PianoRollWidget::setGhostTracks(std::vector<GhostTrack> ghostTracks) {
    m_ghostTracks = std::move(ghostTracks);
    update();
}

void PianoRollWidget::setActiveTrackAppearance(const QColor& color, double opacity) {
    if (color.isValid()) {
        m_activeTrackColor = color;
    }
    m_activeTrackOpacity = std::clamp(opacity, 0.1, 1.0);
    update();
}

void PianoRollWidget::setDefaultNoteLengthTicks(int ticks) {
    m_defaultLengthTicks = std::max(15, ticks);
}

void PianoRollWidget::setTempo(double bpm) {
    m_tempo = std::max(20.0, bpm);
    update();
}

void PianoRollWidget::setMode2(bool enabled) {
    m_mode2 = enabled;
    if (m_mode2) {
        syncAutoMode2Connections();
    }
    update();
}

void PianoRollWidget::setVoicebankName(const QString& name) {
    m_voicebankName = name.isEmpty() ? "Default" : name;
    update();
}

void PianoRollWidget::setPlayheadTick(int tick) {
    const int clamped = std::max(0, tick);
    if (m_playheadTick == clamped) return;
    m_playheadTick = clamped;
    update();
}

void PianoRollWidget::followPlayhead(bool force) {
    if (!m_hScroll) return;
    const int viewLeft = kKeyWidth;
    const int viewRight = viewportWidth();
    const int viewW = std::max(1, viewRight - viewLeft);
    const int x = tickToX(m_playheadTick);

    // Page flip when the playhead reaches 90% of the view; land it at 10% from the left.
    const int flipX = viewLeft + static_cast<int>(viewW * 0.9);
    const bool inView = x >= viewLeft && x <= viewRight;
    const bool wasInView = m_lastFollowX >= viewLeft && m_lastFollowX <= viewRight;

    const bool needsPage = force ? (x < viewLeft || x > flipX)
                                 : (x > flipX && (inView || wasInView));
    if (needsPage) {
        const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
        const int target = static_cast<int>(std::lround(m_playheadTick * pxPerTick)) -
                           static_cast<int>(viewW * 0.1);
        // Extend the scroll range if playback runs past the last note
        if (target > m_hScroll->maximum()) m_hScroll->setMaximum(target);
        m_hScroll->setValue(std::max(0, target));
    }
    m_lastFollowX = tickToX(m_playheadTick);
}

void PianoRollWidget::setHorizontalZoom(double pixelsPerBeat) {
    m_pixelsPerBeat = std::clamp(pixelsPerBeat, 32.0, 480.0);
    updateScrollBars();
    update();
}

core::Note* PianoRollWidget::findNoteById(int id) {
    for (auto& n : m_notes) {
        if (n.id == id) return &n;
    }
    return nullptr;
}

void PianoRollWidget::updateNote(const core::Note& updated) {
    if (auto* existing = findNoteById(updated.id)) {
        *existing = updated;
        updateScrollBars();
        emit notesChanged();
        update();
    }
}

void PianoRollWidget::deleteSelectedNote() {
    if (m_selectedIds.empty() && m_selectedNoteId < 0) return;
    if (m_selectedIds.empty() && m_selectedNoteId >= 0) {
        m_selectedIds.insert(m_selectedNoteId);
    }

    const auto it = std::remove_if(m_notes.begin(), m_notes.end(), [&](const core::Note& n) {
        return m_selectedIds.count(n.id) > 0;
    });
    if (it != m_notes.end()) {
        m_notes.erase(it, m_notes.end());
        syncAutoMode2Connections();
        m_selectedIds.clear();
        m_selectedNoteId = -1;
        updateScrollBars();
        emit noteSelected(-1);
        emit notesChanged();
        update();
    }
}

void PianoRollWidget::selectAll() {
    m_selectedIds.clear();
    for (const auto& n : m_notes) {
        m_selectedIds.insert(n.id);
    }
    m_selectedNoteId = m_notes.empty() ? -1 : m_notes.front().id;
    emit noteSelected(m_selectedNoteId);
    update();
}

void PianoRollWidget::copySelected() {
    m_clipboard.clear();
    for (const auto& n : m_notes) {
        if (m_selectedIds.count(n.id) > 0 || n.id == m_selectedNoteId) {
            m_clipboard.push_back(n);
        }
    }
    std::sort(m_clipboard.begin(), m_clipboard.end(), [](const core::Note& a, const core::Note& b) {
        return a.startTick < b.startTick;
    });
}

void PianoRollWidget::cutSelected() {
    copySelected();
    deleteSelectedNote();
}

void PianoRollWidget::pasteClipboard() {
    if (m_clipboard.empty()) return;
    const int baseTick = m_clipboard.front().startTick;
    const int targetTick = snapTick(m_playheadTick);

    m_selectedIds.clear();
    int nextId = nextNoteId();
    for (auto n : m_clipboard) {
        n.id = nextId++;
        n.startTick = std::max(0, targetTick + (n.startTick - baseTick));
        m_notes.push_back(n);
        m_selectedIds.insert(n.id);
        m_selectedNoteId = n.id;
    }
    syncAutoMode2Connections();
    updateScrollBars();
    emit noteSelected(m_selectedNoteId);
    emit notesChanged();
    update();
}

void PianoRollWidget::duplicateSelected() {
    copySelected();
    if (m_clipboard.empty()) return;

    const int baseTick = m_clipboard.front().startTick;
    int maxEndTick = baseTick;
    for (const auto& n : m_clipboard) {
        maxEndTick = std::max(maxEndTick, n.startTick + n.lengthTicks);
    }

    m_selectedIds.clear();
    int nextId = nextNoteId();
    for (auto n : m_clipboard) {
        n.id = nextId++;
        n.startTick = maxEndTick + (n.startTick - baseTick);
        m_notes.push_back(n);
        m_selectedIds.insert(n.id);
        m_selectedNoteId = n.id;
    }
    syncAutoMode2Connections();
    updateScrollBars();
    emit noteSelected(m_selectedNoteId);
    emit notesChanged();
    update();
}

int PianoRollWidget::tickToX(int tick) const {
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    return kKeyWidth + static_cast<int>(std::round(tick * pxPerTick)) - m_scrollX;
}

int PianoRollWidget::xToTick(int x) const {
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    return static_cast<int>(std::round((x - kKeyWidth + m_scrollX) / pxPerTick));
}

int PianoRollWidget::noteToY(int noteNum) const {
    return kRulerHeight + (kMaxNote - noteNum) * m_rowHeight - m_scrollY;
}

int PianoRollWidget::yToNote(int y) const {
    const int idx = (y - kRulerHeight + m_scrollY) / m_rowHeight;
    return std::clamp(kMaxNote - idx, kMinNote, kMaxNote);
}

double PianoRollWidget::yToPitch(int y) const {
    return static_cast<double>(kMaxNote) - (static_cast<double>(y - kRulerHeight + m_scrollY) / m_rowHeight) + 0.5;
}

int PianoRollWidget::pitchToY(double pitch) const {
    return static_cast<int>(std::round(kRulerHeight + (kMaxNote - pitch + 0.5) * m_rowHeight - m_scrollY));
}

int PianoRollWidget::snapTick(int tick) const {
    if (m_snapTicks <= 1) return std::max(0, tick);
    const int snapped = static_cast<int>(std::round(static_cast<double>(tick) / m_snapTicks)) * m_snapTicks;
    return std::max(0, snapped);
}

QRect PianoRollWidget::noteRect(const core::Note& note) const {
    const int x1 = tickToX(note.startTick);
    const int x2 = tickToX(note.startTick + note.lengthTicks);
    const int y = noteToY(note.noteNum);
    return QRect(x1, y + 1, std::max(6, x2 - x1), m_rowHeight - 2);
}

int PianoRollWidget::hitTestNote(const QPoint& pos, bool& onRightEdge) const {
    onRightEdge = false;
    for (auto it = m_notes.rbegin(); it != m_notes.rend(); ++it) {
        const QRect r = noteRect(*it);
        if (r.contains(pos)) {
            onRightEdge = (pos.x() >= r.right() - 7);
            return it->id;
        }
    }
    return -1;
}

bool PianoRollWidget::hitTestPitchPoint(const QPoint& pos, int& outNoteId, int& outPointIdx) const {
    if (!m_mode2) return false;
    const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
    for (const auto& note : m_notes) {
        if (note.pitchPoints.empty()) continue;
        const double noteStartMs = note.startTick * msPerTick;

        // PBS point (-1)
        const int pbsTick = static_cast<int>(std::round((noteStartMs + note.pbsTimeMs) / msPerTick));
        const QPoint pbsPt(tickToX(pbsTick), pitchToY(note.noteNum + note.pbsPitchSemis));
        if ((pos - pbsPt).manhattanLength() <= 7) {
            outNoteId = note.id;
            outPointIdx = -1;
            return true;
        }

        double curMs = note.pbsTimeMs;
        for (size_t i = 0; i < note.pitchPoints.size(); ++i) {
            curMs += note.pitchPoints[i].widthMs;
            const int ptTick = static_cast<int>(std::round((noteStartMs + curMs) / msPerTick));
            const QPoint pt(tickToX(ptTick), pitchToY(note.noteNum + note.pitchPoints[i].pitchOffsetSemis));
            if ((pos - pt).manhattanLength() <= 7) {
                outNoteId = note.id;
                outPointIdx = static_cast<int>(i);
                return true;
            }
        }
    }
    return false;
}

int PianoRollWidget::nextNoteId() const {
    int maxId = 0;
    for (const auto& n : m_notes) {
        maxId = std::max(maxId, n.id);
    }
    return maxId + 1;
}

void PianoRollWidget::syncAutoMode2Connections() {
    if (!m_mode2 || m_notes.empty()) return;

    std::vector<size_t> order(m_notes.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return m_notes[a].startTick < m_notes[b].startTick;
    });

    for (size_t k = 0; k < order.size(); ++k) {
        core::Note& cur = m_notes[order[k]];
        if (cur.lyric == "R" || cur.lyric == "r") continue;

        const core::Note* prev = nullptr;
        if (k > 0) {
            const core::Note& cand = m_notes[order[k - 1]];
            if (core::isAutoPortamentoNeighbor(cur, cand, m_tempo)) {
                prev = &cand;
            }
        }

        const bool isDefaultAutoPoint =
            (cur.pitchPoints.size() == 1 &&
             std::abs(cur.pitchPoints[0].pitchOffsetSemis) < 1e-4 &&
             std::abs(cur.pitchPoints[0].widthMs - cur.portamentoMs) < 1e-4);

        if (prev) {
            if (cur.pitchPoints.empty()) {
                core::ensureDefaultMode2Points(cur, prev);
            } else if (isDefaultAutoPoint) {
                cur.pbsPitchSemis = static_cast<double>(prev->noteNum - cur.noteNum);
            }
        } else if (isDefaultAutoPoint) {
            cur.pitchPoints.clear();
        }
    }
}

void PianoRollWidget::updateScrollBars() {
    if (!m_hScroll || !m_vScroll) return;

    int maxTick = core::kTicksPerBeat * 16;
    for (const auto& n : m_notes) {
        maxTick = std::max(maxTick, n.startTick + n.lengthTicks + core::kTicksPerBeat * 4);
    }
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    const int contentW = static_cast<int>(maxTick * pxPerTick);
    const int viewW = std::max(1, viewportWidth() - kKeyWidth);
    m_hScroll->setRange(0, std::max(0, contentW - viewW));
    m_hScroll->setPageStep(viewW);
    m_hScroll->setValue(std::clamp(m_scrollX, 0, m_hScroll->maximum()));

    const int contentH = (kMaxNote - kMinNote + 1) * m_rowHeight;
    const int viewH = std::max(1, viewportHeight() - kRulerHeight - kParamLaneHeight);
    m_vScroll->setRange(0, std::max(0, contentH - viewH));
    m_vScroll->setPageStep(viewH);
    m_vScroll->setValue(std::clamp(m_scrollY, 0, m_vScroll->maximum()));
}

void PianoRollWidget::beginInlineLyricEdit(int noteId) {
    auto* note = findNoteById(noteId);
    if (!note) return;
    const QRect r = noteRect(*note);
    m_inlineEditNoteId = noteId;
    m_inlineEdit->setGeometry(r.x(), r.y(), std::max(64, r.width()), r.height());
    m_inlineEdit->setText(QString::fromStdString(note->lyric));
    m_inlineEdit->selectAll();
    m_inlineEdit->show();
    m_inlineEdit->setFocus();
}

void PianoRollWidget::commitInlineLyricEdit() {
    if (m_inlineEditNoteId < 0 || !m_inlineEdit->isVisible()) return;
    const int id = m_inlineEditNoteId;
    m_inlineEditNoteId = -1;
    m_inlineEdit->hide();
    if (auto* note = findNoteById(id)) {
        const std::string newLyric = m_inlineEdit->text().trimmed().toStdString();
        if (!newLyric.empty() && newLyric != note->lyric) {
            note->lyric = newLyric;
            emit notesChanged();
            update();
        }
    }
    setFocus();
}

void PianoRollWidget::resizeEvent(QResizeEvent* event) {
    QOpenGLWidget::resizeEvent(event);
    m_vScroll->setGeometry(width() - kScrollBarSize, kRulerHeight,
                           kScrollBarSize, height() - kRulerHeight - kScrollBarSize);
    m_hScroll->setGeometry(kKeyWidth, height() - kScrollBarSize,
                           width() - kKeyWidth - kScrollBarSize, kScrollBarSize);
    updateScrollBars();
}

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
    drawCrossfades(p, gridArea);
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

        QPainterPath path;
        bool first = true;
        for (int x = clampedStart; x <= clampedEnd; x += 3) {
            const int tick = xToTick(x);
            const double timeSec = (static_cast<double>(tick) / core::kTicksPerBeat) * secPerBeat;
            const double pitch = core::evaluatePitchAtTime(sorted, idx, timeSec, m_tempo, m_mode2);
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
            path.lineTo(clampedEnd, pitchToY(core::evaluatePitchAtTime(sorted, idx, timeSec, m_tempo, m_mode2)));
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
    } else if (m_paramMode == ParamMode::PitchBend) {
        const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
        p.setRenderHint(QPainter::Antialiasing, true);
        for (const auto& note : m_notes) {
            if (note.pitchBend.empty()) continue;
            const int x1 = tickToX(note.startTick);
            const int x2 = tickToX(note.startTick + note.lengthTicks);
            if (x2 < area.left() || x1 > area.right()) continue;

            QPainterPath pbPath;
            bool first = true;
            int lastX = 0;
            for (size_t i = 0; i < note.pitchBend.size(); ++i) {
                const int tick = note.startTick + static_cast<int>((i * 5.0 + note.pbStartMs) / msPerTick);
                const int x = tickToX(tick);
                const double norm = std::clamp(note.pitchBend[i] / 1200.0, -1.0, 1.0);
                const int y = midY - static_cast<int>(norm * (area.height() * 0.44));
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
    } else if (m_paramMode == ParamMode::Flag) {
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
    } else {
        for (const auto& note : m_notes) {
            const int x = tickToX(note.startTick);
            if (x < area.left() - 20 || x > area.right() + 20) continue;

            int val = note.intensity;
            if (m_paramMode == ParamMode::Velocity) val = note.velocity;
            else if (m_paramMode == ParamMode::Modulation) val = note.modulation;

            const double ratio = std::clamp(val / 200.0, 0.0, 1.0);
            const int barH = static_cast<int>(ratio * (area.height() - 10));
            const int barY = area.bottom() - 4 - barH;
            const bool selected = (m_selectedIds.count(note.id) > 0 || note.id == m_selectedNoteId);

            drawValueBar(p, x, barY, area.bottom() - 4, selected, false);
            if (selected) drawValueReadout(p, x, barY, QString::number(val));
        }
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

int PianoRollWidget::hitTestCrossfadeHandle(const QPoint& pos) const {
    for (size_t i = 0; i < m_crossfades.size(); ++i) {
        const auto& xf = m_crossfades[i];
        const auto* next = const_cast<PianoRollWidget*>(this)->findNoteById(xf.nextNoteId);
        if (!next) continue;
        const double hx = tickToXF(xf.endTick);
        const double hy = noteToY(next->noteNum) + 1;
        if (std::abs(hx - pos.x()) <= kHandleRadius + 2 && std::abs(hy - pos.y()) <= kHandleRadius + 2) {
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

void PianoRollWidget::drawCrossfades(QPainter& p, const QRect& area) {
    if (m_crossfades.empty()) return;
    p.save();
    p.setClipRect(area);
    p.setRenderHint(QPainter::Antialiasing, true);
    const double op = std::clamp(m_activeTrackOpacity, 0.1, 1.0);

    for (const auto& xf : m_crossfades) {
        const auto* prev = findNoteById(xf.prevNoteId);
        const auto* next = findNoteById(xf.nextNoteId);
        if (!prev || !next || xf.endTick <= xf.startTick) continue;
        const double x1 = tickToXF(xf.startTick);
        const double x2 = std::max(x1 + 2.0, tickToXF(xf.endTick));
        if (x2 < area.left() || x1 > area.right()) continue;

        const QColor line = xf.explicitLength ? QColor(214, 102, 20) : QColor(232, 150, 60);
        QColor fill = line;
        fill.setAlpha(static_cast<int>(38 * op));

        const double prevTop = noteToY(prev->noteNum) + 1, prevBot = prevTop + m_rowHeight - 2;
        const double nextTop = noteToY(next->noteNum) + 1, nextBot = nextTop + m_rowHeight - 2;

        // Outgoing note fades out (top -> bottom), incoming fades in (bottom -> top)
        const QPolygonF outShape({QPointF(x1, prevTop), QPointF(x2, prevBot), QPointF(x1, prevBot)});
        const QPolygonF inShape({QPointF(x1, nextBot), QPointF(x2, nextTop), QPointF(x2, nextBot)});
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawPolygon(outShape);
        p.drawPolygon(inShape);

        p.setPen(QPen(line, 1.4));
        p.drawLine(QPointF(x1, prevTop), QPointF(x2, prevBot));
        p.drawLine(QPointF(x1, nextBot), QPointF(x2, nextTop));

        // Drag handle at the crossfade end, on the incoming note's top edge
        const QPointF h(x2, nextTop);
        const QPolygonF diamond({h + QPointF(0, -kHandleRadius), h + QPointF(kHandleRadius, 0),
                                 h + QPointF(0, kHandleRadius), h + QPointF(-kHandleRadius, 0)});
        p.setPen(QPen(QColor(90, 45, 10), 1.0));
        p.setBrush(line);
        p.drawPolygon(diamond);

        if (m_dragMode == DragMode::Crossfade) {
            p.setPen(QColor(90, 45, 10));
            p.drawText(QPointF(x2 + 7, nextTop + 4),
                       QString("%1 ms").arg(std::lround(ticksToMs(xf.endTick - xf.startTick))));
        }
    }
    p.restore();
}

void PianoRollWidget::mousePressEvent(QMouseEvent* event) {
    const QPoint pos = event->pos();
    const int gridBottom = viewportHeight() - kParamLaneHeight;

    // Clicking ruler moves playhead
    if (event->button() == Qt::LeftButton && pos.x() >= kKeyWidth && pos.y() < kRulerHeight) {
        m_playheadTick = snapTick(xToTick(pos.x()));
        emit playheadMoved(m_playheadTick);
        update();
        return;
    }

    // Clicking piano keyboard auditions that MIDI note
    if (event->button() == Qt::LeftButton && pos.x() < kKeyWidth && pos.y() >= kRulerHeight && pos.y() < gridBottom) {
        emit keyAuditionRequested(yToNote(pos.y()));
        return;
    }

    // Clicking parameter lane edits Intensity/Velocity/Modulation
    if (event->button() == Qt::LeftButton && pos.x() >= kKeyWidth && pos.y() >= gridBottom && pos.y() < viewportHeight()) {
        if (m_paramMode != ParamMode::Envelope) {
            m_dragMode = DragMode::ParamEdit;
            mouseMoveEvent(event);
        } else {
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
        return;
    }

    // Crossfade handle: drag to set the transition length; right-click for options
    if (const int xfIdx = hitTestCrossfadeHandle(pos); xfIdx >= 0) {
        if (event->button() == Qt::LeftButton) {
            m_dragMode = DragMode::Crossfade;
            m_dragCrossfadeIdx = xfIdx;
            update();
            return;
        }
        if (event->button() == Qt::RightButton) {
            const int nextId = m_crossfades[static_cast<size_t>(xfIdx)].nextNoteId;
            QMenu menu(this);
            menu.addAction("Reset Crossfade to oto.ini", [this, nextId]() {
                if (auto* n = findNoteById(nextId)) {
                    n->voiceOverlapOverrideMs.reset();
                    emit notesChanged();
                    update();
                }
            });
            menu.addAction("Hard Cut (5 ms)", [this, nextId]() {
                if (auto* n = findNoteById(nextId)) {
                    n->voiceOverlapOverrideMs = 5.0;
                    emit notesChanged();
                    update();
                }
            });
            menu.exec(mapToGlobal(pos));
            return;
        }
    }

    if (pos.x() < kKeyWidth || pos.y() < kRulerHeight || pos.y() >= gridBottom) {
        return;
    }

    // Right-click context menu on Mode2 pitch point or note
    if (event->button() == Qt::RightButton) {
        int ptNoteId = -1, ptIdx = -1;
        if (hitTestPitchPoint(pos, ptNoteId, ptIdx) && ptIdx >= 0) {
            if (auto* n = findNoteById(ptNoteId)) {
                QMenu menu(this);
                auto setCurve = [&](core::PitchCurveType ct) {
                    n->pitchPoints[static_cast<size_t>(ptIdx)].curveType = ct;
                    emit notesChanged();
                    update();
                };
                menu.addAction("Curve: S-Curve", [setCurve]() { setCurve(core::PitchCurveType::S); });
                menu.addAction("Curve: Linear", [setCurve]() { setCurve(core::PitchCurveType::Linear); });
                menu.addAction("Curve: R-Curve (Ease-Out)", [setCurve]() { setCurve(core::PitchCurveType::R); });
                menu.addAction("Curve: J-Curve (Ease-In)", [setCurve]() { setCurve(core::PitchCurveType::J); });
                if (n->pitchPoints.size() > 1) {
                    menu.addSeparator();
                    menu.addAction("Delete Control Point", [this, n, ptIdx]() {
                        n->pitchPoints.erase(n->pitchPoints.begin() + ptIdx);
                        emit notesChanged();
                        update();
                    });
                }
                menu.exec(mapToGlobal(pos));
            }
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
        if (targetNote) {
            QMenu menu(this);
            menu.addAction("Add Pitch Control Point Here", [this, targetNote, pos]() {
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
            menu.addAction("Reset Portamento", [this, targetNote]() {
                targetNote->pitchPoints.clear();
                syncAutoMode2Connections();
                emit notesChanged();
                update();
            });
            menu.addAction("Clear PitchBend (Mode1)", [this, targetNote]() {
                targetNote->pitchBend.clear();
                emit notesChanged();
                update();
            });
            menu.exec(mapToGlobal(pos));
        }
        return;
    }

    if (event->button() != Qt::LeftButton) return;

    if (m_tool == EditTool::DrawPitch) {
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
        m_lastPitchTick = -1;
        m_dragModified = false;
        if (targetId >= 0) emit noteSelected(targetId);
        mouseMoveEvent(event);
        return;
    }

    if (m_tool == EditTool::DrawNote) {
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
        return;
    }

    // Check Mode2 pitch point hit first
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
            if (m_selectedIds.count(hitId)) m_selectedIds.erase(hitId);
            else m_selectedIds.insert(hitId);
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

void PianoRollWidget::writePitchBendSample(core::Note& n, double localMs, double cents) {
    auto& pb = n.pitchBend;
    if (pb.empty()) {
        n.pbStartMs = std::floor(localMs / 5.0) * 5.0;
    }
    if (localMs < n.pbStartMs) {
        const int shift = static_cast<int>(std::ceil((n.pbStartMs - localMs) / 5.0));
        pb.insert(pb.begin(), static_cast<size_t>(shift), 0.0);
        n.pbStartMs -= shift * 5.0;
    }
    const size_t idx = static_cast<size_t>(std::max(0.0, std::floor((localMs - n.pbStartMs) / 5.0)));
    if (pb.size() <= idx) pb.resize(idx + 1, 0.0);
    pb[idx] = cents;
}

void PianoRollWidget::mouseMoveEvent(QMouseEvent* event) {
    const QPoint pos = event->pos();
    const int gridBottom = viewportHeight() - kParamLaneHeight;

    if (m_dragMode != DragMode::None && !(event->buttons() & Qt::LeftButton)) {
        const bool wasModified = m_dragModified;
        m_dragMode = DragMode::None;
        m_dragNoteId = -1;
        m_dragPointIdx = -1;
        m_dragCrossfadeIdx = -1;
        m_lastPitchTick = -1;
        m_dragModified = false;
        setCursor(m_tool == EditTool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
        if (wasModified) emit notesChanged();
        update();
        return;
    }

    if (m_dragMode == DragMode::None) {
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
        return;
    }

    if (m_dragMode == DragMode::ParamEdit) {
        const int clickTick = xToTick(pos.x());
        if (m_paramMode == ParamMode::PitchBend) {
            const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
            const int midY = gridBottom + kParamLaneHeight / 2;
            const double norm = std::clamp(static_cast<double>(midY - pos.y()) / (kParamLaneHeight * 0.44), -1.0, 1.0);
            const double cents = norm * 1200.0;
            if (core::Note* owner = pitchBendOwnerAt(clickTick)) {
                writePitchBendSample(*owner, (clickTick - owner->startTick) * msPerTick, cents);
                m_dragModified = true;
                update();
            }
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
        const double ratio = 1.0 - std::clamp(static_cast<double>(pos.y() - gridBottom - 4) / (kParamLaneHeight - 10), 0.0, 1.0);
        const int newVal = static_cast<int>(std::round(ratio * 200.0));
        for (auto& n : m_notes) {
            if (clickTick >= n.startTick && clickTick <= n.startTick + n.lengthTicks) {
                if (m_paramMode == ParamMode::Intensity) n.intensity = newVal;
                else if (m_paramMode == ParamMode::Velocity) n.velocity = newVal;
                else if (m_paramMode == ParamMode::Modulation) n.modulation = newVal;
                m_dragModified = true;
                update();
                break;
            }
        }
        return;
    }

    if (m_dragMode == DragMode::DrawPitch) {
        // Free pitch draw: samples go to whichever note owns each tick, so a stroke crosses notes.
        // Between mouse events, every tick is filled, interpolating the absolute pitch.
        const int tick = xToTick(pos.x());
        const double midi = yToPitch(pos.y());
        if (m_lastPitchTick < 0) {
            m_lastPitchTick = tick;
            m_lastPitchMidi = midi;
        }
        const int from = m_lastPitchTick;
        const int span = std::abs(tick - from);
        const int step = (tick >= from) ? 1 : -1;
        const double msPerTick = 60000.0 / (std::max(20.0, m_tempo) * core::kTicksPerBeat);
        for (int k = 0; k <= span; ++k) {
            const int cur = from + step * k;
            const double t = span > 0 ? static_cast<double>(k) / span : 1.0;
            const double m = m_lastPitchMidi + (midi - m_lastPitchMidi) * t;
            core::Note* owner = pitchBendOwnerAt(cur);
            if (!owner) continue;
            const double localMs = (cur - owner->startTick) * msPerTick;
            const double cents = std::clamp((m - owner->noteNum) * 100.0, -2400.0, 2400.0);
            writePitchBendSample(*owner, localMs, cents);
        }
        m_lastPitchTick = tick;
        m_lastPitchMidi = midi;
        m_dragModified = true;
        update();
        return;
    }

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
        const bool wasModified = m_dragModified;
        m_dragMode = DragMode::None;
        m_dragNoteId = -1;
        m_dragPointIdx = -1;
        m_dragCrossfadeIdx = -1;
        m_lastPitchTick = -1;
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
    return QOpenGLWidget::event(event);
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
    if (event->key() == Qt::Key_F2 && m_selectedNoteId >= 0) {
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
            emit notesChanged();
            update();
        }
        return;
    }
    QOpenGLWidget::keyPressEvent(event);
}

} // namespace utau::ui
