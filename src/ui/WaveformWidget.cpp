#include "ui/WaveformWidget.hpp"

#include <QPainter>
#include <QPaintEvent>
#include <QPolygonF>
#include <algorithm>

WaveformWidget::WaveformWidget(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void WaveformWidget::setWaveform(std::vector<float> signedPeaks, double totalSec) {
    m_peaks = std::move(signedPeaks);
    m_totalSec = std::max(0.0, totalSec);
    update();
}

void WaveformWidget::setTransitions(std::vector<double> onsetsSec, std::vector<Band> crossfades) {
    m_onsets = std::move(onsetsSec);
    m_bands = std::move(crossfades);
    update();
}

void WaveformWidget::setPlayheadSec(double sec) {
    m_playheadSec = sec;
    update();
}

void WaveformWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const int w = width();
    const int h = height();
    const double mid = h / 2.0;
    p.fillRect(rect(), QColor(24, 24, 28));

    if (m_totalSec <= 0.0 || w <= 0) {
        p.setPen(QColor(140, 140, 150));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("Nothing rendered yet"));
        return;
    }
    auto xOf = [&](double sec) { return sec / m_totalSec * w; };

    // Crossfade regions and note onsets
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 170, 60, 38));
    for (const auto& b : m_bands) {
        const double x0 = std::clamp(xOf(b.startSec), 0.0, double(w));
        const double x1 = std::clamp(xOf(b.endSec), 0.0, double(w));
        if (x1 > x0) p.drawRect(QRectF(x0, 0, x1 - x0, h));
    }
    p.setPen(QPen(QColor(255, 255, 255, 60), 1));
    for (double t : m_onsets) {
        const double x = xOf(t);
        if (x >= 0 && x <= w) p.drawLine(QPointF(x, 0), QPointF(x, h));
    }

    // Midline: the waveform is drawn on it, so the red line reads as cut in half
    p.setPen(QPen(QColor(255, 255, 255, 45), 1));
    p.drawLine(QPointF(0, mid), QPointF(w, mid));

    // The waveform as one red line
    if (!m_peaks.empty()) {
        const double half = (h / 2.0) - 3.0;
        QPolygonF line;
        line.reserve(static_cast<int>(m_peaks.size()));
        const double n = static_cast<double>(m_peaks.size() - 1);
        for (size_t i = 0; i < m_peaks.size(); ++i) {
            const double x = (m_peaks.size() == 1) ? 0.0 : i / n * (w - 1);
            const double y = mid - std::clamp(double(m_peaks[i]), -1.0, 1.0) * half;
            line.append(QPointF(x, y));
        }
        p.setPen(QPen(QColor(230, 40, 50), 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(line);
    }

    if (m_playheadSec >= 0.0 && m_playheadSec <= m_totalSec) {
        p.setPen(QPen(QColor(255, 255, 255, 200), 1));
        const double x = xOf(m_playheadSec);
        p.drawLine(QPointF(x, 0), QPointF(x, h));
    }
}
