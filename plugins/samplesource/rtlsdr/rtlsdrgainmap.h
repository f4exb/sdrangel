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
// R820T, so the mixer useful range is indices 0..14.
static const float kRtlSdrLnaGainDb[16] = {
    0.0f, 0.9f, 2.2f, 6.2f, 10.0f, 11.3f, 14.4f, 16.6f,
    19.2f, 22.3f, 24.9f, 26.3f, 28.2f, 28.7f, 32.2f, 33.5f
};
static const float kRtlSdrMixGainDb[16] = {
    0.0f, 0.5f, 1.5f, 2.5f, 4.4f, 5.3f, 6.3f, 8.8f,
    10.5f, 11.5f, 12.3f, 13.9f, 15.2f, 15.8f, 16.1f, 15.3f
};

// The main Gain slider and SAGC use percentage-of-range tandem scaling, NOT equal dB:
//   - LNA index 0..15 scales linearly with the percentage;
//   - MIX index 0..14 scales linearly with the percentage;
//   - VGA pin word -8192..+8191 scales linearly with the percentage.
// At 50% all three controls sit at 50% of their own control range; at 100% all three reach
// their maximum control value (with the VGA top plateau at the end of its word range).
static const int kRtlSdrAgcLadderSize = 101; // slider 0..100 percent
static const int kRtlSdrGainMaxLnaIndex = 15;
static const int kRtlSdrGainMaxMixIndex = 14;
static const int kRtlSdrVgaRawMin = -8192;
static const int kRtlSdrVgaRawMax = 8191;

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

static inline RtlSdrGainStep rtlSdrGainStepForPercentTenths(int percentTenths)
{
    percentTenths = percentTenths < 0 ? 0 : (percentTenths > 1000 ? 1000 : percentTenths);
    const float fraction = (float) percentTenths / 1000.0f;

    RtlSdrGainStep step;
    step.lna = (int) std::lround(fraction * (float) kRtlSdrGainMaxLnaIndex);
    step.mix = (int) std::lround(fraction * (float) kRtlSdrGainMaxMixIndex);
    step.lna = step.lna < 0 ? 0 : (step.lna > kRtlSdrGainMaxLnaIndex ? kRtlSdrGainMaxLnaIndex : step.lna);
    step.mix = step.mix < 0 ? 0 : (step.mix > kRtlSdrGainMaxMixIndex ? kRtlSdrGainMaxMixIndex : step.mix);
    step.vgaWord = (int) std::lround((double) kRtlSdrVgaRawMin
                                     + (double) fraction * (double) (kRtlSdrVgaRawMax - kRtlSdrVgaRawMin));
    step.vgaWord = step.vgaWord < kRtlSdrVgaRawMin ? kRtlSdrVgaRawMin
                 : (step.vgaWord > kRtlSdrVgaRawMax ? kRtlSdrVgaRawMax : step.vgaWord);

    const float lnaDb = rtlsdrLnaGainDb(step.lna);
    const float mixDb = rtlsdrMixGainDb(step.mix);
    const float vgaDb = r82xxIfAgcRawToGainDb(step.vgaWord);
    step.lnaTenths = (int) std::lround(lnaDb * 10.0f);
    step.mixTenths = (int) std::lround(mixDb * 10.0f);
    step.vgaTenths = (int) std::lround(vgaDb * 10.0f);
    step.frontEndTenths = step.lnaTenths + step.mixTenths;
    return step;
}

static inline RtlSdrGainStep rtlSdrAgcLadderEntry(int pos)
{
    pos = pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
    return rtlSdrGainStepForPercentTenths(pos * 10);
}

// WebAPI gain remains a 0..496 (0.0..49.6 dB) stock-scale composite value mapped linearly to
// the 0..100% tandem slider position.
static inline int rtlSdrGainTenths(int lna, int mix)
{
    lna = lna < 0 ? 0 : (lna > 15 ? 15 : lna);
    mix = mix < 0 ? 0 : (mix > 15 ? 15 : mix);
    return (int) std::lround((rtlsdrLnaGainDb(lna) + rtlsdrMixGainDb(mix)) * 10.0f);
}

static inline int rtlSdrAgcLadderGainTenths(int pos)
{
    pos = pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
    return (int) std::lround((float) pos * 496.0f / 100.0f);
}

static inline int rtlSdrAgcLadderFrontEndTenths(int pos)
{
    return rtlSdrAgcLadderEntry(pos).frontEndTenths;
}

static inline int rtlSdrAgcLadderPosForGain(int gainTenths)
{
    int pos = (int) std::lround((float) gainTenths * 100.0f / 496.0f);
    return pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
}

static inline int rtlSdrAgcLadderPosForStages(int lna, int mix, int vgaWord)
{
    lna = lna < 0 ? 0 : (lna > kRtlSdrGainMaxLnaIndex ? kRtlSdrGainMaxLnaIndex : lna);
    mix = mix < 0 ? 0 : (mix > kRtlSdrGainMaxMixIndex ? kRtlSdrGainMaxMixIndex : mix);
    vgaWord = vgaWord < kRtlSdrVgaRawMin ? kRtlSdrVgaRawMin
            : (vgaWord > kRtlSdrVgaRawMax ? kRtlSdrVgaRawMax : vgaWord);
    const float fLna = (float) lna / (float) kRtlSdrGainMaxLnaIndex;
    const float fMix = (float) mix / (float) kRtlSdrGainMaxMixIndex;
    const float fVga = (float) (vgaWord - kRtlSdrVgaRawMin)
                     / (float) (kRtlSdrVgaRawMax - kRtlSdrVgaRawMin);
    int pos = (int) std::lround((fLna + fMix + fVga) * (100.0f / 3.0f));
    return pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
}

// Composite stock/WebAPI gain (tenths of a dB on the 0..49.6 scale) -> tandem percentage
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
