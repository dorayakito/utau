#include "ui/MainWindow.hpp"
#include "ui/OtoEditorWidget.hpp"
#include "ui/PianoRollWidget.hpp"
#include "ui/VoicebankDialogs.hpp"
#include "core/OtoParser.hpp"
#include "core/PitchCurve.hpp"
#include "core/UstParser.hpp"
#include "core/UstWriter.hpp"
#include "core/WavFile.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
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
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>

namespace utau::ui {

namespace {

class LayerListWidget final : public QListWidget {
public:
    using QListWidget::QListWidget;
    std::function<void()> onOrderChanged;

protected:
    void dropEvent(QDropEvent* event) override {
        const QSignalBlocker blocker(this);
        QListWidget::dropEvent(event);
        if (onOrderChanged) {
            onOrderChanged();
        }
    }
};

QIcon makeLayerSwatchIcon(const std::string& hexColor, double opacity) {
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    QColor col(QString::fromStdString(hexColor));
    if (!col.isValid()) col = QColor(0, 165, 225);
    col.setAlphaF(static_cast<float>(std::clamp(opacity, 0.1, 1.0)));
    p.setBrush(col);
    p.setPen(QPen(QColor(80, 90, 105), 1.0));
    p.drawRect(0, 0, 11, 11);
    return QIcon(pm);
}

QString formatPanLabel(int panPct) {
    if (panPct == 0) return "Pan: Center";
    if (panPct < 0) return QString("Pan: L%1").arg(-panPct);
    return QString("Pan: R%1").arg(panPct);
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    resize(1220, 740);

    m_settings = AppSettings::load();

    m_playTimer = new QTimer(this);
    m_playTimer->setTimerType(Qt::PreciseTimer);
    m_playTimer->setInterval(16);
    connect(m_playTimer, &QTimer::timeout, this, &MainWindow::onPlaybackTick);

    setupMenuBar();
    setupToolBar();
    setupCentralUi();
    setupShortcuts();
    applySettings();
    scanSingersFolder();
    loadDemoProject();

    if (!m_settings.lastVoicebankDir.isEmpty() && QFileInfo::exists(m_settings.lastVoicebankDir)) {
        loadVoicebankDirectory(m_settings.lastVoicebankDir);
        const int idx = m_singerCombo->findData(m_settings.lastVoicebankDir);
        if (idx >= 0) {
            m_singerCombo->blockSignals(true);
            m_singerCombo->setCurrentIndex(idx);
            m_singerCombo->blockSignals(false);
        }
    }

    statusBar()->showMessage(QString("Ready. Engine: %1 | Press F1 for shortcuts.")
                                 .arg(QString::fromStdString(m_synth.resamplerName())));
    QTimer::singleShot(0, m_pianoRoll, [this]() {
        m_pianoRoll->setFocus(Qt::OtherFocusReason);
    });
}

MainWindow::~MainWindow() {
    stopRenderThread();
    m_player.stop();
}

void MainWindow::stopRenderThread() {
    m_renderCancel.store(true, std::memory_order_release);
    if (m_renderThread.joinable()) {
        m_renderThread.join();
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (maybeSaveChanges()) {
        m_settings.save();
        event->accept();
    } else {
        event->ignore();
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_vbIconLabel && event->type() == QEvent::MouseButtonPress) {
        showVoicebankProfile();
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::showVoicebankProfile() {
    showVoicebankProfileDialog(this, m_voicebank, m_vbIconLabel ? m_vbIconLabel->pixmap() : QPixmap());
}

void MainWindow::setupMenuBar() {
    auto* fileMenu = menuBar()->addMenu("&File");
    fileMenu->addAction("&New Project", QKeySequence::New, this, &MainWindow::onNewProject);
    fileMenu->addAction("&Open .ust...", QKeySequence::Open, this, &MainWindow::onOpenUst);
    m_recentMenu = fileMenu->addMenu("&Recent Projects");
    refreshRecentMenu();
    fileMenu->addAction("&Save .ust", QKeySequence::Save, this, &MainWindow::onSaveUst);
    fileMenu->addAction("Save .ust &As...", QKeySequence::SaveAs, this, &MainWindow::onSaveUstAs);
    fileMenu->addAction("&Export WAV...", QKeySequence(Qt::CTRL | Qt::Key_E), this, &MainWindow::onExportWav);
    fileMenu->addSeparator();
    fileMenu->addAction("Load &oto.ini...", this, &MainWindow::onLoadOtoIni);
    fileMenu->addAction("Load &Voicebank Folder...", this, &MainWindow::onLoadVoicebankDir);
    fileMenu->addSeparator();
    fileMenu->addAction("E&xit", QKeySequence::Quit, this, &QWidget::close);

    auto* editMenu = menuBar()->addMenu("&Edit");
    editMenu->addAction("&Undo", QKeySequence::Undo, this, &MainWindow::onUndo);
    editMenu->addAction("&Redo", QKeySequence::Redo, this, &MainWindow::onRedo);
    editMenu->addSeparator();
    editMenu->addAction("Select &All", QKeySequence::SelectAll, this, [this]() { m_pianoRoll->selectAll(); });
    editMenu->addAction("&Copy", QKeySequence::Copy, this, [this]() { m_pianoRoll->copySelected(); });
    editMenu->addAction("Cu&t", QKeySequence::Cut, this, [this]() { m_pianoRoll->cutSelected(); });
    editMenu->addAction("&Paste", QKeySequence::Paste, this, [this]() { m_pianoRoll->pasteClipboard(); });
    editMenu->addAction("&Duplicate", QKeySequence(Qt::CTRL | Qt::Key_D), this, [this]() { m_pianoRoll->duplicateSelected(); });
    editMenu->addSeparator();
    editMenu->addAction("&Delete Selected", QKeySequence::Delete, this, [this]() { m_pianoRoll->deleteSelectedNote(); });

    auto* viewMenu = menuBar()->addMenu("&View");
    viewMenu->addAction("Zoom In", QKeySequence::ZoomIn, this, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() * 1.25);
    });
    viewMenu->addAction("Zoom Out", QKeySequence::ZoomOut, this, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() / 1.25);
    });

    auto* toolsMenu = menuBar()->addMenu("&Tools");
    toolsMenu->addAction("&Settings...", QKeySequence(Qt::CTRL | Qt::Key_Comma), this, &MainWindow::onOpenSettings);
    toolsMenu->addSeparator();
    toolsMenu->addAction("Auto Crossfade (&ACPT)", this, &MainWindow::applyAutoCrossfade);
    toolsMenu->addAction("Reset Envelopes", this, &MainWindow::resetAllEnvelopes);
    toolsMenu->addAction("Auto &Vibrato (Selected)", [this]() {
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
        statusBar()->showMessage("Auto vibrato applied to selected notes.");
    });
    toolsMenu->addSeparator();
    auto* autoVcvAct = toolsMenu->addAction("Auto &VCV (Romaji / Hiragana)");
    autoVcvAct->setCheckable(true);
    autoVcvAct->setChecked(m_vbCache.autoVcv());
    connect(autoVcvAct, &QAction::toggled, this, [this](bool checked) {
        if (m_playing) onStop(); else stopRenderThread();
        m_vbCache.setAutoVcv(checked);
        m_synth.clearCache();
        statusBar()->showMessage(checked ? "Auto VCV enabled." : "Auto VCV disabled (exact alias mode).");
    });
    toolsMenu->addAction("&Prefix Map...", this, &MainWindow::openPrefixMapDialog);
    m_pluginsMenu = toolsMenu->addMenu("&Plugins");
    refreshPluginsMenu();

    auto* helpMenu = menuBar()->addMenu("&Help");
    helpMenu->addAction("Keyboard &Shortcuts", QKeySequence::HelpContents, this, [this]() {
        QMessageBox::information(this, "Keyboard Shortcuts - UTAU-RT",
            "<b>Transport & Navigation</b><br>"
            "• <b>Space</b>: Play / Stop<br>"
            "• <b>Home</b>: Move playhead to start<br>"
            "• <b>Ctrl + Scroll</b>: Horizontal zoom<br>"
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
            "• <b>Ctrl+,</b>: Settings | <b>Delete</b>: Delete selected");
    });
    helpMenu->addAction("About UTAU-RT", [this]() {
        QMessageBox::about(
            this, "About UTAU-RT",
            "<p><b>UTAU-RT 0.1.0</b></p>"
            "<p>A Free and Open Source (FOSS) version of UTAU built natively for Linux, "
            "faithful to the classic legacy UTAU workflow and interface.</p>"
            "<p><b>Credits &amp; Third-Party Libraries:</b><br>"
            "• <b>Tainah-rt</b> by Studio Pomar (WORLD / AudioModelSynthesis, LGPL-3.0): "
            "<a href=\"https://github.com/studiopomar/Tainah-rt\">github.com/studiopomar/Tainah-rt</a><br>"
            "• <b>wavtool-yawu</b> by StarBrilliant (m13253, LGPL-3.0): "
            "<a href=\"https://github.com/m13253/wavtool-yawu\">github.com/m13253/wavtool-yawu</a><br>"
            "• <b>miniaudio</b> by David Reid (mackron, MIT-0 / Unlicense): "
            "<a href=\"https://github.com/mackron/miniaudio\">github.com/mackron/miniaudio</a><br>"
            "• <b>Qt 6</b> by The Qt Company (LGPL-3.0 / GPL-3.0): "
            "<a href=\"https://www.qt.io/\">qt.io</a><br>"
            "• <b>OpenUTAU</b> by stakira (MIT, phonemizer &amp; crossfade reference): "
            "<a href=\"https://github.com/stakira/OpenUtau\">github.com/stakira/OpenUtau</a><br>"
            "• <b>UTAU</b> by Ameya/Ayame (classic .ust / oto.ini format inspiration): "
            "<a href=\"https://utau2008.xrea.jp/\">utau2008.xrea.jp</a></p>");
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
    m_vbIconLabel->setToolTip("Click to view Voicebank Profile (character.txt / readme.txt)");
    m_vbIconLabel->installEventFilter(this);
    rootH->addWidget(m_vbIconLabel);

    auto* rowsV = new QVBoxLayout();
    rowsV->setContentsMargins(0, 0, 0, 0);
    rowsV->setSpacing(3);

    auto* row1 = new QHBoxLayout();
    row1->setSpacing(5);

    row1->addWidget(new QLabel("Tempo:", headerWidget));
    m_bpmSpin = new QDoubleSpinBox(headerWidget);
    m_bpmSpin->setRange(30.0, 300.0);
    m_bpmSpin->setValue(120.0);
    m_bpmSpin->setDecimals(1);
    m_bpmSpin->setFocusPolicy(Qt::ClickFocus);
    m_bpmSpin->setStyleSheet("background-color: #FFFBE0; color: #111111;");
    connect(m_bpmSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [this](double v) {
        m_project.tempo = v;
        m_pianoRoll->setTempo(v);
        setDirty(true);
    });
    connect(m_bpmSpin, &QAbstractSpinBox::editingFinished, this, [this]() {
        pushUndoSnapshot();
        m_pianoRoll->setFocus(Qt::OtherFocusReason);
    });
    row1->addWidget(m_bpmSpin);

    row1->addWidget(new QLabel("Quantize:", headerWidget));
    m_snapCombo = new QComboBox(headerWidget);
    m_snapCombo->addItem("1/1 Whole (1920)", 1920);
    m_snapCombo->addItem("1/2 Half (960)", 960);
    m_snapCombo->addItem("1/4. Dotted (720)", 720);
    m_snapCombo->addItem("1/4 Quarter (480)", 480);
    m_snapCombo->addItem("1/4T Triplet (320)", 320);
    m_snapCombo->addItem("1/8. Dotted (360)", 360);
    m_snapCombo->addItem("1/8 Eighth (240)", 240);
    m_snapCombo->addItem("1/8T Triplet (160)", 160);
    m_snapCombo->addItem("1/16. Dotted (180)", 180);
    m_snapCombo->addItem("1/16 16th (120)", 120);
    m_snapCombo->addItem("1/16T Triplet (80)", 80);
    m_snapCombo->addItem("1/32 32nd (60)", 60);
    m_snapCombo->addItem("1/32T Triplet (40)", 40);
    m_snapCombo->addItem("1/64 64th (30)", 30);
    m_snapCombo->addItem("Free / Off", 1);
    m_snapCombo->setCurrentIndex(9); // 1/16 (120)
    connect(m_snapCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        m_pianoRoll->setSnapTicks(m_snapCombo->itemData(idx).toInt());
    });
    row1->addWidget(m_snapCombo);

    row1->addWidget(new QLabel("Length:", headerWidget));
    m_lengthCombo = new QComboBox(headerWidget);
    m_lengthCombo->addItem("1/1 Whole (1920)", 1920);
    m_lengthCombo->addItem("1/2 Half (960)", 960);
    m_lengthCombo->addItem("1/4. Dotted (720)", 720);
    m_lengthCombo->addItem("1/4 Quarter (480)", 480);
    m_lengthCombo->addItem("1/4T Triplet (320)", 320);
    m_lengthCombo->addItem("1/8. Dotted (360)", 360);
    m_lengthCombo->addItem("1/8 Eighth (240)", 240);
    m_lengthCombo->addItem("1/8T Triplet (160)", 160);
    m_lengthCombo->addItem("1/16. Dotted (180)", 180);
    m_lengthCombo->addItem("1/16 16th (120)", 120);
    m_lengthCombo->addItem("1/16T Triplet (80)", 80);
    m_lengthCombo->addItem("1/32 32nd (60)", 60);
    m_lengthCombo->addItem("1/64 64th (30)", 30);
    m_lengthCombo->setCurrentIndex(3); // 1/4 (480)
    connect(m_lengthCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        m_pianoRoll->setDefaultNoteLengthTicks(m_lengthCombo->itemData(idx).toInt());
    });
    row1->addWidget(m_lengthCombo);

    m_toolCombo = new QComboBox(headerWidget);
    m_toolCombo->addItem("Arrow", static_cast<int>(PianoRollWidget::EditTool::Select));
    m_toolCombo->addItem("Pencil (Note)", static_cast<int>(PianoRollWidget::EditTool::DrawNote));
    m_toolCombo->addItem("Pencil (Pitch)", static_cast<int>(PianoRollWidget::EditTool::DrawPitch));
    connect(m_toolCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        m_pianoRoll->setEditTool(static_cast<PianoRollWidget::EditTool>(m_toolCombo->itemData(idx).toInt()));
    });
    row1->addWidget(m_toolCombo);

    auto* zoomInBtn = new QPushButton("+", headerWidget);
    zoomInBtn->setFixedWidth(26);
    zoomInBtn->setToolTip("Zoom In");
    connect(zoomInBtn, &QPushButton::clicked, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() * 1.25);
    });
    row1->addWidget(zoomInBtn);

    auto* zoomOutBtn = new QPushButton("-", headerWidget);
    zoomOutBtn->setFixedWidth(26);
    zoomOutBtn->setToolTip("Zoom Out");
    connect(zoomOutBtn, &QPushButton::clicked, [this]() {
        m_pianoRoll->setHorizontalZoom(m_pianoRoll->horizontalZoom() / 1.25);
    });
    row1->addWidget(zoomOutBtn);

    m_mode2Check = new QCheckBox("Mode2", headerWidget);
    m_mode2Check->setChecked(true);
    connect(m_mode2Check, &QCheckBox::toggled, [this](bool checked) {
        m_project.mode2 = checked;
        m_pianoRoll->setMode2(checked);
        pushUndoSnapshot();
    });
    row1->addWidget(m_mode2Check);

    auto* addMode2Btn = new QPushButton("+Nodes", headerWidget);
    connect(addMode2Btn, &QPushButton::clicked, this, &MainWindow::applyMode2PointsToSelected);
    row1->addWidget(addMode2Btn);

    auto* clearPitchBtn = new QPushButton("Clear", headerWidget);
    connect(clearPitchBtn, &QPushButton::clicked, this, &MainWindow::clearPitchOnSelected);
    row1->addWidget(clearPitchBtn);

    auto* settingsBtn = new QPushButton("Settings...", headerWidget);
    connect(settingsBtn, &QPushButton::clicked, this, &MainWindow::onOpenSettings);
    row1->addWidget(settingsBtn);

    auto* renderBtn = new QPushButton("Render", headerWidget);
    connect(renderBtn, &QPushButton::clicked, this, &MainWindow::onExportWav);
    row1->addWidget(renderBtn);
    row1->addStretch(1);

    auto* row2 = new QHBoxLayout();
    row2->setSpacing(5);

    row2->addWidget(new QLabel("Lyric:", headerWidget));
    m_batchLyricEdit = new QLineEdit(headerWidget);
    m_batchLyricEdit->setPlaceholderText("e.g. do re mi fa sol (Enter)");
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

    row2->addWidget(new QLabel("Lane:", headerWidget));
    m_paramCombo = new QComboBox(headerWidget);
    m_paramCombo->addItem("Intensity", "BUILTIN:0");
    m_paramCombo->addItem("Velocity", "BUILTIN:1");
    m_paramCombo->addItem("Modulation", "BUILTIN:2");
    m_paramCombo->addItem("Envelope", "BUILTIN:3");
    m_paramCombo->addItem("PitchBend", "BUILTIN:4");

    struct FlagLaneEntry { const char* title; char key; const char* shortLabel; int minV; int maxV; };
    static constexpr FlagLaneEntry kTainahLanes[] = {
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
    for (size_t i = 0; i < std::size(kTainahLanes); ++i) {
        m_paramCombo->addItem(kTainahLanes[i].title, QString("FLAG:%1").arg(static_cast<int>(i)));
    }

    connect(m_paramCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
        const QString tag = m_paramCombo->itemData(idx).toString();
        if (tag.startsWith("BUILTIN:")) {
            const int mode = tag.mid(8).toInt();
            m_pianoRoll->setParamMode(static_cast<PianoRollWidget::ParamMode>(mode));
        } else if (tag.startsWith("FLAG:")) {
            const int fi = tag.mid(5).toInt();
            if (fi >= 0 && fi < static_cast<int>(std::size(kTainahLanes))) {
                const auto& fl = kTainahLanes[fi];
                m_pianoRoll->setFlagLane(fl.key, fl.shortLabel, fl.minV, fl.maxV);
            }
        }
    });
    row2->addWidget(m_paramCombo);

    row2->addWidget(new QLabel("Flags:", headerWidget));
    m_globalFlagsEdit = new QLineEdit(headerWidget);
    m_globalFlagsEdit->setPlaceholderText("g0B0");
    m_globalFlagsEdit->setMaximumWidth(90);
    connect(m_globalFlagsEdit, &QLineEdit::textChanged, [this](const QString& text) {
        m_project.globalFlags = text.toStdString();
        setDirty(true);
    });
    connect(m_globalFlagsEdit, &QLineEdit::editingFinished, this, [this]() {
        pushUndoSnapshot();
    });
    row2->addWidget(m_globalFlagsEdit);

    auto* acptBtn = new QPushButton("ACPT", headerWidget);
    connect(acptBtn, &QPushButton::clicked, this, &MainWindow::applyAutoCrossfade);
    row2->addWidget(acptBtn);

    auto* resetEnvBtn = new QPushButton("RESET", headerWidget);
    connect(resetEnvBtn, &QPushButton::clicked, this, &MainWindow::resetAllEnvelopes);
    row2->addWidget(resetEnvBtn);
    row2->addStretch(1);

    rowsV->addLayout(row1);
    rowsV->addLayout(row2);
    rootH->addLayout(rowsV, 1);

    tb->addWidget(headerWidget);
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

    m_tabs->addTab(m_pianoRoll, "Piano Roll");
    m_tabs->addTab(m_otoEditor, "Oto Editor");
    splitter->addWidget(m_tabs);

    auto* sidePanel = new QWidget(this);
    sidePanel->setMinimumWidth(185);
    sidePanel->setMaximumWidth(235);
    auto* sideLayout = new QVBoxLayout(sidePanel);
    sideLayout->setContentsMargins(4, 4, 4, 4);
    sideLayout->setSpacing(4);

    auto* inspectorGroup = new QGroupBox("Note Properties", sidePanel);
    auto* grid = new QGridLayout(inspectorGroup);
    grid->setContentsMargins(6, 6, 6, 6);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(3);

    m_lyricEdit = new QLineEdit(inspectorGroup);
    m_noteNumSpin = new QSpinBox(inspectorGroup);
    m_noteNumSpin->setRange(24, 96);
    m_lengthSpin = new QSpinBox(inspectorGroup);
    m_lengthSpin->setRange(15, 3840);
    m_lengthSpin->setSingleStep(60);
    m_intensitySpin = new QSpinBox(inspectorGroup);
    m_intensitySpin->setRange(0, 200);
    m_velocitySpin = new QSpinBox(inspectorGroup);
    m_velocitySpin->setRange(0, 200);
    m_modulationSpin = new QSpinBox(inspectorGroup);
    m_modulationSpin->setRange(0, 200);
    m_portamentoSpin = new QDoubleSpinBox(inspectorGroup);
    m_portamentoSpin->setRange(0.0, 500.0);
    m_portamentoSpin->setDecimals(0);
    m_portamentoSpin->setSuffix("ms");
    m_vibratoSpin = new QDoubleSpinBox(inspectorGroup);
    m_vibratoSpin->setRange(0.0, 100.0);
    m_vibratoSpin->setDecimals(0);
    m_vibratoSpin->setSuffix("%");
    m_noteFlagsEdit = new QLineEdit(inspectorGroup);

    grid->addWidget(new QLabel("Lyric:"), 0, 0);
    grid->addWidget(m_lyricEdit, 0, 1, 1, 3);
    grid->addWidget(new QLabel("Note:"), 1, 0);
    grid->addWidget(m_noteNumSpin, 1, 1);
    grid->addWidget(new QLabel("Len:"), 1, 2);
    grid->addWidget(m_lengthSpin, 1, 3);
    grid->addWidget(new QLabel("Int:"), 2, 0);
    grid->addWidget(m_intensitySpin, 2, 1);
    grid->addWidget(new QLabel("Vel:"), 2, 2);
    grid->addWidget(m_velocitySpin, 2, 3);
    grid->addWidget(new QLabel("Mod:"), 3, 0);
    grid->addWidget(m_modulationSpin, 3, 1);
    grid->addWidget(new QLabel("Port:"), 3, 2);
    grid->addWidget(m_portamentoSpin, 3, 3);
    grid->addWidget(new QLabel("Vib:"), 4, 0);
    grid->addWidget(m_vibratoSpin, 4, 1);
    grid->addWidget(new QLabel("Flags:"), 4, 2);
    grid->addWidget(m_noteFlagsEdit, 4, 3);

    connect(m_lyricEdit, &QLineEdit::editingFinished, this, &MainWindow::onInspectorEdited);
    connect(m_noteNumSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_lengthSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_intensitySpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_velocitySpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_modulationSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_portamentoSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_vibratoSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &MainWindow::onInspectorEdited);
    connect(m_noteFlagsEdit, &QLineEdit::editingFinished, this, &MainWindow::onInspectorEdited);

    sideLayout->addWidget(inspectorGroup);

    // Arrangement Layers (Multitrack)
    auto* layersGroup = new QGroupBox("Layers (Multitrack)", sidePanel);
    auto* layersLayout = new QVBoxLayout(layersGroup);
    layersLayout->setContentsMargins(4, 4, 4, 4);
    layersLayout->setSpacing(3);

    auto* layerBtns = new QHBoxLayout();
    layerBtns->setSpacing(2);
    auto* addLayerBtn = new QPushButton("+", layersGroup);
    addLayerBtn->setFixedWidth(26);
    addLayerBtn->setToolTip("Add Arrangement Layer");
    auto* delLayerBtn = new QPushButton("-", layersGroup);
    delLayerBtn->setFixedWidth(26);
    delLayerBtn->setToolTip("Delete Active Layer");
    auto* muteLayerBtn = new QPushButton("M", layersGroup);
    muteLayerBtn->setFixedWidth(26);
    muteLayerBtn->setToolTip("Toggle Mute");
    auto* soloLayerBtn = new QPushButton("S", layersGroup);
    soloLayerBtn->setFixedWidth(26);
    soloLayerBtn->setToolTip("Toggle Solo");
    auto* ghostLayerBtn = new QPushButton("Ghost", layersGroup);
    ghostLayerBtn->setToolTip("Toggle Ghost Visibility in Background");

    layerBtns->addWidget(addLayerBtn);
    layerBtns->addWidget(delLayerBtn);
    layerBtns->addWidget(muteLayerBtn);
    layerBtns->addWidget(soloLayerBtn);
    layerBtns->addWidget(ghostLayerBtn, 1);
    layersLayout->addLayout(layerBtns);

    auto* layerList = new LayerListWidget(layersGroup);
    layerList->setMaximumHeight(110);
    layerList->setDragEnabled(true);
    layerList->setAcceptDrops(true);
    layerList->setDropIndicatorShown(true);
    layerList->setDragDropMode(QAbstractItemView::InternalMove);
    layerList->setDefaultDropAction(Qt::MoveAction);
    layerList->setContextMenuPolicy(Qt::CustomContextMenu);
    layerList->onOrderChanged = [this]() {
        syncActiveTrackFromRoll();
        const int oldActiveIdx = m_project.activeTrackIndex;
        std::vector<core::Track> reordered;
        reordered.reserve(m_project.tracks.size());
        int newActiveIdx = 0;
        for (int r = 0; r < m_layersList->count(); ++r) {
            const int origIdx = m_layersList->item(r)->data(Qt::UserRole).toInt();
            if (origIdx >= 0 && static_cast<size_t>(origIdx) < m_project.tracks.size()) {
                if (origIdx == oldActiveIdx) {
                    newActiveIdx = static_cast<int>(reordered.size());
                }
                reordered.push_back(std::move(m_project.tracks[static_cast<size_t>(origIdx)]));
            }
        }
        if (reordered.size() == m_project.tracks.size()) {
            m_project.tracks = std::move(reordered);
            m_project.activeTrackIndex = newActiveIdx;
        }
        refreshLayersList();
        updateGhostTracks();
        pushUndoSnapshot();
    };
    m_layersList = layerList;

    connect(m_layersList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0) switchActiveTrack(row);
    });
    connect(m_layersList, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = m_layersList->itemAt(pos);
        if (!item) return;
        const int idx = m_layersList->row(item);
        if (idx < 0 || static_cast<size_t>(idx) >= m_project.tracks.size()) return;

        auto& track = m_project.tracks[static_cast<size_t>(idx)];
        QMenu menu(this);

        // Volume slider action
        auto* volWidget = new QWidget(&menu);
        auto* volLayout = new QVBoxLayout(volWidget);
        volLayout->setContentsMargins(10, 4, 10, 4);
        volLayout->setSpacing(2);
        const int initVol = static_cast<int>(std::lround(std::clamp(track.volume, 0.0, 2.0) * 100.0));
        auto* volLabel = new QLabel(QString("Volume: %1%").arg(initVol), volWidget);
        auto* volSlider = new QSlider(Qt::Horizontal, volWidget);
        volSlider->setRange(0, 200);
        volSlider->setValue(initVol);
        volSlider->setMinimumWidth(160);
        volLayout->addWidget(volLabel);
        volLayout->addWidget(volSlider);
        auto* volAction = new QWidgetAction(&menu);
        volAction->setDefaultWidget(volWidget);
        menu.addAction(volAction);

        connect(volSlider, &QSlider::valueChanged, this, [this, idx, volLabel](int v) {
            if (static_cast<size_t>(idx) >= m_project.tracks.size()) return;
            m_project.tracks[static_cast<size_t>(idx)].volume = v / 100.0;
            volLabel->setText(QString("Volume: %1%").arg(v));
            setDirty(true);
        });

        // Pan slider action
        auto* panWidget = new QWidget(&menu);
        auto* panLayout = new QVBoxLayout(panWidget);
        panLayout->setContentsMargins(10, 4, 10, 4);
        panLayout->setSpacing(2);
        const int initPan = static_cast<int>(std::lround(std::clamp(track.pan, -1.0, 1.0) * 100.0));
        auto* panLabel = new QLabel(formatPanLabel(initPan), panWidget);
        auto* panSlider = new QSlider(Qt::Horizontal, panWidget);
        panSlider->setRange(-100, 100);
        panSlider->setValue(initPan);
        panSlider->setMinimumWidth(160);
        panLayout->addWidget(panLabel);
        panLayout->addWidget(panSlider);
        auto* panAction = new QWidgetAction(&menu);
        panAction->setDefaultWidget(panWidget);
        menu.addAction(panAction);

        connect(panSlider, &QSlider::valueChanged, this, [this, idx, panLabel](int v) {
            if (static_cast<size_t>(idx) >= m_project.tracks.size()) return;
            m_project.tracks[static_cast<size_t>(idx)].pan = v / 100.0;
            panLabel->setText(formatPanLabel(v));
            setDirty(true);
        });

        menu.addSeparator();

        // Opacity slider action
        auto* opWidget = new QWidget(&menu);
        auto* opLayout = new QVBoxLayout(opWidget);
        opLayout->setContentsMargins(10, 4, 10, 4);
        opLayout->setSpacing(2);
        const int initOp = static_cast<int>(std::lround(std::clamp(track.opacity, 0.1, 1.0) * 100.0));
        auto* opLabel = new QLabel(QString("Opacity: %1%").arg(initOp), opWidget);
        auto* opSlider = new QSlider(Qt::Horizontal, opWidget);
        opSlider->setRange(10, 100);
        opSlider->setValue(initOp);
        opSlider->setMinimumWidth(160);
        opLayout->addWidget(opLabel);
        opLayout->addWidget(opSlider);
        auto* opAction = new QWidgetAction(&menu);
        opAction->setDefaultWidget(opWidget);
        menu.addAction(opAction);

        connect(opSlider, &QSlider::valueChanged, this, [this, idx, item, opLabel](int v) {
            if (static_cast<size_t>(idx) >= m_project.tracks.size()) return;
            auto& tr = m_project.tracks[static_cast<size_t>(idx)];
            tr.opacity = v / 100.0;
            opLabel->setText(QString("Opacity: %1%").arg(v));
            item->setIcon(makeLayerSwatchIcon(tr.color, tr.opacity));
            if (idx == m_project.activeTrackIndex) {
                m_pianoRoll->setActiveTrackAppearance(QColor(QString::fromStdString(tr.color)), tr.opacity);
            } else {
                updateGhostTracks();
            }
            setDirty(true);
        });

        QAction* colorAct = menu.addAction("Choose Color...");
        connect(colorAct, &QAction::triggered, this, [this, idx]() {
            if (static_cast<size_t>(idx) >= m_project.tracks.size()) return;
            auto& tr = m_project.tracks[static_cast<size_t>(idx)];
            const QColor cur(QString::fromStdString(tr.color));
            const QColor chosen = QColorDialog::getColor(cur.isValid() ? cur : QColor(0, 165, 225),
                                                         this, "Choose Layer Color");
            if (chosen.isValid()) {
                tr.color = chosen.name(QColor::HexRgb).toStdString();
                refreshLayersList();
                if (idx == m_project.activeTrackIndex) {
                    m_pianoRoll->setActiveTrackAppearance(chosen, tr.opacity);
                } else {
                    updateGhostTracks();
                }
                setDirty(true);
            }
        });

        menu.addSeparator();
        QAction* resetMixAct = menu.addAction("Reset Volume & Pan");
        connect(resetMixAct, &QAction::triggered, this, [this, idx]() {
            if (static_cast<size_t>(idx) >= m_project.tracks.size()) return;
            m_project.tracks[static_cast<size_t>(idx)].volume = 1.0;
            m_project.tracks[static_cast<size_t>(idx)].pan = 0.0;
            setDirty(true);
        });

        menu.exec(m_layersList->viewport()->mapToGlobal(pos));
        pushUndoSnapshot();
    });
    connect(m_layersList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const int idx = m_layersList->row(item);
        if (idx < 0 || static_cast<size_t>(idx) >= m_project.tracks.size()) return;
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Rename Layer", "Layer Name:",
                                                   QLineEdit::Normal,
                                                   QString::fromStdString(m_project.tracks[static_cast<size_t>(idx)].name), &ok);
        if (ok && !name.trimmed().isEmpty()) {
            m_project.tracks[static_cast<size_t>(idx)].name = name.trimmed().toStdString();
            refreshLayersList();
            pushUndoSnapshot();
        }
    });
    layersLayout->addWidget(m_layersList);

    connect(addLayerBtn, &QPushButton::clicked, this, [this]() {
        syncActiveTrackFromRoll();
        static constexpr std::array<const char*, 6> kLayerPalette = {
            "#00A5E1", "#E05A9F", "#4CAF50", "#FF9800", "#8E5CE6", "#009688"
        };
        core::Track t;
        t.id = static_cast<int>(m_project.tracks.size()) + 1;
        t.name = "Layer " + std::to_string(t.id);
        t.color = kLayerPalette[m_project.tracks.size() % kLayerPalette.size()];
        m_project.tracks.push_back(std::move(t));
        refreshLayersList();
        switchActiveTrack(static_cast<int>(m_project.tracks.size()) - 1);
        pushUndoSnapshot();
    });
    connect(delLayerBtn, &QPushButton::clicked, this, [this]() {
        if (m_project.tracks.size() <= 1) return;
        syncActiveTrackFromRoll();
        const int idx = m_project.activeTrackIndex;
        if (idx >= 0 && static_cast<size_t>(idx) < m_project.tracks.size()) {
            m_project.tracks.erase(m_project.tracks.begin() + idx);
            m_project.activeTrackIndex = std::clamp(idx - 1, 0, static_cast<int>(m_project.tracks.size()) - 1);
            applyProjectToUi();
            pushUndoSnapshot();
        }
    });
    connect(muteLayerBtn, &QPushButton::clicked, this, [this]() {
        const int idx = m_project.activeTrackIndex;
        if (idx >= 0 && static_cast<size_t>(idx) < m_project.tracks.size()) {
            auto& tr = m_project.tracks[static_cast<size_t>(idx)];
            tr.muted = !tr.muted;
            refreshLayersList();
            pushUndoSnapshot();
        }
    });
    connect(soloLayerBtn, &QPushButton::clicked, this, [this]() {
        const int idx = m_project.activeTrackIndex;
        if (idx >= 0 && static_cast<size_t>(idx) < m_project.tracks.size()) {
            auto& tr = m_project.tracks[static_cast<size_t>(idx)];
            tr.solo = !tr.solo;
            refreshLayersList();
            pushUndoSnapshot();
        }
    });
    connect(ghostLayerBtn, &QPushButton::clicked, this, [this]() {
        const int idx = m_project.activeTrackIndex;
        if (idx >= 0 && static_cast<size_t>(idx) < m_project.tracks.size()) {
            auto& tr = m_project.tracks[static_cast<size_t>(idx)];
            tr.visible = !tr.visible;
            refreshLayersList();
            updateGhostTracks();
            pushUndoSnapshot();
        }
    });

    sideLayout->addWidget(layersGroup);

    auto* otoGroup = new QGroupBox("Voicebank (oto.ini)", sidePanel);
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
    refreshSingersBtn->setToolTip("Rescan singers folder");
    connect(refreshSingersBtn, &QPushButton::clicked, this, &MainWindow::scanSingersFolder);
    singerRow->addWidget(m_singerCombo, 1);
    singerRow->addWidget(refreshSingersBtn);
    otoLayout->addLayout(singerRow);

    m_otoList = new QListWidget(otoGroup);
    connect(m_otoList, &QListWidget::itemClicked, this, &MainWindow::onOtoItemClicked);
    connect(m_otoList, &QListWidget::itemDoubleClicked, this, &MainWindow::onOtoItemActivated);
    otoLayout->addWidget(m_otoList);
    sideLayout->addWidget(otoGroup, 1);

    splitter->addWidget(sidePanel);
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

void MainWindow::applySettings() {
    if (m_playing) onStop(); else stopRenderThread();
    m_synth.setF0Method(m_settings.f0Method);
    if (m_settings.resamplerMode == 2 && !m_settings.externalResamplerPath.isEmpty()) {
        m_synth.setResampler(std::make_shared<audio::ExternalResampler>(m_settings.externalResamplerPath.toStdString()));
    } else if (m_settings.resamplerMode == 1) {
        m_synth.setResampler(std::make_shared<audio::BuiltinResampler>());
    } else {
        m_synth.setResampler(std::make_shared<audio::TainahResampler>());
    }

    if (m_settings.wavtoolMode == 1 && !m_settings.externalWavtoolPath.isEmpty()) {
        m_synth.setWavtool(std::make_shared<audio::ExternalWavtool>(m_settings.externalWavtoolPath.toStdString()));
    } else {
        m_synth.setWavtool(std::make_shared<audio::BuiltinWavtool>());
    }
}

void MainWindow::loadDemoProject() {
    m_currentUstPath.clear();
    m_project = core::Project{};
    m_project.name = "Demo UTAU-RT";
    m_project.tempo = m_settings.defaultTempo;
    m_project.globalFlags = m_settings.defaultFlags.toStdString();

    const std::vector<std::pair<std::string, int>> demo = {
        {"a", 60}, {"i", 62}, {"u", 64}, {"e", 65}, {"o", 67}
    };
    int tick = 0, id = 1;
    for (const auto& [lyric, pitch] : demo) {
        core::Note n;
        n.id = id++;
        n.startTick = tick;
        n.lengthTicks = core::kTicksPerBeat;
        n.noteNum = pitch;
        n.lyric = lyric;
        n.intensity = 100 + (id % 3) * 15;
        m_project.activeTrack().notes.push_back(n);
        tick += core::kTicksPerBeat;
    }

    m_bpmSpin->blockSignals(true);
    m_bpmSpin->setValue(m_project.tempo);
    m_bpmSpin->blockSignals(false);
    m_globalFlagsEdit->blockSignals(true);
    m_globalFlagsEdit->setText(m_settings.defaultFlags);
    m_globalFlagsEdit->blockSignals(false);

    applyProjectToUi();
    resetHistory();
    setDirty(false);
}

void MainWindow::setDirty(bool dirty) {
    m_isDirty = dirty;
    updateWindowTitle();
}

void MainWindow::updateWindowTitle() {
    const QString fileLabel = m_currentUstPath.isEmpty()
        ? "Untitled"
        : QFileInfo(m_currentUstPath).fileName();
    setWindowTitle(QString("%1%2 - UTAU-RT").arg(m_isDirty ? "*" : "").arg(fileLabel));
}

void MainWindow::refreshRecentMenu() {
    if (!m_recentMenu) return;
    m_recentMenu->clear();
    if (m_settings.recentProjects.isEmpty()) {
        auto* emptyAct = m_recentMenu->addAction("(No recent projects)");
        emptyAct->setEnabled(false);
        return;
    }
    for (const QString& path : m_settings.recentProjects) {
        m_recentMenu->addAction(path, this, [this, path]() {
            if (maybeSaveChanges()) {
                openUstPath(path);
            }
        });
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction("Clear Recent Projects", this, [this]() {
        m_settings.recentProjects.clear();
        m_settings.save();
        refreshRecentMenu();
    });
}

bool MainWindow::maybeSaveChanges() {
    if (!m_isDirty) return true;
    const auto res = QMessageBox::question(
        this, "Unsaved Changes",
        "The current project has unsaved changes. Save before continuing?",
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (res == QMessageBox::Cancel) return false;
    if (res == QMessageBox::Save) {
        onSaveUst();
        return !m_isDirty;
    }
    return true;
}

namespace {

/// History compares project content only: switching the active layer is navigation, not an edit.
bool sameProjectContent(const core::Project& a, const core::Project& b) {
    if (a.activeTrackIndex == b.activeTrackIndex) return a == b;
    core::Project tmp = b;
    tmp.activeTrackIndex = a.activeTrackIndex;
    return a == tmp;
}

} // namespace

void MainWindow::pushUndoSnapshot() {
    if (m_applyingHistory) return;
    syncActiveTrackFromRoll();
    if (!sameProjectContent(m_lastCommitted, m_project)) {
        m_undoStack.push_back(m_lastCommitted);
        if (m_undoStack.size() > kMaxUndoSteps) {
            m_undoStack.erase(m_undoStack.begin());
        }
        m_redoStack.clear();
        m_lastCommitted = m_project;
        setDirty(true);
    }
}

void MainWindow::resetHistory() {
    syncActiveTrackFromRoll();
    m_undoStack.clear();
    m_redoStack.clear();
    m_lastCommitted = m_project;
}

void MainWindow::applyProjectToUi() {
    const bool prevApplying = m_applyingHistory;
    m_applyingHistory = true;
    m_project.normalizeTracks();

    m_bpmSpin->blockSignals(true);
    m_bpmSpin->setValue(m_project.tempo);
    m_bpmSpin->blockSignals(false);
    m_mode2Check->blockSignals(true);
    m_mode2Check->setChecked(m_project.mode2);
    m_mode2Check->blockSignals(false);
    m_globalFlagsEdit->blockSignals(true);
    m_globalFlagsEdit->setText(QString::fromStdString(m_project.globalFlags));
    m_globalFlagsEdit->blockSignals(false);

    m_pianoRoll->setTempo(m_project.tempo);
    m_pianoRoll->setMode2(m_project.mode2);
    refreshLayersList();
    const auto& active = m_project.activeTrack();
    m_pianoRoll->setNotes(active.notes);
    updateGhostTracks();
    m_applyingHistory = prevApplying;
}

void MainWindow::refreshOtoList() {
    m_otoList->clear();
    for (size_t i = 0; i < m_voicebank.entries.size(); ++i) {
        const auto& entry = m_voicebank.entries[i];
        auto* item = new QListWidgetItem(
            QString("%1  [%2]")
                .arg(QString::fromStdString(entry.alias))
                .arg(QString::fromStdString(entry.wavFile)));
        item->setData(Qt::UserRole, static_cast<int>(i));
        m_otoList->addItem(item);
    }
}

void MainWindow::applyMode2PointsToSelected() {
    auto* n = m_pianoRoll->findNoteById(m_pianoRoll->selectedNoteId());
    if (!n) return;
    const core::Note* prev = nullptr;
    for (const auto& candidate : m_pianoRoll->notes()) {
        if (candidate.startTick < n->startTick && (!prev || candidate.startTick > prev->startTick)) {
            prev = &candidate;
        }
    }
    core::Note updated = *n;
    core::ensureDefaultMode2Points(updated, prev);
    m_pianoRoll->updateNote(updated);
}

void MainWindow::clearPitchOnSelected() {
    auto* n = m_pianoRoll->findNoteById(m_pianoRoll->selectedNoteId());
    if (!n) return;
    core::Note updated = *n;
    updated.pitchPoints.clear();
    updated.pitchBend.clear();
    m_pianoRoll->updateNote(updated);
}

void MainWindow::applyAutoCrossfade() {
    auto notes = m_pianoRoll->notes();
    if (notes.size() < 2) return;

    // Sort indices by startTick so crossfade pairs follow musical order
    std::vector<size_t> order(notes.size());
    for (size_t i = 0; i < notes.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&notes](size_t a, size_t b) {
        return notes[a].startTick < notes[b].startTick;
    });

    const auto& selIds = m_pianoRoll->selectedNoteIds();
    const bool onlySelected = !selIds.empty();
    int appliedCount = 0;

    for (size_t k = 1; k < order.size(); ++k) {
        auto& prev = notes[order[k - 1]];
        auto& cur = notes[order[k]];
        if (onlySelected && selIds.count(cur.id) == 0 && selIds.count(prev.id) == 0) {
            continue;
        }
        if (prev.lyric == "R" || prev.lyric == "r" || prev.lyric.empty() ||
            cur.lyric == "R" || cur.lyric == "r" || cur.lyric.empty()) {
            continue;
        }
        const int gapTicks = cur.startTick - (prev.startTick + prev.lengthTicks);
        if (gapTicks > 20) continue; // Only crossfade touching/adjacent notes

        const auto* oto = m_vbCache.findOto(cur.lyric, cur.noteNum, prev.lyric);
        double ovlMs = cur.voiceOverlapOverrideMs.value_or(oto ? std::max(5.0, oto->overlapMs) : 20.0);
        const double preMs = cur.preUtteranceOverrideMs.value_or(oto ? std::max(0.0, oto->preutteranceMs) : 0.0);

        // Legacy UTAU short-note proportional clamping
        const double prevTempo = prev.tempoOverride.value_or(m_project.tempo);
        const double prevDurMs = (static_cast<double>(prev.lengthTicks) / core::kTicksPerBeat) * (60000.0 / std::max(20.0, prevTempo));
        const double availMs = std::max(5.0, prevDurMs * 0.5);
        if (preMs > availMs && preMs > 1e-3) {
            const double scale = availMs / preMs;
            ovlMs *= scale;
        }
        ovlMs = std::clamp(ovlMs, 5.0, std::max(5.0, prevDurMs * 0.6));

        cur.envelope.p1 = 0.0;
        cur.envelope.p2 = ovlMs;
        cur.envelope.v1 = 0.0;
        cur.envelope.v2 = 100.0;
        prev.envelope.p4 = ovlMs;
        prev.envelope.v4 = 0.0;
        ++appliedCount;
    }
    m_pianoRoll->setNotes(std::move(notes));
    onNotesChanged();
    statusBar()->showMessage(QString("Auto crossfade (ACPT) applied to %1 transition(s).").arg(appliedCount));
}

void MainWindow::resetAllEnvelopes() {
    auto notes = m_pianoRoll->notes();
    for (auto& n : notes) {
        n.envelope = core::Envelope{};
    }
    m_pianoRoll->setNotes(std::move(notes));
    onNotesChanged();
    statusBar()->showMessage("Envelopes reset to default.");
}

void MainWindow::applyBatchLyrics() {
    const QStringList tokens = m_batchLyricEdit->text().split(' ', Qt::SkipEmptyParts);
    if (tokens.isEmpty()) return;
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) {
        int tick = 0, id = 1;
        const int len = m_lengthCombo ? m_lengthCombo->currentData().toInt() : 480;
        for (const auto& tok : tokens) {
            core::Note n;
            n.id = id++;
            n.startTick = tick;
            n.lengthTicks = len;
            n.noteNum = 60;
            n.lyric = tok.toStdString();
            notes.push_back(n);
            tick += len;
        }
    } else {
        size_t tIdx = 0;
        const auto& sel = m_pianoRoll->selectedNoteIds();
        for (auto& n : notes) {
            if ((sel.empty() || sel.count(n.id) > 0) && tIdx < static_cast<size_t>(tokens.size())) {
                n.lyric = tokens[static_cast<int>(tIdx++)].toStdString();
            }
        }
    }
    m_pianoRoll->setNotes(std::move(notes));
    onNotesChanged();
}

void MainWindow::syncActiveTrackFromRoll() {
    m_project.activeTrack().notes = m_pianoRoll->notes();
}

void MainWindow::switchActiveTrack(int index) {
    if (index < 0 || static_cast<size_t>(index) >= m_project.tracks.size()) return;
    if (index != m_project.activeTrackIndex &&
        m_project.activeTrackIndex >= 0 &&
        static_cast<size_t>(m_project.activeTrackIndex) < m_project.tracks.size()) {
        m_project.tracks[static_cast<size_t>(m_project.activeTrackIndex)].notes = m_pianoRoll->notes();
    }
    m_project.activeTrackIndex = index;
    const auto& active = m_project.tracks[static_cast<size_t>(index)];
    const bool prevApplying = m_applyingHistory;
    m_applyingHistory = true;
    m_pianoRoll->setNotes(active.notes);
    m_applyingHistory = prevApplying;
    m_pianoRoll->setActiveTrackAppearance(QColor(QString::fromStdString(active.color)), active.opacity);
    updateGhostTracks();
}

void MainWindow::refreshLayersList() {
    if (!m_layersList) return;
    m_layersList->blockSignals(true);
    m_layersList->clear();
    for (size_t i = 0; i < m_project.tracks.size(); ++i) {
        const auto& t = m_project.tracks[i];
        QString flags;
        if (t.muted) flags += "[M]";
        if (t.solo) flags += "[S]";
        if (t.visible) flags += "[G]";
        const QString label = flags.isEmpty()
            ? QString::fromStdString(t.name)
            : QString("%1  %2").arg(QString::fromStdString(t.name), flags);
        auto* item = new QListWidgetItem(makeLayerSwatchIcon(t.color, t.opacity), label);
        item->setData(Qt::UserRole, static_cast<int>(i));
        m_layersList->addItem(item);
    }
    if (m_project.activeTrackIndex >= 0 && m_project.activeTrackIndex < m_layersList->count()) {
        m_layersList->setCurrentRow(m_project.activeTrackIndex);
    }
    m_layersList->blockSignals(false);
}

void MainWindow::updateGhostTracks() {
    if (m_project.activeTrackIndex >= 0 &&
        static_cast<size_t>(m_project.activeTrackIndex) < m_project.tracks.size()) {
        const auto& active = m_project.tracks[static_cast<size_t>(m_project.activeTrackIndex)];
        m_pianoRoll->setActiveTrackAppearance(QColor(QString::fromStdString(active.color)), active.opacity);
    }
    std::vector<PianoRollWidget::GhostTrack> ghosts;
    for (size_t i = 0; i < m_project.tracks.size(); ++i) {
        if (static_cast<int>(i) == m_project.activeTrackIndex) continue;
        const auto& t = m_project.tracks[i];
        if (t.visible) {
            PianoRollWidget::GhostTrack gt;
            gt.notes = t.notes;
            gt.color = QColor(QString::fromStdString(t.color));
            gt.opacity = t.opacity;
            ghosts.push_back(std::move(gt));
        }
    }
    m_pianoRoll->setGhostTracks(std::move(ghosts));
}

void MainWindow::onNewProject() {
    if (!maybeSaveChanges()) return;
    onStop();
    m_currentUstPath.clear();
    m_project = core::Project{};
    m_project.tempo = m_settings.defaultTempo;
    m_project.globalFlags = m_settings.defaultFlags.toStdString();
    applyProjectToUi();
    resetHistory();
    setDirty(false);
    statusBar()->showMessage("New project created.");
}

void MainWindow::onOpenUst() {
    if (!maybeSaveChanges()) return;
    const QString path = QFileDialog::getOpenFileName(this, "Open .ust File", QString(), "UTAU Sequence (*.ust);;All Files (*)");
    if (!path.isEmpty()) {
        openUstPath(path);
    }
}

void MainWindow::openUstPath(const QString& path) {
    if (!QFileInfo::exists(path)) {
        QMessageBox::warning(this, "File Not Found", QString("Could not find '%1'.").arg(path));
        m_settings.recentProjects.removeAll(path);
        m_settings.save();
        refreshRecentMenu();
        return;
    }

    onStop();
    m_currentUstPath = path;
    m_project = core::loadUstFile(path.toStdString());
    applyProjectToUi();
    resetHistory();

    m_settings.addRecentProject(path);
    m_settings.save();
    refreshRecentMenu();
    setDirty(false);
    size_t totalNotes = 0;
    for (const auto& t : m_project.tracks) totalNotes += t.notes.size();
    statusBar()->showMessage(QString("Loaded %1 (%2 notes, %3 layers)")
                                 .arg(path).arg(totalNotes).arg(m_project.tracks.size()));
}

void MainWindow::onSaveUst() {
    if (m_currentUstPath.isEmpty()) {
        onSaveUstAs();
        return;
    }
    saveUstToPath(m_currentUstPath);
}

void MainWindow::onSaveUstAs() {
    const QString path = QFileDialog::getSaveFileName(this, "Save .ust File", "project.ust", "UTAU Sequence (*.ust)");
    if (!path.isEmpty()) {
        saveUstToPath(path);
    }
}

bool MainWindow::saveUstToPath(const QString& path) {
    syncActiveTrackFromRoll();
    if (core::saveUstFile(path.toStdString(), m_project)) {
        m_currentUstPath = path;
        m_settings.addRecentProject(path);
        m_settings.save();
        refreshRecentMenu();
        setDirty(false);
        statusBar()->showMessage(QString("Project saved to %1").arg(path));
        return true;
    }
    QMessageBox::warning(this, "Save Error", "Could not write the .ust file.");
    return false;
}

void MainWindow::onExportWav() {
    const QString path = QFileDialog::getSaveFileName(this, "Export WAV", "output.wav", "WAV Audio (*.wav)");
    if (path.isEmpty()) return;

    syncActiveTrackFromRoll();
    const auto rendered = m_synth.renderProject(m_project, m_vbCache);
    std::string err;
    if (core::saveWavFile16(path.toStdString(), rendered.sampleRate, rendered.samples, &err, rendered.channels)) {
        statusBar()->showMessage(QString("Audio exported to %1").arg(path));
    } else {
        QMessageBox::warning(this, "WAV Export Error", QString::fromStdString(err));
    }
}

void MainWindow::onLoadOtoIni() {
    const QString path = QFileDialog::getOpenFileName(this, "Load oto.ini", QString(), "oto.ini (oto.ini);;INI (*.ini);;All Files (*)");
    if (path.isEmpty()) return;
    if (m_playing) onStop(); else stopRenderThread();

    m_otoFilePath = path.toStdString();
    m_voicebank.rootDir = std::filesystem::path(m_otoFilePath).parent_path().string();
    m_voicebank.entries = core::loadOtoIniFile(m_otoFilePath);
    m_vbCache.setVoicebank(m_voicebank);
    m_synth.clearCache();
    refreshOtoList();
    statusBar()->showMessage(QString("Loaded %1 oto.ini entries").arg(m_voicebank.entries.size()));
}

void MainWindow::onLoadVoicebankDir() {
    const QString dir = QFileDialog::getExistingDirectory(this, "Select Voicebank Folder");
    if (dir.isEmpty()) return;
    loadVoicebankDirectory(dir);
}

void MainWindow::scanSingersFolder() {
    if (!m_singerCombo) return;
    namespace fs = std::filesystem;

    std::vector<fs::path> candidates;
    if (!m_settings.singersDir.isEmpty()) {
        candidates.emplace_back(m_settings.singersDir.toStdString());
    }
    candidates.push_back(fs::current_path() / "cantores");
    candidates.push_back(fs::path(QCoreApplication::applicationDirPath().toStdString()).parent_path() / "cantores");
    candidates.push_back(fs::path(QCoreApplication::applicationDirPath().toStdString()) / "cantores");

    fs::path singersDir;
    for (const auto& c : candidates) {
        if (fs::exists(c) && fs::is_directory(c)) {
            singersDir = fs::canonical(c);
            break;
        }
    }

    m_singerCombo->blockSignals(true);
    m_singerCombo->clear();
    m_singerCombo->addItem("(Select Singer)", QString());
    if (!singersDir.empty()) {
        std::vector<fs::path> dirs;
        for (const auto& entry : fs::directory_iterator(singersDir)) {
            if (entry.is_directory()) {
                dirs.push_back(entry.path());
            }
        }
        std::sort(dirs.begin(), dirs.end());
        for (const auto& d : dirs) {
            m_singerCombo->addItem(QString::fromStdString(d.filename().string()),
                                   QString::fromStdString(d.string()));
        }
    }
    m_singerCombo->blockSignals(false);
}

void MainWindow::loadVoicebankDirectory(const QString& dir) {
    if (dir.isEmpty()) return;
    if (m_playing) onStop(); else stopRenderThread();
    m_otoFilePath = (std::filesystem::path(dir.toStdString()) / "oto.ini").string();
    m_vbCache.loadDirectory(dir.toStdString(), m_voicebank);
    m_synth.clearCache();
    m_pianoRoll->setVoicebankName(QString::fromStdString(m_voicebank.name));

    if (!m_voicebank.imagePath.empty()) {
        const auto imgFull = std::filesystem::path(dir.toStdString()) / m_voicebank.imagePath;
        QPixmap pm(QString::fromStdString(imgFull.string()));
        if (!pm.isNull()) {
            m_vbIconLabel->setPixmap(pm.scaled(48, 48, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        }
    }

    m_settings.lastVoicebankDir = dir;
    m_settings.save();
    refreshOtoList();
    statusBar()->showMessage(QString("Voicebank '%1' loaded (%2 entries)")
                                 .arg(QString::fromStdString(m_voicebank.name))
                                 .arg(m_voicebank.entries.size()));
}

void MainWindow::onOpenSettings() {
    SettingsDialog dlg(m_settings, this);
    if (dlg.exec() != QDialog::Accepted) return;

    m_settings = dlg.settings();
    m_settings.save();
    applySettings();
    scanSingersFolder();
    statusBar()->showMessage(QString("Settings saved. Resampler: %1 | Wavtool: %2")
                                 .arg(QString::fromStdString(m_synth.resamplerName()))
                                 .arg(QString::fromStdString(m_synth.wavtoolName())));
}

void MainWindow::restoreHistoryState(core::Project state) {
    m_project = std::move(state);
    applyProjectToUi();
    // The piano roll may normalize notes (auto Mode2 links); commit what it actually shows.
    syncActiveTrackFromRoll();
    m_lastCommitted = m_project;
    syncInspectorFromNote(m_pianoRoll->selectedNoteId());
    setDirty(true);
}

void MainWindow::onUndo() {
    pushUndoSnapshot(); // capture any pending uncommitted edit first
    if (m_undoStack.empty()) return;
    m_redoStack.push_back(m_project);
    core::Project prev = std::move(m_undoStack.back());
    m_undoStack.pop_back();
    restoreHistoryState(std::move(prev));
    statusBar()->showMessage("Undo.");
}

void MainWindow::onRedo() {
    pushUndoSnapshot();
    if (m_redoStack.empty()) return;
    m_undoStack.push_back(m_project);
    core::Project next = std::move(m_redoStack.back());
    m_redoStack.pop_back();
    restoreHistoryState(std::move(next));
    statusBar()->showMessage("Redo.");
}

void MainWindow::onPlayToggle() {
    if (m_playing) {
        onStop();
        return;
    }

    syncActiveTrackFromRoll();
    bool hasAnyNotes = false;
    for (const auto& t : m_project.tracks) {
        if (!t.notes.empty()) {
            hasAnyNotes = true;
            break;
        }
    }
    if (!hasAnyNotes) {
        statusBar()->showMessage("No notes to play.");
        return;
    }

    stopRenderThread();
    m_playStartTick = m_pianoRoll->playheadTick();
    if (!m_player.startStream(audio::SynthEngine::kDefaultSampleRate, 2)) {
        QMessageBox::warning(this, "Audio Error", "Failed to initialize audio device (PulseAudio/PipeWire/ALSA).");
        return;
    }

    m_playing = true;
    m_playTimer->start();
    m_renderCancel.store(false, std::memory_order_release);
    const core::Project projSnap = m_project;
    const int startTick = m_playStartTick;
    m_renderThread = std::thread([this, projSnap, startTick]() {
        m_synth.renderProjectStreaming(
            projSnap, m_vbCache, startTick, m_renderCancel,
            [this](std::vector<float>&& chunk) {
                if (!m_renderCancel.load(std::memory_order_acquire)) {
                    m_player.pushStreamSamples(chunk);
                }
            });
        m_player.finishStream();
    });
    statusBar()->showMessage(QString("Playing (%1)...").arg(QString::fromStdString(m_synth.resamplerName())));
}

void MainWindow::onStop() {
    m_playing = false;
    m_playTimer->stop();
    stopRenderThread();
    m_player.stop();
    m_playStartTick = 0;
    m_pianoRoll->setPlayheadTick(0);
    statusBar()->showMessage("Stopped.");
}

void MainWindow::onPlaybackTick() {
    if (!m_player.isPlaying()) {
        onStop();
        return;
    }
    const double elapsedSec = static_cast<double>(m_player.currentSample()) / std::max(1, m_player.sampleRate());
    const double beats = elapsedSec * (m_project.tempo / 60.0);
    m_pianoRoll->setPlayheadTick(m_playStartTick + static_cast<int>(beats * core::kTicksPerBeat));
}

void MainWindow::onNoteSelected(int noteId) {
    syncInspectorFromNote(noteId);
}

void MainWindow::onNotesChanged() {
    pushUndoSnapshot();
    syncInspectorFromNote(m_pianoRoll->selectedNoteId());
}

void MainWindow::syncInspectorFromNote(int noteId) {
    m_updatingInspector = true;
    const auto* note = m_pianoRoll->findNoteById(noteId);
    const bool hasNote = (note != nullptr);

    m_lyricEdit->setEnabled(hasNote);
    m_noteNumSpin->setEnabled(hasNote);
    m_lengthSpin->setEnabled(hasNote);
    m_intensitySpin->setEnabled(hasNote);
    m_velocitySpin->setEnabled(hasNote);
    m_modulationSpin->setEnabled(hasNote);
    m_portamentoSpin->setEnabled(hasNote);
    m_vibratoSpin->setEnabled(hasNote);
    m_noteFlagsEdit->setEnabled(hasNote);

    if (hasNote) {
        m_lyricEdit->setText(QString::fromStdString(note->lyric));
        m_noteNumSpin->setValue(note->noteNum);
        m_lengthSpin->setValue(note->lengthTicks);
        m_intensitySpin->setValue(note->intensity);
        m_velocitySpin->setValue(note->velocity);
        m_modulationSpin->setValue(note->modulation);
        m_portamentoSpin->setValue(note->portamentoMs);
        m_vibratoSpin->setValue(note->vibratoLengthPct);
        m_noteFlagsEdit->setText(QString::fromStdString(note->flags));
    } else {
        m_lyricEdit->clear();
        m_noteFlagsEdit->clear();
    }
    m_updatingInspector = false;
}

void MainWindow::onInspectorEdited() {
    if (m_updatingInspector) return;
    const int id = m_pianoRoll->selectedNoteId();
    auto* existing = m_pianoRoll->findNoteById(id);
    if (!existing) return;

    core::Note updated = *existing;
    updated.lyric = m_lyricEdit->text().toStdString();
    updated.noteNum = m_noteNumSpin->value();
    updated.lengthTicks = m_lengthSpin->value();
    updated.intensity = m_intensitySpin->value();
    updated.velocity = m_velocitySpin->value();
    updated.modulation = m_modulationSpin->value();
    const double newPort = m_portamentoSpin->value();
    if (std::abs(newPort - updated.portamentoMs) > 0.01 && updated.pitchPoints.size() == 1) {
        updated.pbsTimeMs = -newPort * 0.5;
        updated.pitchPoints[0].widthMs = std::max(1.0, newPort);
    }
    updated.portamentoMs = newPort;
    updated.vibratoLengthPct = m_vibratoSpin->value();
    updated.flags = m_noteFlagsEdit->text().toStdString();

    m_pianoRoll->updateNote(updated);
}

void MainWindow::onOtoItemClicked(QListWidgetItem* item) {
    if (!item) return;
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || static_cast<size_t>(idx) >= m_voicebank.entries.size()) return;

    const auto& entry = m_voicebank.entries[static_cast<size_t>(idx)];
    m_otoEditor->setEntry(entry, m_vbCache.getWav(entry.wavFile));
}

void MainWindow::onOtoItemActivated(QListWidgetItem* item) {
    if (!item) return;
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || static_cast<size_t>(idx) >= m_voicebank.entries.size()) return;

    const int id = m_pianoRoll->selectedNoteId();
    auto* existing = m_pianoRoll->findNoteById(id);
    if (!existing) return;

    core::Note updated = *existing;
    updated.lyric = m_voicebank.entries[static_cast<size_t>(idx)].alias;
    m_pianoRoll->updateNote(updated);
    syncInspectorFromNote(id);
}

void MainWindow::onOtoEntryEdited(const core::OtoEntry& updated) {
    const int row = m_otoList->currentRow();
    if (row >= 0 && static_cast<size_t>(row) < m_voicebank.entries.size()) {
        m_voicebank.entries[static_cast<size_t>(row)] = updated;
        if (auto* item = m_otoList->item(row)) {
            item->setText(QString("%1  [%2]")
                              .arg(QString::fromStdString(updated.alias))
                              .arg(QString::fromStdString(updated.wavFile)));
        }
        if (m_playing) onStop(); else stopRenderThread();
        m_vbCache.setVoicebank(m_voicebank);
        m_synth.clearCache();
        m_pianoRoll->update();
    }
}

void MainWindow::onOtoAuditionRequested(const core::OtoEntry& entry) {
    auto wav = m_vbCache.getWav(entry.wavFile);
    if (!wav) return;
    const auto rendered = m_synth.renderOtoPreview(entry, *wav, 60, 650.0);
    m_player.playBuffer(rendered.samples, rendered.sampleRate);
}

void MainWindow::onOtoSaveRequested() {
    if (m_otoFilePath.empty() && m_voicebank.rootDir.empty()) return;

    const int row = m_otoList->currentRow();
    if (row >= 0 && static_cast<size_t>(row) < m_voicebank.entries.size()) {
        m_voicebank.entries[static_cast<size_t>(row)] = m_otoEditor->entry();
    }

    namespace fs = std::filesystem;
    bool allSaved = true;
    if (!m_voicebank.rootDir.empty()) {
        std::map<fs::path, std::vector<core::OtoEntry>> grouped;
        for (const auto& e : m_voicebank.entries) {
            const fs::path rel(e.wavFile);
            const fs::path parent = rel.parent_path();
            core::OtoEntry local = e;
            local.wavFile = rel.filename().string();
            grouped[parent].push_back(std::move(local));
        }
        for (const auto& [subDir, entries] : grouped) {
            const fs::path target = subDir.empty()
                ? (fs::path(m_voicebank.rootDir) / "oto.ini")
                : (fs::path(m_voicebank.rootDir) / subDir / "oto.ini");
            if (!core::saveOtoIniFile(target.string(), entries)) {
                allSaved = false;
            }
        }
    } else {
        allSaved = core::saveOtoIniFile(m_otoFilePath, m_voicebank.entries);
    }

    if (m_playing) onStop(); else stopRenderThread();
    m_vbCache.setVoicebank(m_voicebank);
    m_synth.clearCache();
    refreshOtoList();
    if (row >= 0 && row < m_otoList->count()) {
        m_otoList->setCurrentRow(row);
    }
    m_pianoRoll->update();

    if (allSaved) {
        statusBar()->showMessage("Saved oto.ini and applied changes to voicebank and Piano Roll.");
    } else {
        QMessageBox::warning(this, "Save Error", "Could not write one or more oto.ini files.");
    }
}

void MainWindow::onNoteAuditionRequested(const core::Note& note) {
    if (m_playing || !m_settings.auditionOnClick) return;
    if (note.lyric == "R" || note.lyric == "r" || note.lyric.empty()) return;
    const auto rendered = m_synth.renderNotePreview(note, m_project, m_vbCache, 240.0);
    m_player.playBuffer(rendered.samples, rendered.sampleRate);
}

void MainWindow::onKeyAuditionRequested(int midiNote) {
    if (m_playing || !m_settings.auditionOnClick) return;
    core::Note n;
    n.noteNum = midiNote;
    n.lyric = "a";
    n.lengthTicks = 240;
    const auto rendered = m_synth.renderNotePreview(n, m_project, m_vbCache, 200.0);
    m_player.playBuffer(rendered.samples, rendered.sampleRate);
}

void MainWindow::refreshPluginsMenu() {
    if (!m_pluginsMenu) return;
    m_pluginsMenu->clear();

    const QString appPlugins = QCoreApplication::applicationDirPath() + "/plugins";
    const QString userPlugins = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/plugins";
    std::error_code ec;
    std::filesystem::create_directories(userPlugins.toStdString(), ec);

    const auto plugins = core::discoverUtauPlugins({appPlugins.toStdString(), userPlugins.toStdString()});
    if (plugins.empty()) {
        QAction* emptyAct = m_pluginsMenu->addAction("(No plugins found in plugins/)");
        emptyAct->setEnabled(false);
    } else {
        for (const auto& plug : plugins) {
            m_pluginsMenu->addAction(QString::fromStdString(plug.name), this, [this, plug]() {
                runUtauPlugin(plug);
            });
        }
    }
    m_pluginsMenu->addSeparator();
    m_pluginsMenu->addAction("Open User Plugins Folder", this, [userPlugins]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(userPlugins));
    });
    m_pluginsMenu->addAction("Reload Plugins", this, &MainWindow::refreshPluginsMenu);
}

void MainWindow::runUtauPlugin(const core::UtauPluginInfo& plugin) {
    auto notes = m_pianoRoll->notes();
    if (notes.empty()) {
        statusBar()->showMessage("No notes for plugin.");
        return;
    }

    std::vector<size_t> order(notes.size());
    for (size_t i = 0; i < notes.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&notes](size_t a, size_t b) {
        return notes[a].startTick < notes[b].startTick;
    });

    std::vector<core::Note> sorted;
    sorted.reserve(notes.size());
    for (size_t idx : order) sorted.push_back(notes[idx]);

    std::vector<size_t> targetIndices;
    const auto& sel = m_pianoRoll->selectedNoteIds();
    if (!plugin.allNotes && !sel.empty()) {
        for (size_t i = 0; i < sorted.size(); ++i) {
            if (sel.count(sorted[i].id) > 0 || sorted[i].id == m_pianoRoll->selectedNoteId()) {
                targetIndices.push_back(i);
            }
        }
    }
    if (targetIndices.empty()) {
        for (size_t i = 0; i < sorted.size(); ++i) targetIndices.push_back(i);
    }

    const auto tmpFile = std::filesystem::temp_directory_path() / "utau_rt_plugin_tmp.ust";
    const auto cacheDir = std::filesystem::temp_directory_path() / "utau_rt_cache";
    std::error_code ec;
    std::filesystem::create_directories(cacheDir, ec);

    std::string err;
    if (!core::writePluginTempUst(tmpFile.string(), m_project, sorted, targetIndices,
                                  m_voicebank.rootDir, cacheDir.string(), plugin.ustVersion, &err)) {
        QMessageBox::warning(this, "Plugin Error", QString::fromStdString(err));
        return;
    }

    if (!core::executeUtauPlugin(plugin, tmpFile.string(), &err)) {
        QMessageBox::warning(this, "Plugin Execution Error", QString::fromStdString(err));
        return;
    }

    if (!core::applyPluginTempUst(tmpFile.string(), sorted, targetIndices, &err)) {
        QMessageBox::warning(this, "Plugin Output Error", QString::fromStdString(err));
        return;
    }

    m_pianoRoll->setNotes(std::move(sorted));
    onNotesChanged();
    statusBar()->showMessage(QString("Plugin '%1' applied.").arg(QString::fromStdString(plugin.name)));
}

void MainWindow::openPrefixMapDialog() {
    if (m_playing) onStop(); else stopRenderThread();
    if (showPrefixMapDialog(this, m_voicebank, m_vbCache)) {
        m_synth.clearCache();
        statusBar()->showMessage("Prefix map saved and applied.");
    }
}

} // namespace utau::ui
