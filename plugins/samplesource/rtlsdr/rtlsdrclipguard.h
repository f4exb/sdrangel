///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026                                                             //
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

// ADS-B clip guard. It ignores the RMS target (ADS-B pulse RMS is low even for strong
// aircraft) and regulates peak headroom instead:
//   - any ADC clipping (clipPct > 0), or a 20 ms step peak at or above -3 dBFS, drops the
//     gain by the profile backoff (2 dB); clipping is always acted on, even in the holdoff;
//   - otherwise the gain crawls slowly toward the level that puts the recent peak at
//     -9.0 dBFS: up at 20 dB per 15 s (~1.33 dB/s) when peaks are lower than that, held
//     when they are at or above it, with a short exponential settle near the target.
// The recent peak is the worst step peak seen with a slow release (~0.2 dB/s), so the
// backed-off headroom is remembered through short quiet gaps and the gain does not climb
// straight back into clipping/noise bursts (which caused the backoff/climb sawtooth).
// Selecting/restarting the profile starts from the current gain with no jump.
struct RtlSdrClipGuardParams
{
    int holdoffSteps = 8;                   // ~0.16 s at the 20 ms control period
    float peakDecayPerStepDb = 0.004f;      // ~0.2 dB/s at 20 ms control steps
    float peakGuardDb = -3.0f;              // peak limit (triggers backoff), 3 dB below full scale
    float targetPeakDb = -9.0f;             // headroom target for upward gain adjustment
    float maxRiseStepDb = 20.0f / 750.0f;   // 20 dB over 15 s at 20 ms steps (~1.33 dB/s)
    float riseGain = 0.2f;                  // fraction of remaining headroom per step near target
};

struct RtlSdrAdsbClipGuard
{
    int holdSteps = 0;                      // post-backoff holdoff before resuming upward crawl
    float peakSlowDb = -120.0f;             // worst recent step peak with slow release

    void reset()
    {
        holdSteps = 0;
        peakSlowDb = -120.0f;
    }

    template <typename TotalDbAtPct>
    float apply(float pct, float slopeDbPerPct, float clipPct, float peakDb,
                float dropDb, TotalDbAtPct totalDbAtPct,
                const RtlSdrClipGuardParams &params = RtlSdrClipGuardParams())
    {
        (void) totalDbAtPct;
        const float slope = std::max(slopeDbPerPct, 1.0e-4f);
        if (peakDb > peakSlowDb) {
            peakSlowDb = peakDb;
        } else {
            peakSlowDb = std::max(-120.0f, peakSlowDb - params.peakDecayPerStepDb);
        }
        const bool inHold = holdSteps > 0;
        if (inHold) {
            --holdSteps;
        }
        if (clipPct > 0.0f || (!inHold && peakDb >= params.peakGuardDb)) {
            holdSteps = params.holdoffSteps;
            // Estimate the peak after the backoff; the next step measures it for real.
            peakSlowDb = std::max(-120.0f, peakDb - dropDb);
            return std::max(0.0f, pct - dropDb / slope);
        }
        if (holdSteps > 0) {
            return pct;
        }
        const float headroomDb = params.targetPeakDb - peakSlowDb;
        if (headroomDb <= 0.0f) {
            return pct;
        }
        const float riseDb = std::min(params.maxRiseStepDb, headroomDb * params.riseGain);
        return std::min(100.0f, pct + riseDb / slope);
    }
};

#endif // INCLUDE_RTLSDRCLIPGUARD_H
