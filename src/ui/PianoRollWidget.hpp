// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/PitchCurve.hpp"
#include "core/ColorTheme.hpp"
#include "core/Models.hpp"

#include <QOpenGLWidget>
#include <cstdint>
#include <functional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QLineEdit;
class QScrollBar;
class QTreeWidget;

namespace utau::ui {

class PianoRollWidget : public QOpenGLWidget {
    Q_OBJECT

public:
    enum class EditTool { Select, DrawNote, DrawPitch };
    enum class ParamMode { Intensity, Velocity, Modulation, Envelope, PitchBend, Flag, Crossfade };

    struct GhostTrack {
        std::vector<core::Note> notes;
        QColor color = QColor(150, 160, 175);
        double opacity = 1.0;
    };

    /// Crossfade between two consecutive notes, in (fractional) ticks on the timeline.
    /// It spans from the incoming note's audio start to the outgoing note's audio end.
    struct Crossfade {
        int prevNoteId = -1;
        int nextNoteId = -1;
        double startTick = 0.0;
        double endTick = 0.0;
        bool explicitLength = false; ///< Length set by the user (VoiceOverlap)
    };

    explicit PianoRollWidget(QWidget* parent = nullptr);

    /// Which oto.ini entries sing a note, resolved by the engine.
    struct NoteAlias {
        QString label;   ///< Drawn under the note
        QString detail;  ///< With sample files and timing (tooltip)
        bool missing = false; ///< Not in the voicebank
    };

    void setCrossfades(std::vector<Crossfade> crossfades);
    void setNoteAliases(std::unordered_map<int, NoteAlias> aliases);
    const NoteAlias* noteAlias(int noteId) const;
    struct AliasChoice { QString alias, file; };
    /// Finds oto.ini aliases for a lyric being typed: (text, note, previous lyric, related ones too).
    using AliasSource = std::function<std::vector<AliasChoice>(const QString&, const core::Note&, const std::string&, bool)>;
    void setAliasSource(AliasSource source) { m_aliasSource = std::move(source); }
    void setShowAliases(bool on) { m_showAliases = on; update(); }
    /// When on, editing the end of a note's envelope mirrors onto the start of the next
    /// adjacent note (and vice versa), and crossfade drags also shape both envelopes.
    void setEnvelopeLink(bool on) { m_envelopeLink = on; }
    /// Solid note bodies (toggled with X) instead of translucent outlines.
    bool solidNotes() const { return m_solidNotes; }
    void setSolidNotes(bool on) { m_solidNotes = on; update(); }
    bool envelopeLink() const { return m_envelopeLink; }

    void setNotes(std::vector<core::Note> notes);
    /// Replaces the notes with an edited copy of the same notes, keeping the selection and view.
    void replaceNotes(std::vector<core::Note> notes);
    const std::vector<core::Note>& notes() const { return m_notes; }

    void setGhostTracks(std::vector<GhostTrack> ghostTracks);
    void setActiveTrackAppearance(const QColor& color, double opacity);
    /// Piano roll colors (UTAU / UTAU Colours theme). Layers with their own color keep it.
    void setColorTheme(const core::ColorTheme& theme);

    void setDefaultNoteLengthTicks(int ticks);
    int defaultNoteLengthTicks() const { return m_defaultLengthTicks; }

    void setEditTool(EditTool tool);
    EditTool editTool() const { return m_tool; }

    void setParamMode(ParamMode mode);
    void setFlagLane(char flagKey, const QString& label, int minVal, int maxVal);
    ParamMode paramMode() const { return m_paramMode; }

    void setSnapTicks(int ticks);
    int snapTicks() const { return m_snapTicks; }

    void setTempo(double bpm);
    void setMode2(bool enabled);
    void setVoicebankName(const QString& name);

    void setPlayheadTick(int tick);
    /// While playing, the note under the playhead is drawn in the system accent color.
    void setPlaybackActive(bool active);
    /// Page-scrolls so the playhead stays on screen during playback. Only follows while the
    /// playhead was visible (so manual scrolling away is respected); `force` always reveals it.
    void followPlayhead(bool force = false);
    /// Continuous: the view scrolls under a playhead held at a third of the width.
    /// Off: page flips when the playhead nears the right edge.
    void setFollowContinuous(bool continuous) { m_followContinuous = continuous; }
    int playheadTick() const { return m_playheadTick; }

    // For the minimap: what is on screen, how to move it, and what to draw.
    struct ViewRange {
        double startTick = 0.0, endTick = 0.0;
        double topPitch = 0.0, bottomPitch = 0.0;
    };
    ViewRange viewRange() const;
    int contentEndTick() const; ///< End of the scrollable timeline, every visible layer included
    void scrollViewTo(double startTick);
    void scrollViewToPitch(double topPitch);
    /// Zooms so that the view spans these ticks. At a zoom limit the start stays, or the end if `keepEnd`.
    void zoomViewTo(double startTick, double endTick, bool keepEnd);
    struct OverviewStyle {
        QColor background, line, note, frame, accent, playhead;
        bool dark = false;
    };
    OverviewStyle overviewStyle() const;
    const std::vector<GhostTrack>& ghostTracks() const { return m_ghostTracks; }
    /// Changes whenever the notes or colors shown in the minimap do.
    std::uint64_t overviewRevision() const;

    void setHorizontalZoom(double pixelsPerBeat);
    double horizontalZoom() const { return m_pixelsPerBeat; }

    int selectedNoteId() const { return m_selectedNoteId; }
    const std::set<int>& selectedNoteIds() const { return m_selectedIds; }
    core::Note* findNoteById(int id);
    void updateNote(const core::Note& updated);
    void deleteSelectedNote();
    void selectAll();
    void copySelected();
    void cutSelected();
    void pasteClipboard();
    void duplicateSelected();

signals:
    void noteSelected(int noteId);
    void notesChanged();
    void noteAuditionRequested(const core::Note& note);
    void keyAuditionRequested(int midiNote);
    void playheadMoved(int tick);
    void crossfadeMenuRequested(int nextNoteId, const QPoint& globalPos); ///< Right click in the Crossfade lane
    void viewPainted(); ///< After every repaint: scroll, zoom, notes or playhead may have changed

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override; ///< Keys of the inline lyric editor

private:
    enum class DragMode { None, Move, ResizeRight, RubberBand, PitchPoint, DrawPitch, DrawNewNote, ParamEdit,
                          Crossfade, EnvelopePoint };

    static constexpr int kKeyWidth = 68;
    static constexpr int kRulerHeight = 24;
    static constexpr int kParamLaneHeight = 88;
    static constexpr int kScrollBarSize = 14;
    static constexpr int kMinNote = 24; // C1
    static constexpr int kMaxNote = 96; // C7

    int viewportWidth() const { return width() - kScrollBarSize; }
    int viewportHeight() const { return height() - kScrollBarSize; }
    int tickToX(int tick) const;
    int xToTick(int x) const;
    int noteToY(int noteNum) const;
    int yToNote(int y) const;
    double yToPitch(int y) const;
    int pitchToY(double pitch) const;
    double pitchToYF(double pitch) const; ///< Unrounded, for smooth curves
    int snapTick(int tick) const;
    QRect noteRect(const core::Note& note) const;
    int hitTestNote(const QPoint& pos, bool& onRightEdge) const;
    bool hitTestPitchPoint(const QPoint& pos, int& outNoteId, int& outPointIdx) const;
    int nextNoteId() const;
    void syncAutoMode2Connections();
    void updateScrollBars();
    void zoomHorizontallyAt(double factor, double anchorX);
    /// Alt+wheel: changes the row height (notes and keyboard), keeping the pitch under anchorY fixed.
    void zoomVerticallyAt(double steps, double anchorY);
    void beginInlineLyricEdit(int noteId);
    void commitInlineLyricEdit();
    void placeInlineLyricEdit();
    /// Fills the alias list under the lyric editor; `related` lists what goes with the lyric (V key).
    void showAliasChoices(bool related);
    void moveAliasChoice(int step);
    /// Selects the next (+1) or previous (-1) note in time; `extend` grows the selection instead.
    void selectAdjacentNote(int dir, bool extend);
    /// Tab: edits the lyric of the next / previous note that is not a rest.
    void editAdjacentLyric(int dir);
    void revealNote(int noteId);
    std::vector<const core::Note*> notesByTime() const;

    // mousePressEvent is dispatched to these, one per interaction area / tool.
    void pressRuler(const QPoint& pos);
    void pressParamLane(QMouseEvent* event);
    void pressNoteOrPitchPoint(QMouseEvent* event);
    void beginDrawPitch(QMouseEvent* event);
    void beginDrawNote(const QPoint& pos);
    void showGridContextMenu(const QPoint& pos);
    void showPitchPointMenu(core::Note& note, int ptIdx, const QPoint& pos);
    void showNoteMenu(core::Note& note, const QPoint& pos);

    // mouseMoveEvent is dispatched to these, one per drag mode.
    void endStaleDrag();
    void updateHoverCursor(const QPoint& pos);
    void dragRubberBand(const QPoint& pos);
    void dragParamLane(const QPoint& pos);
    void dragFreePitch(const QPoint& pos);
    void dragNote(const QPoint& pos);

    void drawRuler(QPainter& p, const QRect& area);
    void drawKeyboard(QPainter& p, const QRect& area);
    void drawGrid(QPainter& p, const QRect& area);
    void drawNotes(QPainter& p, const QRect& area);
    void drawEnvelopeLane(QPainter& p, const QRect& area);
    void drawPitchBendLane(QPainter& p, const QRect& area);
    void drawFlagLane(QPainter& p, const QRect& area);
    void drawAutomationLane(QPainter& p, const QRect& area);
    void drawNoteLabels(QPainter& p, const QRect& area);
    void drawPitchCurves(QPainter& p, const QRect& area);
    /// Note that receives a lane value at `tick`: the note spanning it, else the next note
    /// (its pre-start bend), else the previous one (its tail). Rests are never owners.
    core::Note* pitchBendOwnerAt(int tick);
    /// Writes a stroke segment between two ticks into the Mode1 bend of the notes it covers.
    void strokePitch(double tick0, double v0, double tick1, double v1, core::PitchStroke::Value kind);
    void drawParamLane(QPainter& p, const QRect& area);
    void drawPlayhead(QPainter& p, const QRect& gridArea, const QRect& rulerArea);
    void drawCrossfadeLane(QPainter& p, const QRect& area);
    QColor noteBaseColor(const core::Note& note, bool selected) const;
    QColor noteTextColor(const core::Note& note, bool selected) const;
    bool isSounding(const core::Note& note) const; ///< Under the playhead during playback
    double crossfadeHandleY() const; ///< Y of the drag handles in the Crossfade lane

    // Crossfade / envelope editing helpers
    double tickToXF(double tick) const;
    double xToTickF(double x) const;
    double ticksToMs(double ticks) const;
    double noteDurMs(const core::Note& note) const;
    QRect paramLaneRect() const;
    QPointF envelopeHandlePos(const core::Note& note, int pointIdx) const;
    bool hitTestEnvelopePoint(const QPoint& pos, int& outNoteId, int& outPointIdx) const;
    int hitTestCrossfadeHandle(const QPoint& pos) const;
    core::Note* adjacentNote(const core::Note& note, bool next);
    /// Notes joined by "+": they sound as one, so only the first has an attack and the last a release.
    struct Ties {
        std::unordered_set<int> toPrevious, toNext; ///< Note ids
        bool hidesPoint(int noteId, int pointIdx) const {
            return pointIdx <= 3 ? toPrevious.count(noteId) > 0 : toNext.count(noteId) > 0;
        }
        /// The note's envelope without the parts that do not sound.
        core::Envelope audible(const core::Note& note) const;
    };
    Ties findTies() const;
    void setEnvelopePointFromPos(core::Note& note, int pointIdx, const QPoint& pos);
    void linkEnvelopeNeighbors(const core::Note& edited, int pointIdx);
    void setCrossfadeLength(int crossfadeIdx, double lengthMs);

    std::vector<core::Note> m_notes;
    std::vector<GhostTrack> m_ghostTracks;
    std::vector<Crossfade> m_crossfades;
    bool m_envelopeLink = true;
    bool m_solidNotes = false;
    int m_dragCrossfadeIdx = -1;
    QColor m_activeTrackColor = QColor(0, 165, 225);
    /// Resolved theme colors used by the painter.
    struct Palette {
        QColor whiteKey, blackKey, rowWhite, rowBlack, rowDivider, barLine, beatLine, rulerBack, text;
        QColor note, noteTop, noteSel, noteText, noteTextTop, noteTextSel, rest, restTop, restSel;
        QColor pitch, pitchSel, tempoInitial, tempoChange;
        QColor canvas, panel, laneBack, laneLine, laneText;
        bool dark = false;
    };
    Palette m_palette;
    double m_activeTrackOpacity = 1.0;
    std::vector<core::Note> m_clipboard;
    std::set<int> m_selectedIds;
    int m_selectAnchorId = -1; ///< Fixed end of a Shift+arrow selection
    std::unordered_map<int, NoteAlias> m_noteAliases;
    bool m_showAliases = true;
    int m_selectedNoteId = -1;

    EditTool m_tool = EditTool::Select;
    ParamMode m_paramMode = ParamMode::Intensity;
    char m_flagKey = 'g';
    QString m_flagLabel = "Gender (g)";
    int m_flagMin = -100;
    int m_flagMax = 100;
    int m_snapTicks = core::kTicksPerBeat / 4;
    int m_defaultLengthTicks = core::kTicksPerBeat;
    double m_tempo = 120.0;
    bool m_mode2 = true;
    int m_playheadTick = 0;
    bool m_playbackActive = false;
    QString m_voicebankName = "Default";

    double m_pixelsPerBeat = 120.0;
    int m_rowHeight = 18;
    bool m_followContinuous = true;
    static constexpr int kMinRowHeight = 8;
    static constexpr int kMaxRowHeight = 48;
    double m_rowZoomAccum = 0.0; ///< Sub-step Alt+wheel deltas (trackpads send many small ones)
    int m_scrollX = 0;
    int m_lastFollowX = -1; ///< Playhead x at the previous follow step
    int m_scrollY = 18 * 24;

    QScrollBar* m_hScroll = nullptr;
    QScrollBar* m_vScroll = nullptr;
    QLineEdit* m_inlineEdit = nullptr;
    int m_inlineEditNoteId = -1;
    QTreeWidget* m_aliasList = nullptr; ///< Suggestions of the lyric editor
    AliasSource m_aliasSource;
    double m_aliasWheelPx = 0.0; ///< Part of a pixel left over from the wheel

    DragMode m_dragMode = DragMode::None;
    int m_dragNoteId = -1;
    int m_dragPointIdx = -1; // -1 = PBS start point, >= 0 = pitchPoints[idx]
    QPoint m_dragStartPos;
    QPoint m_dragCurPos;
    std::vector<core::Note> m_dragOrigNotes;
    int m_dragOrigStartTick = 0;
    int m_dragOrigLengthTicks = 0;
    int m_dragOrigNoteNum = 60;
    int m_lastAuditionedPitch = -1;
    int m_lastParamTick = -1;      ///< Last tick of the current lane stroke
    double m_lastParamVal = 0.0;   ///< Value at that tick (0..200, or cents in the PitchBend lane)
    core::PitchStroke m_pitchStroke; ///< Pitch stroke in progress (free draw or PitchBend lane)
    double m_lastPitchTick = -1.0; ///< Last tick written by the free pitch draw (-1 = none)
    double m_lastPitchMidi = 0.0;  ///< Last absolute pitch (MIDI, fractional) written by the free pitch draw
    bool m_dragModified = false;
};

} // namespace utau::ui
