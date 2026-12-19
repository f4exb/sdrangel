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

#ifndef INCLUDE_RTLSDRGAINMAP_H
#define INCLUDE_RTLSDRGAINMAP_H

#include <cmath>
#include <cstdlib>
#include "rtlsdrcalibration.h"
#include "rtlsdrvgain.h"

// R820T/R828D stage gain tables (dB, cumulative from index 0), from the tuner's measured
// step tables used by librtlsdr. Index 15 of the mixer is 0.8 dB below index 14 on the
// R820T, so the mixer maximum is index 14.
static const float kRtlSdrLnaGainDb[16] = {
    0.0f, 0.9f, 2.2f, 6.2f, 10.0f, 11.3f, 14.4f, 16.6f,
    19.2f, 22.3f, 24.9f, 26.3f, 28.2f, 28.7f, 32.2f, 33.5f
};
static const float kRtlSdrMixGainDb[16] = {
    0.0f, 0.5f, 1.5f, 2.5f, 4.4f, 5.3f, 6.3f, 8.8f,
    10.5f, 11.5f, 12.3f, 13.9f, 15.2f, 15.8f, 16.1f, 15.3f
};

// The main Gain slider runs the three gain stages in parallel, trying to give each stage the
// same dB gain at every position (water-filling when a stage reaches its maximum):
//   - LNA and MIX use the nearest calibrated gain index to the target stage gain;
//   - VGA (VAGC pin word) uses the calibrated inverse curve for the same dB target;
//   - with SAGC on, VGA is left to the SAGC loop and only the LNA/MIX pair is set from the
//     same equalisation schedule.
// Choosing each stage independently by nearest dB keeps the stage gains equal in the low and
// middle range; once the mixer reaches its maximum (~16-17 dB) the LNA and VGA continue
// together at the same target. The ladder has one position per dB of target stage gain.
struct RtlSdrGainStep
{
    int lna;
    int mix;
    int vgaWord;
    int lnaTenths;
    int mixTenths;
    int vgaTenths;
    int frontEndTenths;
};

static const int kRtlSdrAgcLadderSize = 35; // target stage gain 0..34 dB

static inline int rtlSdrNearestLnaIndex(float targetDb)
{
    int bestIdx = 0;
    float bestGain = rtlsdrLnaGainDb(0);
    float maxSeen = bestGain;
    float bestDiff = std::fabs(bestGain - targetDb);

    for (int i = 1; i < 16; i++) {
        const float g = rtlsdrLnaGainDb(i);
        if (g <= maxSeen + 1e-4f) continue; // skip non-increasing measured steps
        maxSeen = g;
        const float d = std::fabs(g - targetDb);
        if (d < bestDiff - 1e-4f) {
            bestDiff = d;
            bestIdx = i;
            bestGain = g;
        }
    }
    return bestIdx;
}

static inline int rtlSdrNearestMixIndex(float targetDb)
{
    int bestIdx = 0;
    float bestGain = rtlsdrMixGainDb(0);
    float maxSeen = bestGain;
    float bestDiff = std::fabs(bestGain - targetDb);

    for (int i = 1; i < 16; i++) {
        const float g = rtlsdrMixGainDb(i);
        if (g <= maxSeen + 1e-4f) continue; // skip non-increasing measured steps
        maxSeen = g;
        const float d = std::fabs(g - targetDb);
        if (d < bestDiff - 1e-4f) {
            bestDiff = d;
            bestIdx = i;
            bestGain = g;
        }
    }
    return bestIdx;
}

static inline RtlSdrGainStep rtlSdrAgcLadderEntry(int pos)
{
    pos = pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
    const float targetDb = (float) pos;

    RtlSdrGainStep step;
    step.lna = rtlSdrNearestLnaIndex(targetDb);
    step.mix = rtlSdrNearestMixIndex(targetDb);
    step.vgaWord = r82xxGainDbToIfAgcRaw(targetDb);

    const float lnaDb = rtlsdrLnaGainDb(step.lna);
    const float mixDb = rtlsdrMixGainDb(step.mix);
    const float vgaDb = r82xxIfAgcRawToGainDb(step.vgaWord);
    step.lnaTenths = (int) std::lround(lnaDb * 10.0f);
    step.mixTenths = (int) std::lround(mixDb * 10.0f);
    step.vgaTenths = (int) std::lround(vgaDb * 10.0f);
    step.frontEndTenths = step.lnaTenths + step.mixTenths;
    return step;
}

static inline int rtlSdrGainTenths(int lna, int mix)
{
    lna = lna < 0 ? 0 : (lna > 15 ? 15 : lna);
    mix = mix < 0 ? 0 : (mix > 15 ? 15 : mix);
    return (int) std::lround((rtlsdrLnaGainDb(lna) + rtlsdrMixGainDb(mix)) * 10.0f);
}

static inline int rtlSdrAgcLadderTargetTenths(int pos)
{
    pos = pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
    return pos * 10;
}

static inline int rtlSdrAgcLadderGainTenths(int pos)
{
    return rtlSdrAgcLadderTargetTenths(pos);
}

static inline int rtlSdrAgcLadderFrontEndTenths(int pos)
{
    return rtlSdrAgcLadderEntry(pos).frontEndTenths;
}

static inline int rtlSdrAgcLadderPosForGain(int gainTenths)
{
    const int targetDb = (int) std::lround((float) gainTenths / 10.0f);
    return targetDb < 0 ? 0 : (targetDb >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : targetDb);
}

static inline int rtlSdrAgcLadderPosForFrontEnd(int frontEndTenths)
{
    int pos = 0;
    int best = 1000000;
    for (int i = 0; i < kRtlSdrAgcLadderSize; i++) {
        const int d = std::abs(rtlSdrAgcLadderFrontEndTenths(i) - frontEndTenths);
        if (d < best) {
            best = d;
            pos = i;
        }
    }
    return pos;
}

// Composite stock/WebAPI gain (tenths of a dB of per-stage target gain) -> equalised
// ladder step.
static inline void rtlSdrGainToStages(int gainTenths, int *lnaIdx, int *mixIdx, int *vgaWord)
{
    const int pos = rtlSdrAgcLadderPosForGain(gainTenths);
    const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos);
    if (lnaIdx) *lnaIdx = step.lna;
    if (mixIdx) *mixIdx = step.mix;
    if (vgaWord) *vgaWord = step.vgaWord;
}

#endif // INCLUDE_RTLSDRGAINMAP_H
