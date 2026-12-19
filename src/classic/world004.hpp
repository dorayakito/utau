// SPDX-License-Identifier: GPL-3.0-only
// Modified in 2026 for UTAU-RT: in-memory port, see NOTICE.md.
// Analysis shared by the two engines that descend from WORLD 0.0.4 (M. Morise, 2010-2011).
// Ported from world4utau (Ameya) and macres (titinko, from tn_fnds). GPL-3.0; see LICENSE.
#pragma once

#include "world/fft.h"

#include <span>
#include <utility>
#include <vector>

namespace utau::classic {

inline constexpr double kPi = 3.1415926535897932384;

/// Real <-> half-complex FFT pair of a fixed size (inverse is not normalized, as in FFTW).
class RealFft {
public:
    explicit RealFft(int n);
    ~RealFft();
    RealFft(const RealFft&) = delete;
    RealFft& operator=(const RealFft&) = delete;

    int size() const { return m_n; }
    void forward() { fft_execute(m_forward); } ///< time -> spec
    void inverse() { fft_execute(m_inverse); } ///< spec -> time

    std::vector<double> time;                  ///< n samples
    std::vector<std::pair<double, double>> spec; ///< n/2 + 1 bins (re, im)

private:
    int m_n;
    fft_plan m_forward;
    fft_plan m_inverse;
};

/// What each engine changed in the common analysis.
struct AnalysisVariant {
    bool macres = false;
    double floorF0 = 71.0;    ///< At or below this a frame counts as unvoiced
    double defaultF0 = 150.0; ///< Pulse rate of the unvoiced parts
};

inline constexpr AnalysisVariant kW4uVariant{false, 71.0, 150.0};
inline constexpr AnalysisVariant kMacresVariant{true, 90.0, 500.0};

int analysisFftLength(int fs, double floorF0);
int frameCount(int fs, size_t samples, double framePeriodMs);

/// DIO, as shipped with each engine. 0 = unvoiced.
std::vector<double> estimateDio(std::span<const float> x, int fs, double framePeriodMs,
                                const AnalysisVariant& variant);

/// Pulse times (seconds, ascending) laid over the recording, aligned to a peak of each section.
std::vector<double> pulseTimes(std::span<const float> x, int fs, double framePeriodMs,
                               const std::vector<double>& f0, const AnalysisVariant& variant);

/// Average F0 weighted towards steady passages. 0 when nothing is voiced.
double averageF0(const std::vector<double>& f0);

/// Index of the pulse closest to `seconds` (the first one on a tie), or -1 without pulses.
int nearestPulse(const std::vector<double>& pulses, double seconds);

} // namespace utau::classic
