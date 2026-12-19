// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/OtoEditorWidget.hpp"
#include "ui/Translator.hpp"

#include <QDoubleSpinBox>
#include <QEnterEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace utau::ui {

class OtoWaveformWidget : public QWidget {
    Q_OBJECT

public:
    explicit OtoWaveformWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(220);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }

    void setData(const core::OtoEntry& entry, std::shared_ptr<const core::WavData> wav) {
        m_entry = entry;
        m_wav = std::move(wav);
        m_zoom = 1.0;
        m_scrollRatio = 0.0;
        update();
    }

signals:
    void entryDragged(const core::OtoEntry& updated);
    void auditionRequested();

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(24, 28, 34));

        if (!m_wav || m_wav->samples.empty()) {
            p.setPen(QColor(160, 170, 182));
            p.drawText(rect(), Qt::AlignCenter, "Select an oto.ini entry with a valid WAV to inspect.");
            return;
        }

        const double totalMs = totalDurationMs();
        if (totalMs <= 0.0) return;

        const int offsetX = std::clamp(msToX(m_entry.offsetMs), 0, width());
        const int consonantX = std::clamp(msToX(m_entry.offsetMs + m_entry.consonantMs), offsetX, width());
        const int cutoffX = std::clamp(msToX(cutoffAbsMs(totalMs)), consonantX, width());

        p.fillRect(0, 0, offsetX, height(), QColor(80, 110, 150, 90));
        p.fillRect(offsetX, 0, consonantX - offsetX, height(), QColor(210, 90, 140, 75));
        p.fillRect(cutoffX, 0, width() - cutoffX, height(), QColor(80, 110, 150, 90));

        // Waveform rendered within visible [viewStartMs .. viewEndMs]
        const double viewStartMs = m_scrollRatio * totalMs;
        const double viewSpanMs = totalMs / m_zoom;
        const double sr = static_cast<double>(m_wav->sampleRate);
        const size_t totalSamples = m_wav->samples.size();
        const int midY = height() / 2;

        p.setPen(QColor(120, 210, 235));
        for (int x = 0; x < width(); ++x) {
            const double ms0 = viewStartMs + (static_cast<double>(x) / std::max(1, width())) * viewSpanMs;
            const double ms1 = viewStartMs + (static_cast<double>(x + 1) / std::max(1, width())) * viewSpanMs;
            const size_t s0 = std::min(totalSamples - 1, static_cast<size_t>(std::max(0.0, ms0 * sr / 1000.0)));
            const size_t s1 = std::min(totalSamples, std::max(s0 + 1, static_cast<size_t>(std::max(0.0, ms1 * sr / 1000.0))));
            float minV = 0.0f, maxV = 0.0f;
            for (size_t i = s0; i < s1; ++i) {
                minV = std::min(minV, m_wav->samples[i]);
                maxV = std::max(maxV, m_wav->samples[i]);
            }
            const int yTop = midY - static_cast<int>(maxV * (height() * 0.45));
            const int yBot = midY - static_cast<int>(minV * (height() * 0.45));
            p.drawLine(x, yTop, x, yBot);
        }

        const int preX = msToX(m_entry.offsetMs + m_entry.preutteranceMs);
        const int ovlX = msToX(m_entry.offsetMs + m_entry.overlapMs);

        auto drawMarkerLine = [&](int x, const QColor& col, const char* label, int labelY) {
            if (x < -2 || x > width() + 2) return;
            p.setPen(QPen(col, 2));
            p.drawLine(x, 0, x, height());
            p.setPen(col);
            p.drawText(x + 3, labelY, label);
        };

        drawMarkerLine(offsetX, QColor(110, 165, 230), "Off(Q)", 14);
        drawMarkerLine(consonantX, QColor(220, 120, 175), "Con(W)", 28);
        drawMarkerLine(ovlX, QColor(80, 220, 120), "Ovl(E)", 42);
        drawMarkerLine(preX, QColor(235, 80, 80), "Pre(R)", 56);
        drawMarkerLine(cutoffX, QColor(110, 165, 230), "Cut(T)", 70);

        if (m_hovering) {
            p.setPen(QPen(QColor(255, 255, 255, 130), 1, Qt::DashLine));
            p.drawLine(m_hoverX, 0, m_hoverX, height());

            const double hoverMs = std::clamp(xToMs(m_hoverX), 0.0, totalMs);
            const QString hud = T("%1 ms  |  Q:Offset  W:Consonant  E:Overlap  R:Preutterance  T:Cutoff  |  Space:Audition")
                                    .arg(hoverMs, 0, 'f', 1);
            p.fillRect(6, height() - 22, std::min(width() - 12, 590), 18, QColor(16, 20, 26, 200));
            p.setPen(QColor(230, 236, 244));
            p.drawText(10, height() - 9, hud);
        }
    }

    void enterEvent(QEnterEvent* /*event*/) override {
        m_hovering = true;
        setFocus(Qt::MouseFocusReason);
        update();
    }

    void leaveEvent(QEvent* /*event*/) override {
        m_hovering = false;
        update();
    }

    void mousePressEvent(QMouseEvent* event) override {
        setFocus(Qt::MouseFocusReason);
        if (event->button() != Qt::LeftButton || !m_wav || m_wav->samples.empty()) return;
        m_dragTarget = hitTestMarker(event->pos().x());
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        m_hoverX = event->pos().x();
        m_hovering = true;
        if (!m_wav || m_wav->samples.empty()) return;

        if (m_heldKey != 0) {
            applyMarkerAtMs(markerOfKey(m_heldKey), xToMs(m_hoverX));
            return;
        }
        if (m_dragTarget == Marker::None) {
            setCursor(hitTestMarker(m_hoverX) != Marker::None ? Qt::SizeHorCursor : Qt::CrossCursor);
            update();
            return;
        }

        applyMarkerAtMs(m_dragTarget, xToMs(m_hoverX));
    }

    void mouseReleaseEvent(QMouseEvent* /*event*/) override {
        m_dragTarget = Marker::None;
        setCursor(Qt::CrossCursor);
    }

    void wheelEvent(QWheelEvent* event) override {
        if (!m_wav || m_wav->samples.empty()) return;
        const int delta = event->angleDelta().y();
        if (delta == 0) return;

        if (event->modifiers() & Qt::ControlModifier) {
            const double anchorMs = xToMs(static_cast<int>(event->position().x()));
            const double factor = (delta > 0) ? 1.25 : (1.0 / 1.25);
            m_zoom = std::clamp(m_zoom * factor, 1.0, 24.0);
            const double totalMs = totalDurationMs();
            const double newSpan = totalMs / m_zoom;
            const double frac = event->position().x() / std::max(1.0, static_cast<double>(width()));
            const double newStart = std::clamp(anchorMs - frac * newSpan, 0.0, std::max(0.0, totalMs - newSpan));
            m_scrollRatio = (totalMs > 0.0) ? (newStart / totalMs) : 0.0;
        } else if (m_zoom > 1.0) {
            const double step = (delta > 0 ? -0.08 : 0.08) / m_zoom;
            const double maxScroll = 1.0 - (1.0 / m_zoom);
            m_scrollRatio = std::clamp(m_scrollRatio + step, 0.0, maxScroll);
        }
        update();
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (!m_hovering || !m_wav || m_wav->samples.empty()) {
            QWidget::keyPressEvent(event);
            return;
        }

        if (event->key() == Qt::Key_Space) {
            emit auditionRequested();
            return;
        }
        const Marker marker = markerOfKey(event->key());
        if (marker == Marker::None || event->modifiers() != Qt::NoModifier) {
            QWidget::keyPressEvent(event);
            return;
        }
        if (event->isAutoRepeat()) return;
        // The marker comes to the mouse, and goes with it while the key is held.
        m_heldKey = event->key();
        applyMarkerAtMs(marker, xToMs(m_hoverX));
    }

    void keyReleaseEvent(QKeyEvent* event) override {
        if (event->key() == m_heldKey && !event->isAutoRepeat()) m_heldKey = 0;
        QWidget::keyReleaseEvent(event);
    }

    void focusOutEvent(QFocusEvent* event) override {
        m_heldKey = 0; // the release would go to another widget
        QWidget::focusOutEvent(event);
    }

private:
    enum class Marker { None, Offset, Overlap, Preutterance, Consonant, Cutoff };

    static Marker markerOfKey(int key) {
        switch (key) {
        case Qt::Key_Q: return Marker::Offset;
        case Qt::Key_W: return Marker::Consonant;
        case Qt::Key_E: return Marker::Overlap;
        case Qt::Key_R: return Marker::Preutterance;
        case Qt::Key_T: return Marker::Cutoff;
        default: return Marker::None;
        }
    }

    void applyMarkerAtMs(Marker target, double rawMs) {
        const double totalMs = totalDurationMs();
        const double ms = std::clamp(rawMs, 0.0, totalMs);
        switch (target) {
        case Marker::Offset:
            m_entry.offsetMs = ms;
            break;
        case Marker::Consonant:
            m_entry.consonantMs = std::max(0.0, ms - m_entry.offsetMs);
            break;
        case Marker::Overlap:
            m_entry.overlapMs = ms - m_entry.offsetMs;
            break;
        case Marker::Preutterance:
            m_entry.preutteranceMs = std::max(0.0, ms - m_entry.offsetMs);
            break;
        case Marker::Cutoff:
            if (m_entry.cutoffMs < 0.0) {
                m_entry.cutoffMs = -std::max(1.0, ms - m_entry.offsetMs);
            } else {
                m_entry.cutoffMs = std::max(0.0, totalMs - ms);
            }
            break;
        case Marker::None:
            return;
        }
        update();
        emit entryDragged(m_entry);
    }

    double totalDurationMs() const {
        if (!m_wav || m_wav->sampleRate <= 0) return 0.0;
        return (static_cast<double>(m_wav->samples.size()) / m_wav->sampleRate) * 1000.0;
    }

    double cutoffAbsMs(double totalMs) const {
        if (m_entry.cutoffMs < 0.0) return m_entry.offsetMs - m_entry.cutoffMs;
        if (m_entry.cutoffMs > 0.0) return totalMs - m_entry.cutoffMs;
        return totalMs;
    }

    int msToX(double ms) const {
        const double totalMs = totalDurationMs();
        if (totalMs <= 0.0) return 0;
        const double viewStartMs = m_scrollRatio * totalMs;
        const double viewSpanMs = totalMs / m_zoom;
        return static_cast<int>(std::round(((ms - viewStartMs) / viewSpanMs) * width()));
    }

    double xToMs(int x) const {
        const double totalMs = totalDurationMs();
        if (width() <= 0 || totalMs <= 0.0) return 0.0;
        const double viewStartMs = m_scrollRatio * totalMs;
        const double viewSpanMs = totalMs / m_zoom;
        return viewStartMs + (static_cast<double>(x) / width()) * viewSpanMs;
    }

    Marker hitTestMarker(int x) const {
        const double totalMs = totalDurationMs();
        if (totalMs <= 0.0) return Marker::None;
        const std::pair<Marker, int> markers[] = {
            {Marker::Preutterance, msToX(m_entry.offsetMs + m_entry.preutteranceMs)},
            {Marker::Overlap, msToX(m_entry.offsetMs + m_entry.overlapMs)},
            {Marker::Consonant, msToX(m_entry.offsetMs + m_entry.consonantMs)},
            {Marker::Offset, msToX(m_entry.offsetMs)},
            {Marker::Cutoff, msToX(cutoffAbsMs(totalMs))}
        };
        for (const auto& [m, mx] : markers) {
            if (std::abs(x - mx) <= 6) return m;
        }
        return Marker::None;
    }

    core::OtoEntry m_entry;
    std::shared_ptr<const core::WavData> m_wav;
    Marker m_dragTarget = Marker::None;
    int m_heldKey = 0; ///< Q/W/E/R/T being held (0 = none)
    double m_zoom = 1.0;
    double m_scrollRatio = 0.0;
    bool m_hovering = false;
    int m_hoverX = 0;
};

OtoEditorWidget::OtoEditorWidget(QWidget* parent)
    : QWidget(parent) {
    auto* mainLayout = new QVBoxLayout(this);

    m_fileLabel = new QLabel(T("No entry selected (hover waveform and use Q/W/E/R/T or drag markers)"), this);
    mainLayout->addWidget(m_fileLabel);

    m_waveform = new OtoWaveformWidget(this);
    connect(m_waveform, &OtoWaveformWidget::entryDragged, this, [this](const core::OtoEntry& updated) {
        m_entry = updated;
        syncControls();
        emit entryChanged(m_entry);
    });
    connect(m_waveform, &OtoWaveformWidget::auditionRequested, this, [this]() {
        if (m_wav && !m_wav->samples.empty()) {
            emit auditionRequested(m_entry);
        }
    });
    mainLayout->addWidget(m_waveform, 1);

    auto* bottomRow = new QHBoxLayout();
    auto* form = new QFormLayout();

    m_aliasEdit = new QLineEdit(this);
    m_offsetSpin = new QDoubleSpinBox(this);
    m_consonantSpin = new QDoubleSpinBox(this);
    m_cutoffSpin = new QDoubleSpinBox(this);
    m_preutterSpin = new QDoubleSpinBox(this);
    m_overlapSpin = new QDoubleSpinBox(this);

    for (auto* sp : {m_offsetSpin, m_consonantSpin, m_cutoffSpin, m_preutterSpin, m_overlapSpin}) {
        sp->setRange(-20000.0, 20000.0);
        sp->setDecimals(2);
        sp->setSingleStep(5.0);
        sp->setSuffix(" ms");
        connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &OtoEditorWidget::onSpinEdited);
    }
    m_preutterSpin->setMinimum(0.0);
    connect(m_aliasEdit, &QLineEdit::editingFinished, this, &OtoEditorWidget::onSpinEdited);

    form->addRow(T("Alias:"), m_aliasEdit);
    form->addRow(T("Offset (Q - blue):"), m_offsetSpin);
    form->addRow(T("Consonant (W - pink):"), m_consonantSpin);
    form->addRow(T("Overlap (E - green):"), m_overlapSpin);
    form->addRow(T("Preutterance (R - red):"), m_preutterSpin);
    form->addRow(T("Cutoff (T - blue right):"), m_cutoffSpin);

    bottomRow->addLayout(form, 1);

    auto* btnCol = new QVBoxLayout();
    m_auditionBtn = new QPushButton(T("▶ Audition Slice (Space)"), this);
    m_auditionBtn->setEnabled(false);
    connect(m_auditionBtn, &QPushButton::clicked, [this]() {
        audition();
    });
    btnCol->addWidget(m_auditionBtn);

    m_saveBtn = new QPushButton(T("Save oto.ini"), this);
    m_saveBtn->setEnabled(false);
    connect(m_saveBtn, &QPushButton::clicked, [this]() {
        emit saveRequested();
    });
    btnCol->addWidget(m_saveBtn);
    btnCol->addStretch(1);

    bottomRow->addLayout(btnCol);

    mainLayout->addLayout(bottomRow);
}

void OtoEditorWidget::setEntry(const core::OtoEntry& entry, std::shared_ptr<const core::WavData> wav) {
    m_entry = entry;
    m_wav = std::move(wav);
    m_auditionBtn->setEnabled(m_wav != nullptr && !m_wav->samples.empty());
    m_saveBtn->setEnabled(true);
    m_fileLabel->setText(T("WAV: %1  |  Alias: %2  (hover waveform: Q=Offset, W=Consonant, E=Overlap, R=Preutterance, T=Cutoff, Ctrl+Scroll=Zoom)")
                             .arg(QString::fromStdString(m_entry.wavFile))
                             .arg(QString::fromStdString(m_entry.alias)));
    syncControls();
    m_waveform->setData(m_entry, m_wav);
}

void OtoEditorWidget::syncControls() {
    m_updating = true;
    m_aliasEdit->setText(QString::fromStdString(m_entry.alias));
    m_offsetSpin->setValue(m_entry.offsetMs);
    m_consonantSpin->setValue(m_entry.consonantMs);
    m_cutoffSpin->setValue(m_entry.cutoffMs);
    m_preutterSpin->setValue(m_entry.preutteranceMs);
    m_overlapSpin->setValue(m_entry.overlapMs);
    m_updating = false;
}

void OtoEditorWidget::onSpinEdited() {
    if (m_updating) return;
    m_entry.alias = m_aliasEdit->text().toStdString();
    m_entry.offsetMs = m_offsetSpin->value();
    m_entry.consonantMs = m_consonantSpin->value();
    m_entry.cutoffMs = m_cutoffSpin->value();
    m_entry.preutteranceMs = m_preutterSpin->value();
    m_entry.overlapMs = m_overlapSpin->value();
    m_waveform->setData(m_entry, m_wav);
    emit entryChanged(m_entry);
}

void OtoEditorWidget::audition() {
    if (m_auditionBtn->isEnabled()) emit auditionRequested(m_entry);
}

} // namespace utau::ui

#include "OtoEditorWidget.moc"
