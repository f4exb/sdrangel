///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026                                                     //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// This program is distributed in the hope that it will be useful,               //
// but WITHOUT ANY WARRANTY; without even the implied warranty of                //
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the                  //
// GNU General Public License V3 for more details.                               //
//                                                                               //
// You should have received a copy of the GNU General Public License             //
// along with this program. If not, see <http://www.gnu.org/licenses/>.          //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_IQIMBALANCEGUARD_H
#define INCLUDE_IQIMBALANCEGUARD_H

#include <algorithm>
#include <cmath>
#include "dsptypes.h"
#include "util/movingaverage.h"

// Shared guarded IQ-imbalance estimator for the source and MIMO DSP engines.
//
// The phase and amplitude estimates are normalised ratios. When the input is
// empty/railed the moving averages can go to zero or the ratio can become
// unbounded, so the estimates are clamped to physical bounds and a neutral
// value is fed when an average vanishes (instead of holding a stale clamp
// extreme). Output is saturated to the FixReal range before the scaled cast:
// in 16-bit builds FixReal is qint16 and +1.0 * 32768 does not fit, so a bare
// cast of an out-of-range value wraps (and is undefined behaviour in C++).
namespace IqImbalanceGuard
{
    // Normal hardware IQ imbalance is only a few percent. These bounds stop the
    // ratio estimator running away on empty/railed/uncorrelated input while still
    // allowing large synthetic imbalances (phase correlation up to 0.5, amplitude
    // ratio 0.25..4). A neutral estimate is fed when an average vanishes so a
    // clamped extreme from a previous burst is not held across a signal gap.
    static constexpr float kPhaseLimit = 0.5f;   // max |<IQ>/<II>| correction
    static constexpr float kAmpMin = 0.25f;      // min Q/I amplitude correction
    static constexpr float kAmpMax = 4.0f;       // max Q/I amplitude correction
    static constexpr float kAverageFloor = 1.0e-12f;

    static inline FixReal toFixReal(float value)
    {
        constexpr double maxScaled = (double) ((1LL << (SDR_RX_SAMP_SZ - 1)) - 1);
        constexpr double minScaled = -(double) (1LL << (SDR_RX_SAMP_SZ - 1));
        double scaled = (double) value * SDR_RX_SCALED;

        if (scaled > maxScaled) {
            scaled = maxScaled;
        } else if (scaled < minScaled) {
            scaled = minScaled;
        }

        return (FixReal) scaled;
    }

    static inline void correctSample(
            int32_t rawReal, int32_t rawImag,
            int32_t betaReal, int32_t betaImag,
            MovingAverageUtil<float, double, 128>& avgII,
            MovingAverageUtil<float, double, 128>& avgIQ,
            MovingAverageUtil<double, double, 128>& avgPhi,
            MovingAverageUtil<float, double, 128>& avgII2,
            MovingAverageUtil<float, double, 128>& avgQQ2,
            MovingAverageUtil<double, double, 128>& avgAmp,
            FixReal& outReal, FixReal& outImag)
    {
        const float xi = (float) (rawReal - betaReal) / SDR_RX_SCALEF;
        const float xq = (float) (rawImag - betaImag) / SDR_RX_SCALEF;

        avgII(xi * xi);
        avgIQ(xi * xq);

        const float avgIIv = (float) avgII.asDouble();
        const float avgIQv = (float) avgIQ.asDouble();

        if (avgIIv > kAverageFloor) {
            const float phi = avgIQv / avgIIv;
            avgPhi((double) std::clamp(phi, -kPhaseLimit, kPhaseLimit));
        } else {
            avgPhi(0.0);
        }

        const float yq = xq - (float) avgPhi.asDouble() * xi;

        avgII2(xi * xi);
        avgQQ2(yq * yq);

        const float avgII2v = (float) avgII2.asDouble();
        const float avgQQ2v = (float) avgQQ2.asDouble();

        if (avgII2v > kAverageFloor && avgQQ2v > kAverageFloor) {
            const float amp = std::sqrt(avgII2v / avgQQ2v);
            avgAmp((double) std::clamp(amp, kAmpMin, kAmpMax));
        } else {
            avgAmp(1.0);
        }

        const float zq = (float) avgAmp.asDouble() * yq;

        outReal = toFixReal(xi);
        outImag = toFixReal(zq);
    }
}

#endif // INCLUDE_IQIMBALANCEGUARD_H
