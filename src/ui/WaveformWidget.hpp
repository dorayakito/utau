#pragma once

#include <QWidget>
#include <vector>

/// Footer strip: the rendered mix as a single red line on the horizontal midline, with
/// note onsets and crossfade regions marked, and a playhead.
class WaveformWidget : public QWidget {
    Q_OBJECT
public:
    struct Band {
        double startSec = 0.0;
        double endSec = 0.0;
    };

    explicit WaveformWidget(QWidget* parent = nullptr);

    /// `signedPeaks`: one value per column in [-1, 1], keeping the sign of the loudest sample.
    void setWaveform(std::vector<float> signedPeaks, double totalSec);
    void setTransitions(std::vector<double> onsetsSec, std::vector<Band> crossfades);
    /// Negative hides the playhead.
    void setPlayheadSec(double sec);

    QSize minimumSizeHint() const override { return {200, 56}; }
    QSize sizeHint() const override { return {900, 64}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<float> m_peaks;
    double m_totalSec = 0.0;
    std::vector<double> m_onsets;
    std::vector<Band> m_bands;
    double m_playheadSec = -1.0;
};
