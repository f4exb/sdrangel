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

#ifndef INCLUDE_RTLSDRCLIPGUARD_H
#define INCLUDE_RTLSDRCLIPGUARD_H

#include <algorithm>

// ADS-B clip-guard state machine. ADS-B pulses have a low RMS for their peak, so an
// RMS-target loop cannot regulate them: it either rails trying to reach the target or
// backs off far more than needed. This guard instead holds maximum gain, backs off by a
// fixed dB amount only when the ADC clips or a peak gets near full scale, waits a holdoff
// for the gain write/measure path to settle, and slowly probes upward after a clean period.
struct RtlSdrAdsbClipGuard
{
    int holdSteps = 0;          // control steps left before another backoff is allowed
    int cleanSteps = 0;         // control steps since last clip/backoff
    int holdoffSteps = 25;      // ~0.5 s at the 20 ms control period
    int cleanStepsForProbe = 500; // ~10 s clean before a +0.5 dB probe
    float probeStepDb = 0.5f;
    float peakGuardDb = -1.0f;  // near-full-scale peak guard in dBFS

    void reset()
    {
        holdSteps = 0;
        cleanSteps = 0;
    }

    // Returns the new shared percentage. totalDbAtPct(p) is the calibrated sum of the three
    // tandem stage gains at percentage p, used to convert a dB drop into a percentage drop
    // (the VGA curve has flat plateaus, so a fixed percentage drop would not be a fixed dB drop).
    template <typename TotalDbAtPct>
    float apply(float pct, float slopeDbPerPct, float clipPct, float peakDb,
                float dropDb, TotalDbAtPct totalDbAtPct)
    {
        if (holdSteps > 0) {
            --holdSteps;
            return pct;
        }
        if (clipPct > 0.0f || peakDb >= peakGuardDb) {
            const float targetDb = totalDbAtPct(pct) - dropDb;
            float newPct = 0.0f;
            for (float p = pct - 0.1f; p >= 0.0f; p -= 0.1f) {
                if (totalDbAtPct(p) <= targetDb) {
                    newPct = p;
                    break;
                }
            }
            holdSteps = holdoffSteps;
            cleanSteps = 0;
            return newPct;
        }
        if (cleanSteps < 1000000) {
            ++cleanSteps;
        }
        if (cleanSteps >= cleanStepsForProbe) {
            cleanSteps = 0;
            return std::min(100.0f, pct + probeStepDb / std::max(0.05f, slopeDbPerPct));
        }
        return pct;
    }
};

#endif // INCLUDE_RTLSDRCLIPGUARD_H
