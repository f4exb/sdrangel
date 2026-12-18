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

// The R820T has two independent AGC loops: the LNA AGC moves only the LNA index and is the
// primary RF level control (datasheet section 4.4: input power increase attenuates internal
// LNA gain), while the MIX AGC moves only the mixer index to hold its downstream detector and
// compensates LNA gain changes. The manual Gain slider follows that stage order instead of
// librtlsdr's interleaved LNA/MIX tandem table:
//   - from minimum gain up: mixer climbs 0..14 with the LNA at 0 (low-gain tail), then the
//     LNA climbs 0..15 with the mixer held at maximum;
//   - from maximum gain down: the LNA is reduced across its range first (mixer at maximum),
//     then the mixer covers the remaining low-gain range.
// This keeps the mixer at high gain while the LNA is the principal gain-control stage, the
// behaviour measured from the LNA-only, MIX-only and joint AGC tests.
struct RtlSdrGainPair
{
    int lna;
    int mix;
};

static const RtlSdrGainPair kRtlSdrAgcLadder[30] = {
    { 0, 0 }, { 0, 1 }, { 0, 2 }, { 0, 3 }, { 0, 4 }, { 0, 5 },
    { 0, 6 }, { 0, 7 }, { 0, 8 }, { 0, 9 }, { 0, 10 }, { 0, 11 },
    { 0, 12 }, { 0, 13 }, { 0, 14 },
    { 1, 14 }, { 2, 14 }, { 3, 14 }, { 4, 14 }, { 5, 14 }, { 6, 14 },
    { 7, 14 }, { 8, 14 }, { 9, 14 }, { 10, 14 }, { 11, 14 }, { 12, 14 },
    { 13, 14 }, { 14, 14 }, { 15, 14 }
};

static const int kRtlSdrAgcLadderSize = (int) (sizeof(kRtlSdrAgcLadder) / sizeof(kRtlSdrAgcLadder[0]));

static inline int rtlSdrGainTenths(int lna, int mix)
{
    lna = lna < 0 ? 0 : (lna > 15 ? 15 : lna);
    mix = mix < 0 ? 0 : (mix > 15 ? 15 : mix);
    return (int) std::lround((rtlsdrLnaGainDb(lna) + rtlsdrMixGainDb(mix)) * 10.0f);
}

static inline int rtlSdrAgcLadderGainTenths(int pos)
{
    pos = pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
    return rtlSdrGainTenths(kRtlSdrAgcLadder[pos].lna, kRtlSdrAgcLadder[pos].mix);
}

static inline int rtlSdrAgcLadderPosForGain(int gainTenths)
{
    int pos = 0;
    int best = 1000000;
    for (int i = 0; i < kRtlSdrAgcLadderSize; i++) {
        const int d = std::abs(rtlSdrAgcLadderGainTenths(i) - gainTenths);
        if (d < best) {
            best = d;
            pos = i;
        }
    }
    return pos;
}

// Composite stock/WebAPI gain (tenths of a dB) -> R820T LNA/MIX manual indices on the
// AGC-parallel ladder (nearest ladder step).
static inline void rtlSdrGainToIndices(int gainTenths, int *lnaIdx, int *mixIdx)
{
    const int pos = rtlSdrAgcLadderPosForGain(gainTenths);
    *lnaIdx = kRtlSdrAgcLadder[pos].lna;
    *mixIdx = kRtlSdrAgcLadder[pos].mix;
}

#endif // INCLUDE_RTLSDRGAINMAP_H
