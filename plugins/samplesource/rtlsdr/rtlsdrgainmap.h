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
#include "rtlsdrgaincurve.h"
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

// The main Gain slider and SAGC use a linear-dB ladder in 0.01 dB steps: position 0..9960
// is 0.00..99.60 dB total gain. LNA index 0..15 and MIX index 0..14 are the nearest entries
// to the same percentage of each stage's own maximum gain, and the VGA pin word is
// linearized through the inverse reference spline to the exact dB remainder.
static const int kRtlSdrAgcLadderSize = 9961; // positions 0..9960, one step = 0.01 dB
static constexpr float kRtlSdrAgcLadderStepDb = 0.01f;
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

// Total gain span of the reference tables: LNA 33.5 dB + MIX 16.1 dB + VGA 50.0 dB.
static constexpr float kRtlSdrAgcMaxDb = 99.6f;
static constexpr float kRtlSdrAgcStepDb = kRtlSdrAgcMaxDb / 100.0f;

static constexpr float kRtlSdrLnaMaxDb = 33.5f;
static constexpr float kRtlSdrMixMaxDb = 16.1f;
static constexpr float kRtlSdrVgaMaxDb = 50.0f;

// Gain-distribution plans. The SAGC and manual ladder choose a total target gain in dB and
// then split it across the three R820T stages according to the selected plan. Every pure
// stage priority (all six permutations of LNA, MIX, VGA) is available, plus equal-percentage
// and equal-dB sharing. AUTO uses LNA-first for the ADS-B profile (weak-pulse sensitivity) and
// equal-percentage for everything else and for the manual gain control. The live sweep in
// CHARACTERISATION.md section 21 was traffic-noise limited and did not establish a better
// default.
typedef enum {
    RTL_SDR_GAIN_DIST_AUTO = 0,
    RTL_SDR_GAIN_DIST_EQUAL_PERCENT = 1,
    RTL_SDR_GAIN_DIST_EQUAL_DB = 2,
    RTL_SDR_GAIN_DIST_EQUAL_INDEX = 3,
    RTL_SDR_GAIN_DIST_CAP_75 = 4,
    RTL_SDR_GAIN_DIST_CAP_50 = 5,
    RTL_SDR_GAIN_DIST_CAP_25 = 6,
    RTL_SDR_GAIN_DIST_LNA_MIX_VGA = 7,
    RTL_SDR_GAIN_DIST_LNA_VGA_MIX = 8,
    RTL_SDR_GAIN_DIST_MIX_LNA_VGA = 9,
    RTL_SDR_GAIN_DIST_MIX_VGA_LNA = 10,
    RTL_SDR_GAIN_DIST_VGA_LNA_MIX = 11,
    RTL_SDR_GAIN_DIST_VGA_MIX_LNA = 12,
    RTL_SDR_GAIN_DIST_COUNT = 13
} RtlSdrGainDist;

static inline int rtlSdrEffectiveGainDist(int dist, bool adsbProfile)
{
    if (dist == RTL_SDR_GAIN_DIST_AUTO) {
        return adsbProfile ? RTL_SDR_GAIN_DIST_LNA_MIX_VGA : RTL_SDR_GAIN_DIST_EQUAL_PERCENT;
    }
    if (dist < RTL_SDR_GAIN_DIST_AUTO || dist >= RTL_SDR_GAIN_DIST_COUNT) {
        return RTL_SDR_GAIN_DIST_EQUAL_PERCENT;
    }
    return dist;
}

static inline int rtlSdrNearestLnaIndex(float targetDb, int preferLna = -1)
{
    int best = 0;
    float bestScore = 1.0e9f;
    for (int i = 0; i <= kRtlSdrGainMaxLnaIndex; i++) {
        float score = std::fabs(rtlsdrLnaGainDb(i) - targetDb);
        if (i == preferLna) score -= 0.15f;
        if (score < bestScore - 1.0e-5f) {
            bestScore = score;
            best = i;
        }
    }
    return best;
}

static inline int rtlSdrNearestMixIndex(float targetDb, int preferMix = -1)
{
    int best = 0;
    float bestScore = 1.0e9f;
    for (int i = 0; i <= kRtlSdrGainMaxMixIndex; i++) {
        float score = std::fabs(rtlsdrMixGainDb(i) - targetDb);
        if (i == preferMix) score -= 0.15f;
        if (score < bestScore - 1.0e-5f) {
            bestScore = score;
            best = i;
        }
    }
    return best;
}

static inline int rtlSdrFloorLnaIndex(float maxDb)
{
    int best = 0;
    for (int i = 0; i <= kRtlSdrGainMaxLnaIndex; i++) {
        if (rtlsdrLnaGainDb(i) <= maxDb + 1.0e-4f) best = i;
        else break;
    }
    return best;
}

static inline int rtlSdrFloorMixIndex(float maxDb)
{
    int best = 0;
    for (int i = 0; i <= kRtlSdrGainMaxMixIndex; i++) {
        if (rtlsdrMixGainDb(i) <= maxDb + 1.0e-4f) best = i;
        else break;
    }
    return best;
}

static inline RtlSdrGainStep rtlSdrGainStepForDb(float targetDb, int dist = RTL_SDR_GAIN_DIST_EQUAL_PERCENT,
                                                  int preferLna = -1, int preferMix = -1)
{
    targetDb = targetDb < 0.0f ? 0.0f : (targetDb > kRtlSdrAgcMaxDb ? kRtlSdrAgcMaxDb : targetDb);
    dist = rtlSdrEffectiveGainDist(dist, false);

    int bestL = 0;
    int bestM = 0;
    float lnaDb = 0.0f;
    float mixDb = 0.0f;
    float vgaDb = 0.0f;

    if (dist == RTL_SDR_GAIN_DIST_EQUAL_PERCENT) {
        const float pct = targetDb * 100.0f / kRtlSdrAgcMaxDb;
        bestL = rtlSdrNearestLnaIndex(pct * 0.01f * kRtlSdrLnaMaxDb, preferLna);
        bestM = rtlSdrNearestMixIndex(pct * 0.01f * kRtlSdrMixMaxDb, preferMix);
        lnaDb = rtlsdrLnaGainDb(bestL);
        mixDb = rtlsdrMixGainDb(bestM);
        vgaDb = targetDb - lnaDb - mixDb;
    } else if (dist == RTL_SDR_GAIN_DIST_EQUAL_DB) {
        // Equal dB share, with water-filling when a stage reaches its maximum.
        float alloc[3] = { 0.0f, 0.0f, 0.0f };
        const float cap[3] = { kRtlSdrLnaMaxDb, kRtlSdrMixMaxDb, kRtlSdrVgaMaxDb };
        bool open[3] = { true, true, true };
        float rem = targetDb;
        for (int iter = 0; iter < 3; iter++) {
            int n = (open[0] ? 1 : 0) + (open[1] ? 1 : 0) + (open[2] ? 1 : 0);
            if (n == 0) break;
            const float share = rem / (float) n;
            bool capped = false;
            for (int i = 0; i < 3; i++) {
                if (!open[i]) continue;
                const float room = cap[i] - alloc[i];
                if (room <= share + 1.0e-5f) {
                    alloc[i] = cap[i];
                    rem -= room;
                    open[i] = false;
                    capped = true;
                }
            }
            if (!capped) {
                for (int i = 0; i < 3; i++) {
                    if (open[i]) alloc[i] += share;
                }
                rem = 0.0f;
                break;
            }
        }
        bestL = rtlSdrNearestLnaIndex(alloc[0], preferLna);
        bestM = rtlSdrNearestMixIndex(alloc[1], preferMix);
        lnaDb = rtlsdrLnaGainDb(bestL);
        mixDb = rtlsdrMixGainDb(bestM);
        vgaDb = targetDb - lnaDb - mixDb;
    } else if (dist == RTL_SDR_GAIN_DIST_EQUAL_INDEX) {
        // Same fraction of each stage's discrete index range (LNA 0..15, MIX 0..14), with VGA
        // supplying the exact dB remainder.
        const float pct = targetDb / kRtlSdrAgcMaxDb;
        bestL = (int) std::lround(pct * kRtlSdrGainMaxLnaIndex);
        bestM = (int) std::lround(pct * kRtlSdrGainMaxMixIndex);
        bestL = bestL < 0 ? 0 : (bestL > kRtlSdrGainMaxLnaIndex ? kRtlSdrGainMaxLnaIndex : bestL);
        bestM = bestM < 0 ? 0 : (bestM > kRtlSdrGainMaxMixIndex ? kRtlSdrGainMaxMixIndex : bestM);
        lnaDb = rtlsdrLnaGainDb(bestL);
        mixDb = rtlsdrMixGainDb(bestM);
        vgaDb = targetDb - lnaDb - mixDb;
    } else if (dist == RTL_SDR_GAIN_DIST_CAP_75 || dist == RTL_SDR_GAIN_DIST_CAP_50
               || dist == RTL_SDR_GAIN_DIST_CAP_25) {
        // Balanced allocation with the LNA/MIX share capped at 75/50/25 % of their maximum.
        // VGA absorbs the remainder; above VGA's 50 dB range the front-end is allowed past
        // the cap so the full 99.6 dB range is still reachable.
        const float capFrac = dist == RTL_SDR_GAIN_DIST_CAP_75 ? 0.75f
                            : (dist == RTL_SDR_GAIN_DIST_CAP_50 ? 0.50f : 0.25f);
        const float pct = targetDb / kRtlSdrAgcMaxDb;
        const float feEqual = pct * (kRtlSdrLnaMaxDb + kRtlSdrMixMaxDb);
        const float feCapped = capFrac * (kRtlSdrLnaMaxDb + kRtlSdrMixMaxDb);
        const float feNeededForVga = targetDb > kRtlSdrVgaMaxDb ? targetDb - kRtlSdrVgaMaxDb : 0.0f;
        const float feTarget = std::fmax(std::fmin(feEqual, feCapped), feNeededForVga);
        const float feFrac = feTarget / (kRtlSdrLnaMaxDb + kRtlSdrMixMaxDb);
        bestL = rtlSdrNearestLnaIndex(feFrac * kRtlSdrLnaMaxDb, preferLna);
        bestM = rtlSdrNearestMixIndex(feFrac * kRtlSdrMixMaxDb, preferMix);
        lnaDb = rtlsdrLnaGainDb(bestL);
        mixDb = rtlsdrMixGainDb(bestM);
        vgaDb = targetDb - lnaDb - mixDb;
    } else {
        int order[3] = { 2, 1, 0 }; // VGA, MIX, LNA default
        switch (dist) {
        case RTL_SDR_GAIN_DIST_LNA_MIX_VGA: order[0] = 0; order[1] = 1; order[2] = 2; break;
        case RTL_SDR_GAIN_DIST_LNA_VGA_MIX: order[0] = 0; order[1] = 2; order[2] = 1; break;
        case RTL_SDR_GAIN_DIST_MIX_LNA_VGA: order[0] = 1; order[1] = 0; order[2] = 2; break;
        case RTL_SDR_GAIN_DIST_MIX_VGA_LNA: order[0] = 1; order[1] = 2; order[2] = 0; break;
        case RTL_SDR_GAIN_DIST_VGA_LNA_MIX: order[0] = 2; order[1] = 0; order[2] = 1; break;
        case RTL_SDR_GAIN_DIST_VGA_MIX_LNA: order[0] = 2; order[1] = 1; order[2] = 0; break;
        default: break;
        }
        float remaining = targetDb;
        for (int k = 0; k < 3; k++) {
            if (order[k] == 0) {
                const float take = remaining < kRtlSdrLnaMaxDb ? remaining : kRtlSdrLnaMaxDb;
                bestL = rtlSdrFloorLnaIndex(take);
                lnaDb = rtlsdrLnaGainDb(bestL);
                remaining -= lnaDb;
            } else if (order[k] == 1) {
                const float take = remaining < kRtlSdrMixMaxDb ? remaining : kRtlSdrMixMaxDb;
                bestM = rtlSdrFloorMixIndex(take);
                mixDb = rtlsdrMixGainDb(bestM);
                remaining -= mixDb;
            } else {
                const float take = remaining < kRtlSdrVgaMaxDb ? remaining : kRtlSdrVgaMaxDb;
                vgaDb = take;
                remaining -= take;
            }
        }
        if (remaining > 1.0e-4f && vgaDb < kRtlSdrVgaMaxDb) {
            const float room = kRtlSdrVgaMaxDb - vgaDb;
            const float add = remaining < room ? remaining : room;
            vgaDb += add;
        }
    }

    vgaDb = vgaDb < 0.0f ? 0.0f : (vgaDb > kRtlSdrVgaMaxDb ? kRtlSdrVgaMaxDb : vgaDb);
    RtlSdrGainStep step;
    step.lna = bestL;
    step.mix = bestM;
    step.vgaWord = r82xxGainDbToIfAgcRaw(vgaDb);
    const float actualVgaDb = r82xxIfAgcRawToGainDb(step.vgaWord);
    step.lnaTenths = (int) std::lround(lnaDb * 10.0f);
    step.mixTenths = (int) std::lround(mixDb * 10.0f);
    step.vgaTenths = (int) std::lround(actualVgaDb * 10.0f);
    step.frontEndTenths = step.lnaTenths + step.mixTenths;
    return step;
}

// Allocate only the stages SAGC actually owns while hardware AGC owns (locks) LNA and/or MIX.
// The locked stages keep their live hardware indices; the remaining owned stages follow the
// selected distribution plan across their own gain caps, with VGA absorbing the remainder.
// Without locks this is identical to rtlSdrGainStepForDb().
static inline RtlSdrGainStep rtlSdrGainStepForDbLocked(float targetDb, int dist,
                                                       bool lnaFixed, int fixedLnaIdx,
                                                       bool mixFixed, int fixedMixIdx,
                                                       int preferLna = -1, int preferMix = -1)
{
    if (!lnaFixed && !mixFixed) {
        return rtlSdrGainStepForDb(targetDb, dist, preferLna, preferMix);
    }

    fixedLnaIdx = fixedLnaIdx < 0 ? 0 : (fixedLnaIdx > 15 ? 15 : fixedLnaIdx);
    fixedMixIdx = fixedMixIdx < 0 ? 0 : (fixedMixIdx > 15 ? 15 : fixedMixIdx);
    targetDb = targetDb < 0.0f ? 0.0f : (targetDb > kRtlSdrAgcMaxDb ? kRtlSdrAgcMaxDb : targetDb);
    dist = rtlSdrEffectiveGainDist(dist, false);

    const float fixedLnaDb = lnaFixed ? rtlsdrLnaGainDb(fixedLnaIdx) : 0.0f;
    const float fixedMixDb = mixFixed ? rtlsdrMixGainDb(fixedMixIdx) : 0.0f;
    const float capL = lnaFixed ? 0.0f : kRtlSdrLnaMaxDb;
    const float capM = mixFixed ? 0.0f : kRtlSdrMixMaxDb;
    const float capV = kRtlSdrVgaMaxDb;
    const float totalCap = capL + capM + capV;
    const float fixedTotal = fixedLnaDb + fixedMixDb;
    const float remDb = targetDb > fixedTotal
            ? ((targetDb - fixedTotal) < totalCap ? (targetDb - fixedTotal) : totalCap) : 0.0f;

    int bestL = lnaFixed ? fixedLnaIdx : 0;
    int bestM = mixFixed ? fixedMixIdx : 0;
    float lnaDb = fixedLnaDb;
    float mixDb = fixedMixDb;

    if (dist == RTL_SDR_GAIN_DIST_EQUAL_PERCENT) {
        const float pct = totalCap > 0.0f ? remDb / totalCap : 0.0f;
        if (!lnaFixed) {
            bestL = rtlSdrNearestLnaIndex(pct * kRtlSdrLnaMaxDb, preferLna);
            lnaDb = rtlsdrLnaGainDb(bestL);
        }
        if (!mixFixed) {
            bestM = rtlSdrNearestMixIndex(pct * kRtlSdrMixMaxDb, preferMix);
            mixDb = rtlsdrMixGainDb(bestM);
        }
    } else if (dist == RTL_SDR_GAIN_DIST_EQUAL_DB) {
        float alloc[3] = { 0.0f, 0.0f, 0.0f };
        const float cap[3] = { capL, capM, capV };
        bool open[3] = { capL > 0.0f, capM > 0.0f, true };
        float rem = remDb;
        for (int iter = 0; iter < 3; iter++) {
            const int n = (open[0] ? 1 : 0) + (open[1] ? 1 : 0) + (open[2] ? 1 : 0);
            if (n == 0) break;
            const float share = rem / (float) n;
            bool capped = false;
            for (int i = 0; i < 3; i++) {
                if (!open[i]) continue;
                const float room = cap[i] - alloc[i];
                if (room <= share + 1.0e-5f) {
                    alloc[i] = cap[i];
                    rem -= room;
                    open[i] = false;
                    capped = true;
                }
            }
            if (!capped) {
                for (int i = 0; i < 3; i++) {
                    if (open[i]) alloc[i] += share;
                }
                break;
            }
        }
        if (!lnaFixed) {
            bestL = rtlSdrNearestLnaIndex(alloc[0], preferLna);
            lnaDb = rtlsdrLnaGainDb(bestL);
        }
        if (!mixFixed) {
            bestM = rtlSdrNearestMixIndex(alloc[1], preferMix);
            mixDb = rtlsdrMixGainDb(bestM);
        }
    } else if (dist == RTL_SDR_GAIN_DIST_EQUAL_INDEX) {
        const float frac = totalCap > 0.0f ? remDb / totalCap : 0.0f;
        if (!lnaFixed) {
            bestL = (int) std::lround(frac * kRtlSdrGainMaxLnaIndex);
            bestL = bestL < 0 ? 0 : (bestL > kRtlSdrGainMaxLnaIndex ? kRtlSdrGainMaxLnaIndex : bestL);
            lnaDb = rtlsdrLnaGainDb(bestL);
        }
        if (!mixFixed) {
            bestM = (int) std::lround(frac * kRtlSdrGainMaxMixIndex);
            bestM = bestM < 0 ? 0 : (bestM > kRtlSdrGainMaxMixIndex ? kRtlSdrGainMaxMixIndex : bestM);
            mixDb = rtlsdrMixGainDb(bestM);
        }
    } else if (dist == RTL_SDR_GAIN_DIST_CAP_75 || dist == RTL_SDR_GAIN_DIST_CAP_50
               || dist == RTL_SDR_GAIN_DIST_CAP_25) {
        const float capFrac = dist == RTL_SDR_GAIN_DIST_CAP_75 ? 0.75f
                            : (dist == RTL_SDR_GAIN_DIST_CAP_50 ? 0.50f : 0.25f);
        const float feCap = capL + capM;
        const float fracAll = totalCap > 0.0f ? remDb / totalCap : 0.0f;
        const float feEqual = fracAll * feCap;
        const float feCapped = capFrac * feCap;
        const float feNeededForVga = remDb > capV ? remDb - capV : 0.0f;
        const float feTarget = std::fmax(std::fmin(feEqual, feCapped), feNeededForVga);
        if (!lnaFixed && !mixFixed && feCap > 0.0f) {
            const float feFrac = feTarget / feCap;
            bestL = rtlSdrNearestLnaIndex(feFrac * kRtlSdrLnaMaxDb, preferLna);
            bestM = rtlSdrNearestMixIndex(feFrac * kRtlSdrMixMaxDb, preferMix);
            lnaDb = rtlsdrLnaGainDb(bestL);
            mixDb = rtlsdrMixGainDb(bestM);
        } else if (!lnaFixed) {
            bestL = rtlSdrNearestLnaIndex(std::fmin(feTarget, capL), preferLna);
            lnaDb = rtlsdrLnaGainDb(bestL);
        } else if (!mixFixed) {
            bestM = rtlSdrNearestMixIndex(std::fmin(feTarget, capM), preferMix);
            mixDb = rtlsdrMixGainDb(bestM);
        }
    } else {
        int order[3] = { 2, 1, 0 };
        switch (dist) {
        case RTL_SDR_GAIN_DIST_LNA_MIX_VGA: order[0] = 0; order[1] = 1; order[2] = 2; break;
        case RTL_SDR_GAIN_DIST_LNA_VGA_MIX: order[0] = 0; order[1] = 2; order[2] = 1; break;
        case RTL_SDR_GAIN_DIST_MIX_LNA_VGA: order[0] = 1; order[1] = 0; order[2] = 2; break;
        case RTL_SDR_GAIN_DIST_MIX_VGA_LNA: order[0] = 1; order[1] = 2; order[2] = 0; break;
        case RTL_SDR_GAIN_DIST_VGA_LNA_MIX: order[0] = 2; order[1] = 0; order[2] = 1; break;
        case RTL_SDR_GAIN_DIST_VGA_MIX_LNA: order[0] = 2; order[1] = 1; order[2] = 0; break;
        default: break;
        }
        float remaining = remDb;
        for (int k = 0; k < 3; k++) {
            if (order[k] == 0 && !lnaFixed) {
                const float take = remaining < capL ? remaining : capL;
                bestL = rtlSdrFloorLnaIndex(take);
                lnaDb = rtlsdrLnaGainDb(bestL);
                remaining -= lnaDb;
            } else if (order[k] == 1 && !mixFixed) {
                const float take = remaining < capM ? remaining : capM;
                bestM = rtlSdrFloorMixIndex(take);
                mixDb = rtlsdrMixGainDb(bestM);
                remaining -= mixDb;
            } else if (order[k] == 2) {
                const float take = remaining < capV ? remaining : capV;
                remaining -= take;
            }
        }
    }

    const float ownedLnaDb = lnaFixed ? 0.0f : lnaDb;
    const float ownedMixDb = mixFixed ? 0.0f : mixDb;
    float vgaDb = remDb - ownedLnaDb - ownedMixDb;
    vgaDb = vgaDb < 0.0f ? 0.0f : (vgaDb > capV ? capV : vgaDb);

    RtlSdrGainStep step;
    step.lna = lnaFixed ? fixedLnaIdx : bestL;
    step.mix = mixFixed ? fixedMixIdx : bestM;
    step.vgaWord = r82xxGainDbToIfAgcRaw(vgaDb);
    const float actualVgaDb = r82xxIfAgcRawToGainDb(step.vgaWord);
    step.lnaTenths = (int) std::lround((lnaFixed ? fixedLnaDb : lnaDb) * 10.0f);
    step.mixTenths = (int) std::lround((mixFixed ? fixedMixDb : mixDb) * 10.0f);
    step.vgaTenths = (int) std::lround(actualVgaDb * 10.0f);
    step.frontEndTenths = step.lnaTenths + step.mixTenths;
    return step;
}

static inline RtlSdrGainStep rtlSdrGainStepForPercentTenths(int percentTenths, int dist = RTL_SDR_GAIN_DIST_EQUAL_PERCENT)
{
    percentTenths = percentTenths < 0 ? 0 : (percentTenths > 1000 ? 1000 : percentTenths);
    return rtlSdrGainStepForDb((float) percentTenths * kRtlSdrAgcStepDb / 10.0f, dist);
}

static inline RtlSdrGainStep rtlSdrGainStepForPercentMilli(int percentMilli, int preferLna = -1, int preferMix = -1)
{
    percentMilli = percentMilli < 0 ? 0 : (percentMilli > 100000 ? 100000 : percentMilli);
    return rtlSdrGainStepForDb((float) percentMilli * kRtlSdrAgcStepDb / 1000.0f,
                               RTL_SDR_GAIN_DIST_EQUAL_PERCENT, preferLna, preferMix);
}

static inline float rtlSdrAgcLadderGainDb(float percent)
{
    percent = percent < 0.0f ? 0.0f : (percent > 100.0f ? 100.0f : percent);
    return percent * kRtlSdrAgcStepDb;
}

static inline RtlSdrGainStep rtlSdrAgcLadderEntry(int pos, int dist = RTL_SDR_GAIN_DIST_EQUAL_PERCENT)
{
    pos = pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
    return rtlSdrGainStepForDb((float) pos * kRtlSdrAgcLadderStepDb, dist);
}

// WebAPI gain remains a 0..496 (0.0..49.6 dB) stock-scale composite value mapped linearly to
// the full 0.00..99.60 dB (0.01 dB step) slider range.
static inline int rtlSdrGainTenths(int lna, int mix)
{
    lna = lna < 0 ? 0 : (lna > 15 ? 15 : lna);
    mix = mix < 0 ? 0 : (mix > 15 ? 15 : mix);
    return (int) std::lround((rtlsdrLnaGainDb(lna) + rtlsdrMixGainDb(mix)) * 10.0f);
}

static inline int rtlSdrAgcLadderGainTenths(int pos)
{
    pos = pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
    return (int) std::lround((float) pos * 496.0f / 9960.0f);
}

static inline int rtlSdrAgcLadderFrontEndTenths(int pos, int dist = RTL_SDR_GAIN_DIST_EQUAL_PERCENT)
{
    return rtlSdrAgcLadderEntry(pos, dist).frontEndTenths;
}

static inline int rtlSdrAgcLadderPosForGain(int gainTenths)
{
    int pos = (int) std::lround((float) gainTenths * 9960.0f / 496.0f);
    return pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
}

static inline int rtlSdrAgcLadderPosForStages(int lna, int mix, int vgaWord)
{
    lna = lna < 0 ? 0 : (lna > kRtlSdrGainMaxLnaIndex ? kRtlSdrGainMaxLnaIndex : lna);
    mix = mix < 0 ? 0 : (mix > kRtlSdrGainMaxMixIndex ? kRtlSdrGainMaxMixIndex : mix);
    vgaWord = vgaWord < kRtlSdrVgaRawMin ? kRtlSdrVgaRawMin
            : (vgaWord > kRtlSdrVgaRawMax ? kRtlSdrVgaRawMax : vgaWord);
    const float totalDb = rtlsdrLnaGainDb(lna) + rtlsdrMixGainDb(mix) + r82xxIfAgcRawToGainDb(vgaWord);
    int pos = (int) std::lround(totalDb / kRtlSdrAgcLadderStepDb);
    return pos < 0 ? 0 : (pos >= kRtlSdrAgcLadderSize ? kRtlSdrAgcLadderSize - 1 : pos);
}

// Composite stock/WebAPI gain (tenths of a dB on the 0..49.6 scale) -> tandem percentage
// ladder step.
static inline void rtlSdrGainToStages(int gainTenths, int *lnaIdx, int *mixIdx, int *vgaWord,
                                      int dist = RTL_SDR_GAIN_DIST_EQUAL_PERCENT)
{
    const int pos = rtlSdrAgcLadderPosForGain(gainTenths);
    const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos, dist);
    if (lnaIdx) *lnaIdx = step.lna;
    if (mixIdx) *mixIdx = step.mix;
    if (vgaWord) *vgaWord = step.vgaWord;
}

#endif // INCLUDE_RTLSDRGAINMAP_H
