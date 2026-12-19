// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.hpp"
#include "ui/Translator.hpp"
#include "ui/PianoRollWidget.hpp"

#include <QAction>
#include <QColorDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace utau::ui {

namespace {

class LayerListWidget final : public QListWidget {
public:
    using QListWidget::QListWidget;
    std::function<void()> onOrderChanged;
    std::function<void(int row)> onSwatchClicked; ///< Left click on an item's color square

protected:
    void mousePressEvent(QMouseEvent* event) override {
        // The color square opens the picker directly instead of selecting or dragging the row.
        if (event->button() == Qt::LeftButton && onSwatchClicked) {
            if (QListWidgetItem* it = itemAt(event->pos())) {
                const QRect r = visualItemRect(it);
                const int swatchEdge = r.left() + std::max(iconSize().width(), 12) + 10;
                if (event->pos().x() <= swatchEdge) {
                    onSwatchClicked(row(it));
                    event->accept();
                    return;
                }
            }
        }
        QListWidget::mousePressEvent(event);
    }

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
    if (panPct == 0) return T("Pan: Center");
    if (panPct < 0) return T("Pan: L%1").arg(-panPct);
    return T("Pan: R%1").arg(panPct);
}

} // namespace

void MainWindow::onLayerContextMenu(const QPoint& pos) {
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
    auto* volLabel = new QLabel(T("Volume: %1%").arg(initVol), volWidget);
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
        volLabel->setText(T("Volume: %1%").arg(v));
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
    auto* opLabel = new QLabel(T("Opacity: %1%").arg(initOp), opWidget);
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
        opLabel->setText(T("Opacity: %1%").arg(v));
        item->setIcon(makeLayerSwatchIcon(tr.color, tr.opacity));
        if (idx == m_project.activeTrackIndex) {
            m_pianoRoll->setActiveTrackAppearance(QColor(QString::fromStdString(tr.color)), tr.opacity);
        } else {
            updateGhostTracks();
        }
        setDirty(true);
    });

    QAction* colorAct = menu.addAction(T("Choose Color..."));
    connect(colorAct, &QAction::triggered, this, [this, idx]() { chooseLayerColor(idx); });

    menu.addSeparator();
    QAction* resetMixAct = menu.addAction(T("Reset Volume & Pan"));
    connect(resetMixAct, &QAction::triggered, this, [this, idx]() {
        if (static_cast<size_t>(idx) >= m_project.tracks.size()) return;
        m_project.tracks[static_cast<size_t>(idx)].volume = 1.0;
        m_project.tracks[static_cast<size_t>(idx)].pan = 0.0;
        setDirty(true);
    });

    menu.exec(m_layersList->viewport()->mapToGlobal(pos));
    pushUndoSnapshot();
}

bool MainWindow::chooseLayerColor(int idx) {
    if (idx < 0 || static_cast<size_t>(idx) >= m_project.tracks.size()) return false;
    auto& tr = m_project.tracks[static_cast<size_t>(idx)];
    const QColor cur(QString::fromStdString(tr.color));
    const QColor chosen = QColorDialog::getColor(cur.isValid() ? cur : QColor(0, 165, 225),
                                                 this, T("Choose Layer Color"));
    if (!chosen.isValid() || chosen == cur) return false;
    tr.color = chosen.name(QColor::HexRgb).toStdString();
    refreshLayersList();
    if (idx == m_project.activeTrackIndex) {
        m_pianoRoll->setActiveTrackAppearance(chosen, tr.opacity);
    } else {
        updateGhostTracks();
    }
    setDirty(true);
    return true;
}

void MainWindow::onLayerDoubleClicked(QListWidgetItem* item) {
    if (!item) return;
    const int idx = m_layersList->row(item);
    if (idx < 0 || static_cast<size_t>(idx) >= m_project.tracks.size()) return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, T("Rename Layer"), T("Layer Name:"),
                                               QLineEdit::Normal,
                                               QString::fromStdString(m_project.tracks[static_cast<size_t>(idx)].name), &ok);
    if (ok && !name.trimmed().isEmpty()) {
        m_project.tracks[static_cast<size_t>(idx)].name = name.trimmed().toStdString();
        refreshLayersList();
        pushUndoSnapshot();
    }
}

QGroupBox* MainWindow::createLayersPanel(QWidget* parent) {
    // Arrangement Layers (Multitrack)
    auto* layersGroup = new QGroupBox(T("Layers (Multitrack)"), parent);
    auto* layersLayout = new QVBoxLayout(layersGroup);
    layersLayout->setContentsMargins(4, 4, 4, 4);
    layersLayout->setSpacing(3);

    auto* layerBtns = new QHBoxLayout();
    layerBtns->setSpacing(2);
    auto* addLayerBtn = new QPushButton("+", layersGroup);
    addLayerBtn->setFixedWidth(26);
    addLayerBtn->setToolTip(T("Add Arrangement Layer"));
    auto* delLayerBtn = new QPushButton("-", layersGroup);
    delLayerBtn->setFixedWidth(26);
    delLayerBtn->setToolTip(T("Delete Active Layer"));
    auto* muteLayerBtn = new QPushButton(T("M"), layersGroup);
    muteLayerBtn->setFixedWidth(26);
    muteLayerBtn->setToolTip(T("Toggle Mute"));
    auto* soloLayerBtn = new QPushButton(T("S"), layersGroup);
    soloLayerBtn->setFixedWidth(26);
    soloLayerBtn->setToolTip(T("Toggle Solo"));
    auto* ghostLayerBtn = new QPushButton(T("Ghost"), layersGroup);
    ghostLayerBtn->setToolTip(T("Toggle Ghost Visibility in Background"));

    layerBtns->addWidget(addLayerBtn);
    layerBtns->addWidget(delLayerBtn);
    layerBtns->addWidget(muteLayerBtn);
    layerBtns->addWidget(soloLayerBtn);
    layerBtns->addWidget(ghostLayerBtn, 1);
    layersLayout->addLayout(layerBtns);

    auto* layerList = new LayerListWidget(layersGroup);
    layerList->setDragEnabled(true);
    layerList->setAcceptDrops(true);
    layerList->setDropIndicatorShown(true);
    layerList->setDragDropMode(QAbstractItemView::InternalMove);
    layerList->setDefaultDropAction(Qt::MoveAction);
    layerList->setContextMenuPolicy(Qt::CustomContextMenu);
    layerList->onSwatchClicked = [this](int row) {
        if (chooseLayerColor(row)) pushUndoSnapshot();
    };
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
    connect(m_layersList, &QListWidget::customContextMenuRequested, this, [this](const QPoint& p) {
        onLayerContextMenu(p);
    });
    connect(m_layersList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        onLayerDoubleClicked(item);
    });
    layersLayout->addWidget(m_layersList, 1); // fills its side panel tab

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

    return layersGroup;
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
    refreshCrossfades();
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

} // namespace utau::ui
