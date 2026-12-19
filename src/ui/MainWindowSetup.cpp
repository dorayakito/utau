// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.hpp"
#include "ui/Translator.hpp"
#include "core/PitchCurve.hpp"
#include "ui/OtoEditorWidget.hpp"
#include "ui/PianoRollWidget.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QVBoxLayout>

#include <cmath>
#include <functional>
#include <span>

namespace utau::ui {

namespace {

/// A slider and a typed field for the same bounded value. Dragging the slider only updates the field;
/// `commit` runs when the drag is released, so a drag is one undo step instead of one per pixel.
/// Keyboard and wheel steps commit immediately. Typing in the field moves the slider.
template <typename SpinT>
QWidget* makeSliderRow(SpinT* spin, QWidget* parent, const std::function<void()>& commit) {
    auto* row = new QWidget(parent);
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(6);

    auto* slider = new QSlider(Qt::Horizontal, row);
    slider->setRange(static_cast<int>(std::lround(spin->minimum())), static_cast<int>(std::lround(spin->maximum())));
    slider->setValue(static_cast<int>(std::lround(spin->value())));
    slider->setMinimumWidth(50);
    h->addWidget(slider, 1);
    h->addWidget(spin);

    QObject::connect(slider, &QSlider::valueChanged, [spin, slider, commit](int v) {
        {
            QSignalBlocker block(spin);
            spin->setValue(v);
        }
        if (!slider->isSliderDown()) commit();
    });
    QObject::connect(slider, &QSlider::sliderReleased, [commit]() { commit(); });
    QObject::connect(spin, &SpinT::valueChanged, [spin, slider]() {
        QSignalBlocker block(slider);
        slider->setValue(static_cast<int>(std::lround(spin->value())));
    });
    return row;
}

} // namespace


namespace {

struct NoteValueItem {
    const char* label;
    int ticks;
};

// Note values offered by the Quantize and Length combos (ticks at 480 PPQ).
constexpr NoteValueItem kNoteValues[] = {
    {"1/1 Whole (1920)", 1920},  {"1/2 Half (960)", 960},       {"1/4. Dotted (720)", 720},
    {"1/4 Quarter (480)", 480},  {"1/4T Triplet (320)", 320},   {"1/8. Dotted (360)", 360},
    {"1/8 Eighth (240)", 240},   {"1/8T Triplet (160)", 160},   {"1/16. Dotted (180)", 180},
    {"1/16 16th (120)", 120},    {"1/16T Triplet (80)", 80},    {"1/32 32nd (60)", 60},
    {"1/32T Triplet (40)", 40},  {"1/64 64th (30)", 30},        {"Free / Off", 1},
};

// The Length combo has no 1/32T triplet and no "Free / Off" entry.
void populateNoteValues(QComboBox* combo, bool forLength) {
    for (const auto& v : kNoteValues) {
        if (forLength && (v.ticks == 40 || v.ticks == 1)) continue;
        combo->addItem(v.label, v.ticks);
    }
}

} // namespace

void MainWindow::setupMenuBar() {
    buildFileMenu();
    buildEditMenu();
    buildViewMenu();
    buildToolsMenu();
    buildFeaturesMenu();
    buildHelpMenu();
}

void MainWindow::buildFileMenu() {
    auto* fileMenu = menuBar()->addMenu(T("&File"));
    fileMenu->addAction(T("&New Project"), QKeySequence::New, this, &MainWindow::onNewProject);
    fileMenu->addAction(T("&Open .ust..."), QKeySequence::Open, this, &MainWindow::onOpenUst);
    fileMenu->addAction(T("Import .&ustx (OpenUtau)..."), this, &MainWindow::onImportUstx);
    m_recentMenu = fileMenu->addMenu(T("&Recent Projects"));
    refreshRecentMenu();
    fileMenu->addAction(T("&Save .ust"), QKeySequence::Save, this, &MainWindow::onSaveUst);
    fileMenu->addAction(T("Save .ust &As..."), QKeySequence::SaveAs, this, &MainWindow::onSaveUstAs);
    fileMenu->addAction(T("&Export WAV..."), QKeySequence(Qt::CTRL | Qt::Key_E), this, &MainWindow::onExportWav);
    fileMenu->addSeparator();
    fileMenu->addAction(T("Load &oto.ini..."), this, &MainWindow::onLoadOtoIni);
    fileMenu->addAction(T("Load &Voicebank Folder..."), this, &MainWindow::onLoadVoicebankDir);
    fileMenu->addSeparator();
    fileMenu->addAction(T("E&xit"), QKeySequence::Quit, this, &QWidget::close);
}

void MainWindow::buildEditMenu() {
    auto* editMenu = menuBar()->addMenu(T("&Edit"));
    editMenu->addAction(T("&Undo"), QKeySequence::Undo, this, &MainWindow::onUndo);
    editMenu->addAction(T("&Redo"), QKeySequence::Redo, this, &MainWindow::onRedo);
    editMenu->addSeparator();
    editMenu->addAction(T("Select &All"), QKeySequence::SelectAll, this, [this]() { m_pianoRoll->selectAll(); });
    editMenu->addAction(T("&Copy"), QKeySequence::Copy, this, [this]() { m_pianoRoll->copySelected(); });
    editMenu->addAction(T("Cu&t"), QKeySequence::Cut, this, [this]() { m_pianoRoll->cutSelected(); });
    editMenu->addAction(T("&Paste"), QKeySequence::Paste, this, [this]() { m_pianoRoll->pasteClipboard(); });
    editMenu->addAction(T("&Duplicate"), QKeySequence(Qt::CTRL | Qt::Key_D), this, [this]() { m_pianoRoll->duplicateSelected(); });
    editMenu->addSeparator();
    editMenu->addAction(T("&Delete Selected"), QKeySequence::Delete, this, [this]() { m_pianoRoll->deleteSelectedNote(); });
}

void MainWindow::buildViewMenu() {
    auto* viewMenu = menuBar()->addMenu(T("&View"));
    viewMenu->addAction(T("Zoom In"), QKeySequence::ZoomIn, this, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() * 1.25);
    });
    viewMenu->addAction(T("Zoom Out"), QKeySequence::ZoomOut, this, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() / 1.25);
    });
    viewMenu->addSeparator();
    auto* followAct = viewMenu->addAction(T("Follow Playhead"));
    followAct->setCheckable(true);
    followAct->setChecked(m_settings.followPlayhead);
    followAct->setShortcut(QKeySequence(Qt::Key_F));
    connect(followAct, &QAction::toggled, this, [this](bool on) {
        m_settings.followPlayhead = on;
        m_settings.save();
        if (on && m_playing) m_pianoRoll->followPlayhead(true);
        statusBar()->showMessage(on ? T("Follow playhead: on") : T("Follow playhead: off"));
    });
    auto* continuousAct = viewMenu->addAction(T("Continuous Scroll"));
    continuousAct->setCheckable(true);
    continuousAct->setChecked(m_settings.followContinuous);
    continuousAct->setToolTip(T("Off: scroll a page at a time"));
    connect(continuousAct, &QAction::toggled, this, [this](bool on) {
        m_settings.followContinuous = on;
        m_settings.save();
        m_pianoRoll->setFollowContinuous(on);
        if (m_playing && m_settings.followPlayhead) m_pianoRoll->followPlayhead(true);
    });
}

void MainWindow::buildToolsMenu() {
    auto* toolsMenu = menuBar()->addMenu(T("&Tools"));
    toolsMenu->addAction(T("&Settings..."), QKeySequence(Qt::CTRL | Qt::Key_Comma), this, &MainWindow::onOpenSettings);
    toolsMenu->addSeparator();
    toolsMenu->addAction(T("Auto Crossfade (&ACPT)"), this, &MainWindow::applyAutoCrossfade);
    toolsMenu->addAction(T("Reset Envelopes"), this, &MainWindow::resetAllEnvelopes);
    toolsMenu->addAction(T("Auto &Vibrato (Selected)"), [this]() {
        auto notes = m_pianoRoll->notes();
        const auto& sel = m_pianoRoll->selectedNoteIds();
        for (auto& n : notes) {
            if (sel.count(n.id) > 0 || n.id == m_pianoRoll->selectedNoteId()) {
                n.vibratoLengthPct = 65.0;
                n.vibratoPeriodMs = 175.0;
                n.vibratoDepthCents = 38.0;
            }
        }
        m_pianoRoll->setNotes(std::move(notes));
        onNotesChanged();
        statusBar()->showMessage(T("Auto vibrato applied to selected notes."));
    });
    toolsMenu->addSeparator();
    auto* autoVcvAct = toolsMenu->addAction(T("Auto &VCV (Romaji / Hiragana)"));
    autoVcvAct->setCheckable(true);
    autoVcvAct->setChecked(m_vbCache.autoVcv());
    connect(autoVcvAct, &QAction::toggled, this, [this](bool checked) {
        if (m_playing) onStop(); else stopRenderThread();
        m_vbCache.setAutoVcv(checked);
        m_synth.clearCache();
        statusBar()->showMessage(checked ? T("Auto VCV enabled.") : T("Auto VCV disabled (exact alias mode)."));
    });
    toolsMenu->addAction(T("&Prefix Map..."), this, &MainWindow::openPrefixMapDialog);
    toolsMenu->addSeparator();
    auto* clearCacheAct = toolsMenu->addAction(T("Clear Cache"), this, &MainWindow::clearAllCaches);
    connect(toolsMenu, &QMenu::aboutToShow, this, [this, clearCacheAct]() {
        const double mb = cacheUsageBytes() / (1024.0 * 1024.0);
        clearCacheAct->setText(T("Clear &Cache (%1 MB)").arg(mb, 0, 'f', mb < 10 ? 1 : 0));
    });
    m_pluginsMenu = toolsMenu->addMenu(T("&Plugins"));
    refreshPluginsMenu();
}

void MainWindow::buildHelpMenu() {
    auto* helpMenu = menuBar()->addMenu(T("&Help"));
    helpMenu->addAction(T("Keyboard &Shortcuts"), QKeySequence::HelpContents, this, [this]() {
        QMessageBox::information(this, T("Keyboard Shortcuts - UTAU-RT"),
            T("<b>Transport & Navigation</b><br>"
            "• <b>Space</b>: Play / Stop<br>"
            "• <b>Home</b>: Move playhead to start<br>"
            "• <b>Ctrl + Scroll</b>: Horizontal zoom<br>"
            "• <b>Alt + Scroll</b>: Row height<br>"
            "• <b>Shift + Scroll</b>: Horizontal scroll<br><br>"
            "<b>Tools (in Piano Roll)</b><br>"
            "• <b>1</b> or <b>V</b>: Arrow (Select / Move / Mode2 Nodes)<br>"
            "• <b>2</b> or <b>B</b>: Pencil (Draw Note)<br>"
            "• <b>3</b> or <b>P</b>: Pencil (Draw Pitch Mode1)<br>"
            "• <b>M</b>: Toggle Mode2<br>"
            "• <b>G</b> / <b>Shift+G</b>: Add Mode2 nodes / Clear pitch<br><br>"
            "<b>Note Editing & Files</b><br>"
            "• <b>Double-click</b> or <b>F2</b>: Edit lyric inline<br>"
            "• <b>Up / Down</b> (<b>Shift + Up / Down</b>): Transpose ±1 semitone (±1 octave)<br>"
            "• <b>Left / Right</b> (<b>Shift + Left / Right</b>): Nudge time (±snap / ±1 beat)<br>"
            "• <b>Ctrl + Left / Right</b>: Resize note length (±snap)<br>"
            "• <b>Ctrl+A / C / X / V / D</b>: Select All / Copy / Cut / Paste / Duplicate<br>"
            "• <b>Ctrl+Z / Ctrl+Y</b>: Undo / Redo<br>"
            "• <b>Ctrl+S / Ctrl+Shift+S / Ctrl+E</b>: Save / Save As / Export WAV<br>"
            "• <b>Ctrl+,</b>: Settings | <b>Delete</b>: Delete selected"));
    });
    helpMenu->addAction(T("About UTAU-RT"), [this]() {
        QMessageBox::about(
            this, T("About UTAU-RT"),
            T("<p><b>UTAU-RT 0.1.0</b></p>"
            "<p>A Free and Open Source (FOSS) version of UTAU built natively for Linux, "
            "faithful to the classic legacy UTAU workflow and interface.</p>"
            "<p>Copyright © 2026 VictorSviartkliff. Free software, distributed under the "
            "<a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">GNU General Public License, version 3</a>, "
            "with absolutely no warranty.</p>"
            "<p><b>Credits &amp; Third-Party Libraries:</b><br>"
            "• <b>Tainah</b> by Studio Pomar (built in natively, LGPL-3.0): "
            "<a href=\"https://github.com/studiopomar/Tainah-rt\">github.com/studiopomar/Tainah-rt</a><br>"
            "• <b>world4utau</b> by Ameya (GPL-3.0, built in natively): "
            "<a href=\"https://github.com/studiopomar/w4u-rt\">github.com/studiopomar/w4u-rt</a><br>"
            "• <b>macres</b> by titinko, from tn_fnds (GPL-3.0, built in natively): "
            "<a href=\"https://github.com/studiopomar/macres-rt\">github.com/studiopomar/macres-rt</a><br>"
            "• <b>libpyin</b> and <b>libgvps</b> by Kanru Hua (BSD, F0 estimation in macres): "
            "<a href=\"https://github.com/Sleepwalking\">github.com/Sleepwalking</a><br>"
            "• <b>r8brain-free-src</b> by Aleksey Vaneev (MIT, sample rate conversion): "
            "<a href=\"https://github.com/avaneev/r8brain-free-src\">github.com/avaneev/r8brain-free-src</a><br>"
            "• <b>wavtool-yawu</b> by StarBrilliant (m13253, LGPL-3.0): "
            "<a href=\"https://github.com/m13253/wavtool-yawu\">github.com/m13253/wavtool-yawu</a><br>"
            "• <b>miniaudio</b> by David Reid (mackron, MIT-0 / Unlicense): "
            "<a href=\"https://github.com/mackron/miniaudio\">github.com/mackron/miniaudio</a><br>"
            "• <b>Qt 6</b> by The Qt Company (LGPL-3.0 / GPL-3.0): "
            "<a href=\"https://www.qt.io/\">qt.io</a><br>"
            "• <b>UTAU Colours 2023</b> by HowlingFoxRouko, based on <b>utaucolors</b> by Ameya-P "
            "(color theme format; UTAU-RT reads and writes its theme lists): "
            "<a href=\"https://github.com/HowlingFoxRouko/UtauColours2023\">github.com/HowlingFoxRouko/UtauColours2023</a><br>"
            "• <b>yaml-cpp</b> by Jesse Beder (MIT, .ustx import): "
            "<a href=\"https://github.com/jbeder/yaml-cpp\">github.com/jbeder/yaml-cpp</a><br>"
            "• <b>UtauV</b> (MIT, fork of OpenUtau): the harmony generator and the AutoPitch pipeline are ported "
            "from it: <a href=\"https://github.com/emeraldsingers/UtauV\">github.com/emeraldsingers/UtauV</a><br>"
            "• <b>AutoPitch Curve</b> model by asoqwer: downloaded from the UtauV package list when installed "
            "in Features<br>"
            "• <b>ONNX Runtime</b> by Microsoft (MIT): runs the AutoPitch model, downloaded when installed: "
            "<a href=\"https://github.com/microsoft/onnxruntime\">github.com/microsoft/onnxruntime</a><br>"
            "• <b>UTAU</b> by Ameya/Ayame (classic .ust / oto.ini format inspiration): "
            "<a href=\"https://utau2008.xrea.jp/\">utau2008.xrea.jp</a></p>"));
    });
}

void MainWindow::setupToolBar() {
    auto* tb = addToolBar("Classic UTAU");
    tb->setMovable(false);

    auto* headerWidget = new QWidget(this);
    auto* rootH = new QHBoxLayout(headerWidget);
    rootH->setContentsMargins(4, 3, 4, 3);
    rootH->setSpacing(8);

    m_vbIconLabel = new QLabel(headerWidget);
    m_vbIconLabel->setFixedSize(48, 48);
    m_vbIconLabel->setFrameShape(QFrame::Box);
    m_vbIconLabel->setAlignment(Qt::AlignCenter);
    QPixmap defaultIcon(48, 48);
    defaultIcon.fill(QColor(248, 248, 252));
    {
        QPainter ip(&defaultIcon);
        ip.setPen(QPen(QColor(115, 75, 200), 2));
        ip.drawEllipse(8, 6, 32, 28);
        ip.setFont(QFont("Sans", 9, QFont::Bold));
        ip.drawText(QRect(0, 30, 48, 16), Qt::AlignCenter, "UTAU");
    }
    m_vbIconLabel->setPixmap(defaultIcon);
    m_vbIconLabel->setCursor(Qt::PointingHandCursor);
    m_vbIconLabel->setToolTip(T("Click to view Voicebank Profile (character.txt / readme.txt)"));
    m_vbIconLabel->installEventFilter(this);
    rootH->addWidget(m_vbIconLabel);

    auto* rowsV = new QVBoxLayout();
    rowsV->setContentsMargins(0, 0, 0, 0);
    rowsV->setSpacing(3);

    auto* row1 = new QHBoxLayout();
    buildToolBarRow1(headerWidget, row1);

    auto* row2 = new QHBoxLayout();
    buildToolBarRow2(headerWidget, row2);
    rowsV->addLayout(row1);
    rowsV->addLayout(row2);
    rootH->addLayout(rowsV, 1);

    tb->addWidget(headerWidget);

}

void MainWindow::buildToolBarRow1(QWidget* headerWidget, QHBoxLayout* row1) {
    row1->setSpacing(5);

    row1->addWidget(new QLabel(T("Tempo:"), headerWidget));
    m_bpmSpin = new QDoubleSpinBox(headerWidget);
    m_bpmSpin->setRange(30.0, 300.0);
    m_bpmSpin->setValue(120.0);
    m_bpmSpin->setDecimals(1);
    m_bpmSpin->setFocusPolicy(Qt::ClickFocus);
    connect(m_bpmSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [this](double v) {
        m_project.tempo = v;
        m_pianoRoll->setTempo(v);
        refreshCrossfades();
        setDirty(true);
    });
    connect(m_bpmSpin, &QAbstractSpinBox::editingFinished, this, [this]() {
        pushUndoSnapshot();
        m_pianoRoll->setFocus(Qt::OtherFocusReason);
    });
    row1->addWidget(m_bpmSpin);

    row1->addWidget(new QLabel(T("Quantize:"), headerWidget));
    m_snapCombo = new QComboBox(headerWidget);
    populateNoteValues(m_snapCombo, false);
    m_snapCombo->setCurrentIndex(9); // 1/16 (120)
    connect(m_snapCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        m_pianoRoll->setSnapTicks(m_snapCombo->itemData(idx).toInt());
    });
    row1->addWidget(m_snapCombo);

    row1->addWidget(new QLabel(T("Length:"), headerWidget));
    m_lengthCombo = new QComboBox(headerWidget);
    populateNoteValues(m_lengthCombo, true);
    m_lengthCombo->setCurrentIndex(3); // 1/4 (480)
    connect(m_lengthCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        m_pianoRoll->setDefaultNoteLengthTicks(m_lengthCombo->itemData(idx).toInt());
    });
    row1->addWidget(m_lengthCombo);

    m_toolCombo = new QComboBox(headerWidget);
    m_toolCombo->addItem(T("Arrow"), static_cast<int>(PianoRollWidget::EditTool::Select));
    m_toolCombo->addItem(T("Pencil (Note)"), static_cast<int>(PianoRollWidget::EditTool::DrawNote));
    m_toolCombo->addItem(T("Pencil (Pitch)"), static_cast<int>(PianoRollWidget::EditTool::DrawPitch));
    connect(m_toolCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        m_pianoRoll->setEditTool(static_cast<PianoRollWidget::EditTool>(m_toolCombo->itemData(idx).toInt()));
    });
    row1->addWidget(m_toolCombo);

    auto* zoomInBtn = new QPushButton("+", headerWidget);
    zoomInBtn->setFixedWidth(26);
    zoomInBtn->setToolTip(T("Zoom In"));
    connect(zoomInBtn, &QPushButton::clicked, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() * 1.25);
    });
    row1->addWidget(zoomInBtn);

    auto* zoomOutBtn = new QPushButton("-", headerWidget);
    zoomOutBtn->setFixedWidth(26);
    zoomOutBtn->setToolTip(T("Zoom Out"));
    connect(zoomOutBtn, &QPushButton::clicked, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() / 1.25);
    });
    row1->addWidget(zoomOutBtn);

    m_mode2Check = new QCheckBox(T("Mode2"), headerWidget);
    m_mode2Check->setChecked(true);
    connect(m_mode2Check, &QCheckBox::toggled, [this](bool checked) {
        m_project.mode2 = checked;
        m_pianoRoll->setMode2(checked);
        pushUndoSnapshot();
    });
    row1->addWidget(m_mode2Check);

    auto* addMode2Btn = new QPushButton(T("+Nodes"), headerWidget);
    connect(addMode2Btn, &QPushButton::clicked, this, &MainWindow::applyMode2PointsToSelected);
    row1->addWidget(addMode2Btn);

    auto* clearPitchBtn = new QPushButton(T("Clear"), headerWidget);
    connect(clearPitchBtn, &QPushButton::clicked, this, &MainWindow::clearPitchOnSelected);
    row1->addWidget(clearPitchBtn);

    auto* settingsBtn = new QPushButton(T("Settings..."), headerWidget);
    connect(settingsBtn, &QPushButton::clicked, this, &MainWindow::onOpenSettings);
    row1->addWidget(settingsBtn);

    auto* renderBtn = new QPushButton(T("Render"), headerWidget);
    connect(renderBtn, &QPushButton::clicked, this, &MainWindow::onExportWav);
    row1->addWidget(renderBtn);
    row1->addStretch(1);
}

void MainWindow::buildToolBarRow2(QWidget* headerWidget, QHBoxLayout* row2) {
    row2->setSpacing(5);

    row2->addWidget(new QLabel(T("Lyric:"), headerWidget));
    m_batchLyricEdit = new QLineEdit(headerWidget);
    m_batchLyricEdit->setMinimumWidth(190);
    connect(m_batchLyricEdit, &QLineEdit::returnPressed, this, &MainWindow::applyBatchLyrics);
    row2->addWidget(m_batchLyricEdit);

    auto* playBtn = new QPushButton("▶", headerWidget);
    playBtn->setFixedWidth(30);
    connect(playBtn, &QPushButton::clicked, this, &MainWindow::onPlayToggle);
    row2->addWidget(playBtn);

    auto* stopBtn = new QPushButton("■", headerWidget);
    stopBtn->setFixedWidth(30);
    connect(stopBtn, &QPushButton::clicked, this, &MainWindow::onStop);
    row2->addWidget(stopBtn);


    row2->addWidget(new QLabel(T("Flags:"), headerWidget));
    m_globalFlagsEdit = new QLineEdit(headerWidget);
    m_globalFlagsEdit->setMaximumWidth(90);
    connect(m_globalFlagsEdit, &QLineEdit::textChanged, [this](const QString& text) {
        m_project.globalFlags = text.toStdString();
        setDirty(true);
    });
    connect(m_globalFlagsEdit, &QLineEdit::editingFinished, this, [this]() {
        pushUndoSnapshot();
    });
    row2->addWidget(m_globalFlagsEdit);

    auto* acptBtn = new QPushButton(T("ACPT"), headerWidget);
    connect(acptBtn, &QPushButton::clicked, this, &MainWindow::applyAutoCrossfade);
    row2->addWidget(acptBtn);

    auto* linkBtn = new QPushButton(T("Link"), headerWidget);
    linkBtn->setCheckable(true);
    linkBtn->setChecked(m_settings.envelopeLink);
    linkBtn->setToolTip(T("Link envelopes: the end of a note and the start of the next move together,\n"
                        "forming one continuous crossfade (also applied when dragging a crossfade)"));
    connect(linkBtn, &QPushButton::toggled, this, [this](bool on) {
        m_settings.envelopeLink = on;
        m_settings.save();
        m_pianoRoll->setEnvelopeLink(on);
        statusBar()->showMessage(on ? T("Envelope link: on") : T("Envelope link: off"));
    });
    row2->addWidget(linkBtn);

    auto* resetEnvBtn = new QPushButton(T("RESET"), headerWidget);
    connect(resetEnvBtn, &QPushButton::clicked, this, &MainWindow::resetAllEnvelopes);
    row2->addWidget(resetEnvBtn);
    row2->addStretch(1);
}

QWidget* MainWindow::buildSidePanel() {
    auto* sidePanel = new QWidget(this);
    sidePanel->setMinimumWidth(300);
    sidePanel->setMaximumWidth(380);
    auto* sideLayout = new QVBoxLayout(sidePanel);
    sideLayout->setContentsMargins(4, 4, 4, 4);
    sideLayout->setSpacing(4);

    // Tabs instead of stacked group boxes: the inspector, vibrato, layers and voicebank list did
    // not fit one column and every section ended up squeezed.
    auto* tabs = new QTabWidget(sidePanel);
    tabs->setDocumentMode(true);
    tabs->setUsesScrollButtons(false); // all four titles stay visible, also in wider styles (Breeze)
    auto makePage = [&](const char* title) {
        auto* page = new QWidget(tabs);
        auto* f = new QFormLayout(page);
        f->setContentsMargins(8, 8, 8, 8);
        f->setVerticalSpacing(4);
        f->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
        tabs->addTab(page, T(title));
        return std::make_pair(page, f);
    };
    auto [notePage, form] = makePage("Note");
    auto [vibPage, vibForm] = makePage("Vibrato");
    const std::function<void()> commit = [this]() { onInspectorEdited(); };

    m_lyricEdit = new QLineEdit(notePage);
    m_noteNumSpin = new QSpinBox(notePage);
    m_noteNumSpin->setRange(24, 96);
    m_lengthSpin = new QSpinBox(notePage);
    m_lengthSpin->setRange(15, 3840);
    m_lengthSpin->setSingleStep(60);
    m_intensitySpin = new QSpinBox(notePage);
    m_intensitySpin->setRange(0, 200);
    m_velocitySpin = new QSpinBox(notePage);
    m_velocitySpin->setRange(0, 200);
    m_modulationSpin = new QSpinBox(notePage);
    m_modulationSpin->setRange(0, 200);
    m_portamentoSpin = new QDoubleSpinBox(notePage);
    m_portamentoSpin->setRange(0.0, 500.0);
    m_portamentoSpin->setDecimals(0);
    m_portamentoSpin->setSuffix("ms");
    m_vibratoSpin = new QDoubleSpinBox(vibPage);
    m_vibratoSpin->setRange(0.0, 100.0);
    m_vibratoSpin->setDecimals(0);
    m_vibratoSpin->setSuffix("%");
    auto makeVib = [&](double lo, double hi, int decimals, const char* suffix) {
        auto* box = new QDoubleSpinBox(vibPage);
        box->setRange(lo, hi);
        box->setDecimals(decimals);
        box->setSuffix(suffix);
        return box;
    };
    m_vibDepthSpin = makeVib(0.0, 300.0, 0, " ct");
    m_vibPeriodSpin = makeVib(50.0, 1000.0, 0, " ms");
    m_vibFadeInSpin = makeVib(0.0, 100.0, 0, "%");
    m_vibFadeOutSpin = makeVib(0.0, 100.0, 0, "%");
    m_vibPhaseSpin = makeVib(0.0, 100.0, 0, "%");
    m_vibOffsetSpin = makeVib(-100.0, 100.0, 0, "%");
    m_vibVolLinkSpin = makeVib(-100.0, 100.0, 0, "%");
    for (QWidget* page : {notePage, vibPage}) {
        for (QAbstractSpinBox* box : page->findChildren<QAbstractSpinBox*>()) box->setMinimumWidth(110);
    }
    m_noteFlagsEdit = new QLineEdit(notePage);

    form->addRow(T("Lyric:"), m_lyricEdit);
    form->addRow(T("Note:"), m_noteNumSpin);
    form->addRow(T("Len:"), m_lengthSpin);
    form->addRow(T("Int:"), makeSliderRow(m_intensitySpin, notePage, commit));
    form->addRow(T("Vel:"), makeSliderRow(m_velocitySpin, notePage, commit));
    form->addRow(T("Mod:"), makeSliderRow(m_modulationSpin, notePage, commit));
    form->addRow(T("Port:"), makeSliderRow(m_portamentoSpin, notePage, commit));
    form->addRow(T("Flags:"), m_noteFlagsEdit);
    vibForm->addRow(T("Vib:"), makeSliderRow(m_vibratoSpin, vibPage, commit));
    vibForm->addRow(T("Depth:"), makeSliderRow(m_vibDepthSpin, vibPage, commit));
    vibForm->addRow(T("Period:"), makeSliderRow(m_vibPeriodSpin, vibPage, commit));
    vibForm->addRow(T("Fade in:"), makeSliderRow(m_vibFadeInSpin, vibPage, commit));
    vibForm->addRow(T("Fade out:"), makeSliderRow(m_vibFadeOutSpin, vibPage, commit));
    vibForm->addRow(T("Phase:"), makeSliderRow(m_vibPhaseSpin, vibPage, commit));
    vibForm->addRow(T("Offset:"), makeSliderRow(m_vibOffsetSpin, vibPage, commit));
    vibForm->addRow(T("Vol link:"), makeSliderRow(m_vibVolLinkSpin, vibPage, commit));

    connect(m_lyricEdit, &QLineEdit::editingFinished, this, &MainWindow::onInspectorEdited);
    connect(m_noteNumSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_lengthSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_intensitySpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_velocitySpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_modulationSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_portamentoSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    for (QDoubleSpinBox* box : {m_vibratoSpin, m_vibDepthSpin, m_vibPeriodSpin, m_vibFadeInSpin,
                                m_vibFadeOutSpin, m_vibPhaseSpin, m_vibOffsetSpin, m_vibVolLinkSpin}) {
        connect(box, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    }
    connect(m_noteFlagsEdit, &QLineEdit::editingFinished, this, &MainWindow::onInspectorEdited);

    QGroupBox* layersGroup = createLayersPanel(tabs);
    layersGroup->setTitle(QString());
    layersGroup->setFlat(true);
    tabs->addTab(layersGroup, T("Layers"));

    auto* otoGroup = new QGroupBox(tabs);
    otoGroup->setFlat(true);
    auto* otoLayout = new QVBoxLayout(otoGroup);
    otoLayout->setContentsMargins(4, 4, 4, 4);

    auto* singerRow = new QHBoxLayout();
    singerRow->setSpacing(4);
    m_singerCombo = new QComboBox(otoGroup);
    connect(m_singerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx < 0) return;
        const QString dir = m_singerCombo->itemData(idx).toString();
        if (!dir.isEmpty()) {
            loadVoicebankDirectory(dir);
        }
    });
    auto* refreshSingersBtn = new QPushButton("↻", otoGroup);
    refreshSingersBtn->setFixedWidth(26);
    refreshSingersBtn->setToolTip(T("Rescan singers folder"));
    connect(refreshSingersBtn, &QPushButton::clicked, this, &MainWindow::scanSingersFolder);
    singerRow->addWidget(m_singerCombo, 1);
    singerRow->addWidget(refreshSingersBtn);
    otoLayout->addLayout(singerRow);

    m_otoList = new QListWidget(otoGroup);
    connect(m_otoList, &QListWidget::itemClicked, this, &MainWindow::onOtoItemClicked);
    connect(m_otoList, &QListWidget::itemDoubleClicked, this, &MainWindow::onOtoItemActivated);
    otoLayout->addWidget(m_otoList);
    tabs->addTab(otoGroup, T("Voicebank"));
    sideLayout->addWidget(tabs, 1);
    return sidePanel;
}

namespace {

struct FlagLane { const char* title; char key; const char* shortLabel; int minV; int maxV; };

constexpr int kLaneLabelRole = Qt::UserRole + 1;
constexpr int kLaneMinRole = Qt::UserRole + 2;
constexpr int kLaneMaxRole = Qt::UserRole + 3;

// Also listed for TD-PSOLA and external resamplers, as they always were.
constexpr FlagLane kTainahLanes[] = {
    {"Gender (g: -100..100)",         'g', "Gen (g)",  -100, 100},
    {"Breathiness (B: 0..100)",       'B', "Bre (B)",     0, 100},
    {"Tension (T: -100..100)",        'T', "Tns (T)",  -100, 100},
    {"Airiness (A: 0..100)",          'A', "Air (A)",     0, 100},
    {"Warmth (W: -100..100)",         'W', "Wrm (W)",  -100, 100},
    {"Formant Shift (F: -100..100)",  'F', "Frm (F)",  -100, 100},
    {"Consonant Adj (C: -100..100)",  'C', "Con (C)",  -100, 100},
    {"Attack Edge (E: -100..100)",    'E', "Edg (E)",  -100, 100},
    {"Nasality (N: 0..100)",          'N', "Nas (N)",     0, 100},
    {"Singers Formant (S: -100..100)",'S', "Sig (S)",  -100, 100},
    {"Rhotic / R (R: 0..100)",        'R', "Rho (R)",     0, 100},
    {"Vowel Open F1 (V: -100..100)",  'V', "Vop (V)",  -100, 100},
    {"Vowel Front F2 (D: -100..100)", 'D', "Vfr (D)",  -100, 100},
    {"De-Esser (s: 0..100)",          's', "Ses (s)",     0, 100},
    {"Growl (G: 0..100)",             'G', "Gwl (G)",     0, 100},
    {"Saturation (U: -100..100)",     'U', "Sat (U)",  -100, 100},
    {"Humanize (J: 0..100)",          'J', "Jit (J)",     0, 100},
    {"Adaptive Larynx (K: -100..100)",'K', "Kee (K)",  -100, 100},
    {"Pitch Offset (t: -100..100)",   't', "Pit (t)",  -100, 100},
    {"High Cut (Q: 0..99)",           'Q', "Hfc (Q)",     0,  99},
    {"Vib Mod Blend (M: 0..100)",     'M', "Mod (M)",     0, 100},
};

constexpr FlagLane kW4uLanes[] = {
    {"Gender (g: -100..100)",         'g', "Gen (g)",  -100, 100},
    {"Pitch Offset (t: -100..100)",   't', "Pit (t)",  -100, 100},
    {"Peak Compressor (P: 0..100)",   'P', "Pek (P)",     0, 100},
};

constexpr FlagLane kMacresLanes[] = {
    {"Gender (g: -100..100)",         'g', "Gen (g)",  -100, 100},
    {"Breathiness (B: 0..100)",       'B', "Bre (B)",     0, 100},
    {"Voice Strength (O: -100..100)", 'O', "Str (O)",  -100, 100},
    {"Consonant Boost (b: 0..100)",   'b', "Cns (b)",     0, 100},
    {"Pitch Volume (A: 0..100)",      'A', "Vol (A)",     0, 100},
    {"Pitch Offset (t: -100..100)",   't', "Pit (t)",  -100, 100},
};

} // namespace

void MainWindow::rebuildFlagLanes() {
    if (!m_paramCombo) return;
    const std::span<const FlagLane> lanes = m_settings.resamplerMode == 3 ? std::span<const FlagLane>(kW4uLanes)
        : m_settings.resamplerMode == 4                                   ? std::span<const FlagLane>(kMacresLanes)
                                                                          : std::span<const FlagLane>(kTainahLanes);
    const QVariant previous = m_paramCombo->currentData();
    int index = 0;
    {
        const QSignalBlocker blocker(m_paramCombo);
        for (int i = m_paramCombo->count() - 1; i >= 0; --i) {
            if (m_paramCombo->itemData(i).toString().startsWith("FLAG:")) m_paramCombo->removeItem(i);
        }
        for (const FlagLane& lane : lanes) {
            m_paramCombo->addItem(T(lane.title), QString("FLAG:%1").arg(QLatin1Char(lane.key)));
            const int i = m_paramCombo->count() - 1;
            m_paramCombo->setItemData(i, QString::fromLatin1(lane.shortLabel), kLaneLabelRole);
            m_paramCombo->setItemData(i, lane.minV, kLaneMinRole);
            m_paramCombo->setItemData(i, lane.maxV, kLaneMaxRole);
        }
        // findData() ignores case by default, and B and b are different flags.
        index = m_paramCombo->findData(previous, Qt::UserRole, Qt::MatchExactly | Qt::MatchCaseSensitive);
        m_paramCombo->setCurrentIndex(-1);
    }
    m_paramCombo->setCurrentIndex(std::max(0, index));
}

QWidget* MainWindow::buildLaneBar(QWidget* parent) {
    auto* bar = new QWidget(parent);
    auto* barH = new QHBoxLayout(bar);
    barH->setContentsMargins(6, 2, 6, 2);
    barH->addWidget(new QLabel(T("Lane:"), bar));
    m_paramCombo = new QComboBox(bar);
    m_paramCombo->addItem(T("Intensity"), "BUILTIN:0");
    m_paramCombo->addItem(T("Velocity"), "BUILTIN:1");
    m_paramCombo->addItem(T("Modulation"), "BUILTIN:2");
    m_paramCombo->addItem(T("Envelope"), "BUILTIN:3");
    m_paramCombo->addItem(T("PitchBend"), "BUILTIN:4");
    m_paramCombo->addItem(T("Crossfade"), "BUILTIN:6");

    rebuildFlagLanes();

    connect(m_paramCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        const QString tag = m_paramCombo->itemData(idx).toString();
        if (tag.startsWith("BUILTIN:")) {
            const int mode = tag.mid(8).toInt();
            m_pianoRoll->setParamMode(static_cast<PianoRollWidget::ParamMode>(mode));
        } else if (tag.startsWith("FLAG:")) {
            m_pianoRoll->setFlagLane(tag.at(5).toLatin1(),
                                     m_paramCombo->itemData(idx, kLaneLabelRole).toString(),
                                     m_paramCombo->itemData(idx, kLaneMinRole).toInt(),
                                     m_paramCombo->itemData(idx, kLaneMaxRole).toInt());
        }
    });
    barH->addWidget(m_paramCombo, 1);
    return bar;
}

void MainWindow::setupCentralUi() {
    auto* splitter = new QSplitter(Qt::Horizontal, this);

    m_tabs = new QTabWidget(this);
    m_pianoRoll = new PianoRollWidget(this);
    connect(m_pianoRoll, &PianoRollWidget::noteSelected, this, &MainWindow::onNoteSelected);
    connect(m_pianoRoll, &PianoRollWidget::notesChanged, this, &MainWindow::onNotesChanged);
    connect(m_pianoRoll, &PianoRollWidget::noteAuditionRequested, this, &MainWindow::onNoteAuditionRequested);
    connect(m_pianoRoll, &PianoRollWidget::keyAuditionRequested, this, &MainWindow::onKeyAuditionRequested);
    connect(m_pianoRoll, &PianoRollWidget::playheadMoved, this, [this](int tick) {
        m_playStartTick = tick;
    });

    m_otoEditor = new OtoEditorWidget(this);
    connect(m_otoEditor, &OtoEditorWidget::entryChanged, this, &MainWindow::onOtoEntryEdited);
    connect(m_otoEditor, &OtoEditorWidget::auditionRequested, this, &MainWindow::onOtoAuditionRequested);
    connect(m_otoEditor, &OtoEditorWidget::saveRequested, this, &MainWindow::onOtoSaveRequested);

    m_tabs->addTab(m_pianoRoll, T("Piano Roll"));
    m_tabs->addTab(m_otoEditor, T("Oto Editor"));
    // The lane selector sits under the piano roll, next to the lane it controls. It is hidden on the
    // Oto Editor tab, where no parameter lane exists.
    auto* leftColumn = new QWidget(this);
    auto* leftLayout = new QVBoxLayout(leftColumn);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);
    leftLayout->addWidget(m_tabs, 1);
    QWidget* laneBar = buildLaneBar(leftColumn);
    leftLayout->addWidget(laneBar);
    connect(m_tabs, &QTabWidget::currentChanged, this, [laneBar](int idx) { laneBar->setVisible(idx == 0); });
    splitter->addWidget(leftColumn);

    splitter->addWidget(buildSidePanel());
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setSizes({1010, 210});
    setCentralWidget(splitter);

}

void MainWindow::setupShortcuts() {
    auto bindPr = [this](const QKeySequence& seq, auto fn) {
        auto* sc = new QShortcut(seq, m_pianoRoll, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, fn);
    };
    auto* spaceSc = new QShortcut(QKeySequence(Qt::Key_Space), this, nullptr, nullptr, Qt::WindowShortcut);
    connect(spaceSc, &QShortcut::activated, this, [this]() {
        if (auto* fw = QApplication::focusWidget()) {
            if (qobject_cast<QLineEdit*>(fw) || fw->inherits("QTextEdit") || fw->inherits("QPlainTextEdit")) {
                return;
            }
        }
        onPlayToggle();
    });
    bindPr(QKeySequence(Qt::Key_1), [this]() { m_toolCombo->setCurrentIndex(0); });
    bindPr(QKeySequence(Qt::Key_V), [this]() { m_toolCombo->setCurrentIndex(0); });
    bindPr(QKeySequence(Qt::Key_2), [this]() { m_toolCombo->setCurrentIndex(1); });
    bindPr(QKeySequence(Qt::Key_B), [this]() { m_toolCombo->setCurrentIndex(1); });
    bindPr(QKeySequence(Qt::Key_3), [this]() { m_toolCombo->setCurrentIndex(2); });
    bindPr(QKeySequence(Qt::Key_P), [this]() { m_toolCombo->setCurrentIndex(2); });
    bindPr(QKeySequence(Qt::Key_M), [this]() { m_mode2Check->toggle(); });
    bindPr(QKeySequence(Qt::Key_G), [this]() { applyMode2PointsToSelected(); });
    bindPr(QKeySequence(Qt::SHIFT | Qt::Key_G), [this]() { clearPitchOnSelected(); });
    bindPr(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), [this]() { onRedo(); });
}

} // namespace utau::ui
