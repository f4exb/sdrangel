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
// aircraft) and regulates peak headroom:
//   - any ADC clipping (clipPct > 0), or a 20 ms step peak at or above the clip-band upper
//     edge (-2.0 dBFS), produces an immediate gain decrease calculated to put the peak at the
//     post-backoff point just below the edge (edge - profile backoff, -3.2 dBFS by default).
//     The decrease is proportional to the overload amount, not a fixed step. Samples still
//     in flight from before a previous gain write ("stale" samples) are counted too, but
//     their already-commanded decrease is subtracted from the measured excess so the same
//     overload cannot be subtracted twice (no overshoot); a larger peak still stacks an
//     immediate extra decrease. After the settle holdoff the samples are treated as fresh
//     and persistent clipping triggers another proportional decrease.
//   - otherwise the gain creeps upward at 0.006 dB per 20 ms step (~0.3 dB/s) as soon as the
//     recent peak falls below the -3.3 dBFS headroom target, held when at or above it, with a
//     short exponential settle near the target. The peak tracker releases at 0.021 dB per step
//     (1.05 dB/s): fast enough to follow pulsed ADS-B level changes, but slow enough to
//     but slow enough to remember pulsed ADS-B peaks across inter-pulse gaps so the loop
//     does not creep between pulses and hunt.
// Selecting/restarting the profile starts from the current gain with no jump.
struct RtlSdrClipGuardParams
{
    int holdoffSteps = 158;                 // ~3.16 s at the 20 ms control period (also after a manual gain reseed)
    float peakDecayPerStepDb = 0.021f;      // 1.05 dB/s: holds recent peak across pulse gaps, releases below target
    float peakGuardDb = -2.0f;              // peak limit (triggers backoff), 2 dB below full scale
    float targetPeakDb = -3.3f;             // headroom target for upward gain adjustment
    float maxRiseStepDb = 0.006f;           // 0.3 dB/s at 20 ms steps
    float riseGain = 0.5263157895f;         // fraction of remaining headroom per step near target
};

struct RtlSdrAdsbClipGuard
{
    // Samples already in flight when a gain decrease is written stay stale for roughly the
    // USB/control write latency (~100-150 ms). Credit for a commanded decrease is limited to
    // that window so continuing overload cannot be masked for the long upward-creep holdoff.
    static constexpr int kStaleSampleSteps = 10; // ~200 ms at the 20 ms control period
    int holdSteps = 0;                      // steps suppressing upward creep after a decrease
    int pendingDropSteps = 0;               // remaining steps of stale-sample credit
    float pendingDropDb = 0.0f;             // gain decrease already commanded for stale samples
    float peakSlowDb = -120.0f;             // recent step peak tracker

    void reset()
    {
        holdSteps = 0;
        pendingDropSteps = 0;
        pendingDropDb = 0.0f;
        peakSlowDb = -120.0f;
    }

    // After a manual gain reseed, account for any commanded decrease (so stale high-gain
    // samples are not subtracted twice) and give the new hardware word a settle window.
    void holdOff(int steps, float commandedDropDb = 0.0f)
    {
        holdSteps = std::max(0, steps);
        const bool hasDrop = (holdSteps > 0) && (commandedDropDb > 0.0f);
        pendingDropSteps = hasDrop ? kStaleSampleSteps : 0;
        pendingDropDb = hasDrop ? std::max(0.0f, commandedDropDb) : 0.0f;
        peakSlowDb = -120.0f;
    }

    template <typename TotalDbAtPct>
    float apply(float pct, float slopeDbPerPct, float clipPct, float peakDb,
                float dropDb, TotalDbAtPct totalDbAtPct,
                const RtlSdrClipGuardParams &params = RtlSdrClipGuardParams())
    {
        (void) totalDbAtPct;
        const float slope = std::max(slopeDbPerPct, 1.0e-4f);
        if (holdSteps > 0) {
            --holdSteps;
        }
        if (pendingDropSteps > 0) {
            --pendingDropSteps;
            if (pendingDropSteps == 0) {
                pendingDropDb = 0.0f; // samples are now treated as fresh at the current gain
            }
        } else {
            pendingDropDb = 0.0f;
        }
        const float guard = params.peakGuardDb;
        const bool overload = (clipPct > 0.0f) || (peakDb >= guard);
        if (overload) {
            // A clipped sample is at least full scale (0 dBFS). Compute the immediate
            // proportional decrease to the target point just below the clip-band edge, then
            // remove any decrease already commanded for samples still in flight.
            const float measuredPeakDb = (clipPct > 0.0f) ? std::max(peakDb, 0.0f) : peakDb;
            const float targetPostDropDb = guard - dropDb; // tuned ADS-B default: -3.2 dBFS
            const float effectivePeakDb = measuredPeakDb - pendingDropDb;
            const float decreaseDb = effectivePeakDb - targetPostDropDb;
            if (decreaseDb > 0.0f) {
                holdSteps = params.holdoffSteps;
                if (holdSteps > 0) {
                    pendingDropSteps = kStaleSampleSteps;
                    pendingDropDb += decreaseDb;
                    peakSlowDb = std::max(-120.0f, measuredPeakDb - pendingDropDb);
                } else {
                    // Zero holdoff: the next update is judged on fresh samples, so keep
                    // no pending-drop credit that could mask a continuing overload.
                    pendingDropSteps = 0;
                    pendingDropDb = 0.0f;
                    peakSlowDb = measuredPeakDb;
                }
                return std::max(0.0f, pct - decreaseDb / slope);
            }
            // The commanded decrease still covers samples in flight; if overload persists
            // after the short stale-sample window, the next update subtracts again.
            return pct;
        }
        if (holdSteps > 0) {
            return pct; // still settling after a decrease: do not creep upward yet
        }
        if (peakDb > peakSlowDb) {
            peakSlowDb = peakDb;
        } else {
            peakSlowDb = std::max(-120.0f, peakSlowDb - params.peakDecayPerStepDb);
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
