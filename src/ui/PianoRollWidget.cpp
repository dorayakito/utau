// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/PianoRollWidget.hpp"
#include "core/PitchCurve.hpp"

#include <QHeaderView>
#include <QLineEdit>
#include <QTreeWidget>
#include <QResizeEvent>
#include <QScrollBar>

#include <algorithm>
#include <cmath>

namespace utau::ui {

PianoRollWidget::PianoRollWidget(QWidget* parent)
    : QOpenGLWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(640, 420);
    setColorTheme(core::builtinColorThemes().front());

    m_hScroll = new QScrollBar(Qt::Horizontal, this);
    m_vScroll = new QScrollBar(Qt::Vertical, this);

    connect(m_hScroll, &QScrollBar::valueChanged, this, [this](int val) {
        m_scrollX = val;
        placeInlineLyricEdit();
        update();
    });
    connect(m_vScroll, &QScrollBar::valueChanged, this, [this](int val) {
        m_scrollY = val;
        placeInlineLyricEdit();
        update();
    });

    m_inlineEdit = new QLineEdit(this);
    m_inlineEdit->hide();
    m_inlineEdit->installEventFilter(this);
    connect(m_inlineEdit, &QLineEdit::textEdited, this, [this]() { showAliasChoices(false); });

    m_aliasList = new QTreeWidget(this);
    m_aliasList->hide();
    m_aliasList->setColumnCount(2);
    m_aliasList->setHeaderHidden(true);
    m_aliasList->setRootIsDecorated(false);
    m_aliasList->setUniformRowHeights(true);
    // A click keeps the focus in the line edit; losing it would write the typed text first.
    m_aliasList->setFocusProxy(m_inlineEdit);
    m_aliasList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_aliasList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_aliasList->installEventFilter(this);
    m_aliasList->viewport()->installEventFilter(this);
    connect(m_aliasList, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        m_inlineEdit->setText(item->text(0));
        commitInlineLyricEdit();
    });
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

void PianoRollWidget::replaceNotes(std::vector<core::Note> notes) {
    m_notes = std::move(notes);
    syncAutoMode2Connections();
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
    updateScrollBars(); // another layer may end later than this one
    update();
}

void PianoRollWidget::setColorTheme(const core::ColorTheme& theme) {
    auto c = [&](const char* key) {
        const uint32_t rgb = theme.color(key);
        return QColor((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    };
    Palette& pl = m_palette;
    pl.whiteKey = c("COLOR_PIANO1");      pl.blackKey = c("COLOR_PIANO2");
    pl.rowWhite = c("COLOR_ROLL1");       pl.rowBlack = c("COLOR_ROLL2");
    pl.rowDivider = c("COLOR_SHADOW");    pl.barLine = c("COLOR_SEPA1");
    pl.beatLine = c("COLOR_SEPA2");       pl.rulerBack = c("COLOR_BACK");
    pl.text = c("COLOR_FORE");
    pl.note = c("COLOR_NOTE_NOR");        pl.noteTop = c("COLOR_NOTE_TOP");
    pl.noteSel = c("COLOR_NOTE_SEL");     pl.noteText = c("COLOR_NOTE_TNOR");
    pl.noteTextTop = c("COLOR_NOTE_TTOP"); pl.noteTextSel = c("COLOR_NOTE_TSEL");
    pl.rest = c("COLOR_NOTE_RNOR");       pl.restTop = c("COLOR_NOTE_RTOP");
    pl.restSel = c("COLOR_NOTE_RSEL");
    pl.pitch = c("COLOR_PTCH_NOR");       pl.pitchSel = c("COLOR_PTCH_SEL");
    pl.tempoInitial = c("COLOR_TEMPO_ALL"); pl.tempoChange = c("COLOR_TEMPO_NOR");
    // UTAU-RT extensions: a UTAU theme without them gets lanes derived from its roll colors.
    auto ext = [&](const char* key, const QColor& fallback) {
        const auto v = theme.find(key);
        return v ? QColor((*v >> 16) & 0xFF, (*v >> 8) & 0xFF, *v & 0xFF) : fallback;
    };
    pl.canvas = ext("UTAURT_CANVAS", pl.rowBlack);
    pl.panel = ext("UTAURT_PANEL", pl.rulerBack.darker(104));
    pl.laneBack = ext("UTAURT_LANE_BACK", pl.rowWhite);
    pl.laneLine = ext("UTAURT_LANE_LINE", pl.rowDivider);
    pl.laneText = ext("UTAURT_LANE_TEXT", pl.text);
    pl.dark = pl.rowWhite.lightnessF() < 0.45;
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

void PianoRollWidget::setPlaybackActive(bool active) {
    if (m_playbackActive == active) return;
    m_playbackActive = active;
    update();
}

void PianoRollWidget::followPlayhead(bool force) {
    if (!m_hScroll) return;
    const int viewLeft = kKeyWidth;
    const int viewRight = viewportWidth();
    const int viewW = std::max(1, viewRight - viewLeft);
    const int x = tickToX(m_playheadTick);
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    const int playheadPx = static_cast<int>(std::lround(m_playheadTick * pxPerTick));

    if (m_followContinuous) {
        // Hold the playhead at a third of the view; before it gets there the view stays at 0.
        const int target = std::max(0, playheadPx - viewW / 3);
        if (target > m_hScroll->maximum()) m_hScroll->setMaximum(target);
        if (m_hScroll->value() != target) m_hScroll->setValue(target);
        m_lastFollowX = tickToX(m_playheadTick);
        return;
    }

    // Page flip when the playhead reaches 90% of the view; land it at 10% from the left.
    const int flipX = viewLeft + static_cast<int>(viewW * 0.9);
    const bool inView = x >= viewLeft && x <= viewRight;
    const bool wasInView = m_lastFollowX >= viewLeft && m_lastFollowX <= viewRight;

    const bool needsPage = force ? (x < viewLeft || x > flipX)
                                 : (x > flipX && (inView || wasInView));
    if (needsPage) {
        const int target = playheadPx - static_cast<int>(viewW * 0.1);
        // Extend the scroll range if playback runs past the last note
        if (target > m_hScroll->maximum()) m_hScroll->setMaximum(target);
        m_hScroll->setValue(std::max(0, target));
    }
    m_lastFollowX = tickToX(m_playheadTick);
}

int PianoRollWidget::contentEndTick() const {
    int maxTick = core::kTicksPerBeat * 16;
    const auto extend = [&](const std::vector<core::Note>& notes) {
        for (const auto& n : notes) maxTick = std::max(maxTick, n.startTick + n.lengthTicks + core::kTicksPerBeat * 4);
    };
    extend(m_notes);
    for (const auto& g : m_ghostTracks) extend(g.notes);
    return maxTick;
}

PianoRollWidget::ViewRange PianoRollWidget::viewRange() const {
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    const int viewH = std::max(1, viewportHeight() - kRulerHeight - kParamLaneHeight);
    ViewRange v;
    v.startTick = m_scrollX / pxPerTick;
    v.endTick = (m_scrollX + std::max(1, viewportWidth() - kKeyWidth)) / pxPerTick;
    v.topPitch = kMaxNote + 0.5 - static_cast<double>(m_scrollY) / m_rowHeight;
    v.bottomPitch = kMaxNote + 0.5 - static_cast<double>(m_scrollY + viewH) / m_rowHeight;
    return v;
}

void PianoRollWidget::scrollViewTo(double startTick) {
    const double pxPerTick = m_pixelsPerBeat / static_cast<double>(core::kTicksPerBeat);
    m_hScroll->setValue(static_cast<int>(std::lround(std::max(0.0, startTick) * pxPerTick)));
}

void PianoRollWidget::scrollViewToPitch(double topPitch) {
    m_vScroll->setValue(static_cast<int>(std::lround((kMaxNote + 0.5 - topPitch) * m_rowHeight)));
}

void PianoRollWidget::zoomViewTo(double startTick, double endTick, bool keepEnd) {
    const double viewW = std::max(1, viewportWidth() - kKeyWidth);
    setHorizontalZoom(viewW * core::kTicksPerBeat / std::max(1.0, endTick - startTick));
    const double span = viewW * core::kTicksPerBeat / m_pixelsPerBeat; // after the zoom limits
    scrollViewTo(keepEnd ? endTick - span : startTick);
}

PianoRollWidget::OverviewStyle PianoRollWidget::overviewStyle() const {
    OverviewStyle s;
    s.background = m_palette.laneBack;
    s.line = m_palette.laneLine;
    s.note = noteBaseColor(core::Note{}, false);
    s.frame = m_palette.text;
    s.accent = palette().color(QPalette::Highlight);
    s.playhead = QColor(218, 56, 56); // as drawPlayhead
    s.dark = m_palette.dark;
    return s;
}

std::uint64_t PianoRollWidget::overviewRevision() const {
    std::uint64_t h = 14695981039346656037ULL;
    const auto mixIn = [&h](std::uint64_t v) { h = (h ^ v) * 1099511628211ULL; };
    const auto addNotes = [&](const std::vector<core::Note>& notes) {
        mixIn(notes.size());
        for (const auto& n : notes) {
            mixIn(static_cast<std::uint64_t>(n.startTick));
            mixIn(static_cast<std::uint64_t>(n.lengthTicks));
            mixIn(static_cast<std::uint64_t>(n.noteNum * 2 + (n.lyric == "R" || n.lyric == "r" ? 1 : 0)));
        }
    };
    addNotes(m_notes);
    for (const auto& g : m_ghostTracks) {
        addNotes(g.notes);
        mixIn(g.color.rgba());
        mixIn(static_cast<std::uint64_t>(g.opacity * 100.0));
    }
    const OverviewStyle s = overviewStyle();
    for (const QColor& c : {s.background, s.line, s.note}) mixIn(c.rgba());
    return h;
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
    return static_cast<int>(std::round(pitchToYF(pitch)));
}

double PianoRollWidget::pitchToYF(double pitch) const {
    return kRulerHeight + (kMaxNote - pitch + 0.5) * m_rowHeight - m_scrollY;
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

    const int maxTick = contentEndTick();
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
    revealNote(noteId);
    m_inlineEditNoteId = noteId;
    placeInlineLyricEdit();
    m_inlineEdit->setText(QString::fromStdString(note->lyric));
    m_inlineEdit->selectAll();
    m_inlineEdit->show();
    m_inlineEdit->setFocus();
}

void PianoRollWidget::placeInlineLyricEdit() {
    const auto* note = m_inlineEditNoteId >= 0 ? findNoteById(m_inlineEditNoteId) : nullptr;
    if (!note) return;
    const QRect r = noteRect(*note);
    m_inlineEdit->setGeometry(r.x(), r.y(), std::max(64, r.width()), r.height());
    if (m_aliasList->isHidden()) return;
    const int rows = std::min(10, m_aliasList->topLevelItemCount());
    const int w = std::min(340, std::max(120, viewportWidth() - kKeyWidth));
    const int h = rows * std::max(1, m_aliasList->sizeHintForRow(0)) + 2 * m_aliasList->frameWidth();
    const bool below = r.bottom() + 2 + h <= viewportHeight() || r.top() - 2 < h;
    m_aliasList->setGeometry(std::clamp(r.x(), kKeyWidth, std::max(kKeyWidth, viewportWidth() - w)),
                             below ? r.bottom() + 2 : r.top() - 2 - h, w, h);
}

void PianoRollWidget::showAliasChoices(bool related) {
    m_aliasList->clear();
    const auto* note = m_inlineEditNoteId >= 0 ? findNoteById(m_inlineEditNoteId) : nullptr;
    std::vector<AliasChoice> choices;
    if (note && m_aliasSource) {
        std::string previous;
        for (const auto* n : notesByTime()) {
            if (n->startTick >= note->startTick) break;
            const bool touches = n->startTick + n->lengthTicks >= note->startTick - 20;
            previous = touches && !core::isContinuationLyric(n->lyric) ? n->lyric : touches ? previous : std::string();
        }
        choices = m_aliasSource(m_inlineEdit->text(), *note, previous, related);
    }
    if (choices.empty()) {
        m_aliasList->hide();
        return;
    }
    const QColor dim = palette().color(QPalette::Disabled, QPalette::Text);
    QList<QTreeWidgetItem*> items;
    for (const auto& c : choices) {
        auto* item = new QTreeWidgetItem({c.alias, c.file});
        item->setForeground(1, dim);
        item->setToolTip(1, c.file);
        items.push_back(item);
    }
    m_aliasList->addTopLevelItems(items);
    m_aliasList->setColumnWidth(0, 120);
    m_aliasList->setCurrentItem(nullptr); // typing on and pressing Enter keeps what was typed
    m_aliasList->show();
    m_aliasList->raise();
    placeInlineLyricEdit();
}

void PianoRollWidget::moveAliasChoice(int step) {
    if (m_aliasList->isHidden()) {
        showAliasChoices(true);
        return;
    }
    const int count = m_aliasList->topLevelItemCount();
    const int current = m_aliasList->indexOfTopLevelItem(m_aliasList->currentItem());
    const int next = current < 0 ? (step > 0 ? 0 : count - 1) : std::clamp(current + step, 0, count - 1);
    auto* item = m_aliasList->topLevelItem(next);
    m_aliasList->setCurrentItem(item);
    m_inlineEdit->setText(item->text(0)); // what Enter and Tab will write
}

std::vector<const core::Note*> PianoRollWidget::notesByTime() const {
    std::vector<const core::Note*> out;
    out.reserve(m_notes.size());
    for (const auto& n : m_notes) out.push_back(&n);
    std::stable_sort(out.begin(), out.end(),
                     [](const core::Note* a, const core::Note* b) { return a->startTick < b->startTick; });
    return out;
}

void PianoRollWidget::selectAdjacentNote(int dir, bool extend) {
    const auto order = notesByTime();
    if (order.empty()) return;
    const int last = static_cast<int>(order.size()) - 1;
    const auto indexOf = [&](int id) {
        for (int i = 0; i <= last; ++i) if (order[static_cast<size_t>(i)]->id == id) return i;
        return -1;
    };
    int low = -1, high = -1, count = 0;
    for (int i = 0; i <= last; ++i) {
        if (!m_selectedIds.count(order[static_cast<size_t>(i)]->id)) continue;
        if (low < 0) low = i;
        high = i;
        ++count;
    }

    int active;
    if (low < 0) {
        // Nothing selected: start from the playhead.
        active = dir > 0 ? last : 0;
        if (dir > 0) {
            for (int i = last; i >= 0; --i) {
                const auto* n = order[static_cast<size_t>(i)];
                if (n->startTick + n->lengthTicks > m_playheadTick) active = i;
            }
        } else {
            for (int i = 0; i <= last; ++i) if (order[static_cast<size_t>(i)]->startTick < m_playheadTick) active = i;
        }
        extend = false;
    } else if (extend) {
        int anchor = indexOf(m_selectAnchorId);
        active = indexOf(m_selectedNoteId);
        // Not a range made with Shift+arrows: grow the selection on the side of the arrow.
        if (anchor < 0 || active < 0 || std::min(anchor, active) != low || std::max(anchor, active) != high ||
            count != high - low + 1) {
            anchor = dir > 0 ? low : high;
            active = dir > 0 ? high : low;
        }
        active = std::clamp(active + dir, 0, last);
        m_selectAnchorId = order[static_cast<size_t>(anchor)]->id;
        m_selectedIds.clear();
        for (int i = std::min(anchor, active); i <= std::max(anchor, active); ++i) {
            m_selectedIds.insert(order[static_cast<size_t>(i)]->id);
        }
    } else {
        active = std::clamp((dir > 0 ? high : low) + dir, 0, last);
    }
    m_selectedNoteId = order[static_cast<size_t>(active)]->id;
    if (!extend) {
        m_selectAnchorId = m_selectedNoteId;
        m_selectedIds = {m_selectedNoteId};
    }
    revealNote(m_selectedNoteId);
    emit noteSelected(m_selectedNoteId);
    update();
}

void PianoRollWidget::editAdjacentLyric(int dir) {
    const int from = m_inlineEditNoteId >= 0 ? m_inlineEditNoteId : m_selectedNoteId;
    commitInlineLyricEdit();
    const auto order = notesByTime();
    const auto it = std::find_if(order.begin(), order.end(), [&](const core::Note* n) { return n->id == from; });
    if (it == order.end()) return;
    for (auto i = (it - order.begin()) + dir; i >= 0 && i < static_cast<std::ptrdiff_t>(order.size()); i += dir) {
        const core::Note* n = order[static_cast<size_t>(i)];
        if (n->lyric == "R" || n->lyric == "r") continue;
        const int id = n->id;
        m_selectedNoteId = id;
        m_selectAnchorId = id;
        m_selectedIds = {id};
        emit noteSelected(id);
        beginInlineLyricEdit(id);
        update();
        return;
    }
}

void PianoRollWidget::revealNote(int noteId) {
    const auto* note = findNoteById(noteId);
    if (!note) return;
    const QRect r = noteRect(*note);
    const int viewW = viewportWidth() - kKeyWidth;
    if (r.left() < kKeyWidth || std::min(r.right(), r.left() + viewW / 2) > viewportWidth()) {
        m_hScroll->setValue(m_scrollX + r.left() - kKeyWidth - viewW / 4);
    }
    const int bottom = viewportHeight() - kParamLaneHeight;
    if (r.top() < kRulerHeight || r.bottom() > bottom) {
        m_vScroll->setValue(m_scrollY + r.center().y() - (kRulerHeight + bottom) / 2);
    }
}

void PianoRollWidget::setNoteAliases(std::unordered_map<int, NoteAlias> aliases) {
    m_noteAliases = std::move(aliases);
    update();
}

const PianoRollWidget::NoteAlias* PianoRollWidget::noteAlias(int noteId) const {
    const auto it = m_noteAliases.find(noteId);
    return it == m_noteAliases.end() ? nullptr : &it->second;
}

void PianoRollWidget::commitInlineLyricEdit() {
    m_aliasList->hide();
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

} // namespace utau::ui
