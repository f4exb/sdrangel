// R820T IF VGA gain vs RTL2832U IF_AGC_MAN 14-bit signed control word.
//
// The R820T datasheet curve is in terms of the VAGC pin voltage, with no reliable mapping
// from the RTL2832U IF_AGC_MAN word to that voltage. Instead of assuming a 0..3.3 V linear
// mapping (which put the displayed gain several dB off and mis-modelled both ends), this table
// was measured directly on a Nooelec NESDR SMArt v5 (R820T, serial 09574439) on 2026-12-18 at
// 90.7, 94.7, 98.5 and 107.5 MHz using over-the-air FM carriers and the BFMDemod channel-power
// meter. LNA/MIX settings (15/14, 8/0, 4/0) were stitched through overlap regions so the full
// word range stayed clear of both clipping and the measurement floor; the four frequencies
// agree within about 0.6 dB over the valid range.
//
// The full signed 14-bit word range (-8192..8191) is supported: the measured response
// saturates at the bottom (about 0 dB from -8192 to -6500) and at the top (about 50 dB from
// 7000 to 8191). Absolute dB is anchored to the R820T datasheet's 0..50 dB VGA range (the
// measured curve also fits the digitised Figure 4-2 shape at 0.79 dB RMS with a corrected
// voltage mapping, which puts the top plateau at 50.0 dB). Interpolation is a monotone-clamped
// cubic Hermite spline in the raw word domain.
#ifndef INCLUDE_RTLSDRVGACURVE_H
#define INCLUDE_RTLSDRVGACURVE_H

#include <cmath>

// RTL2832U IF_AGC_MAN_VAL is a signed 14-bit value; every encodable word is allowed.
static const int kR82xxIfAgcRawMin = -8192;
static const int kR82xxIfAgcRawMax = 8191;
static const int kR82xxVgaPoints = 33;
static const int kR82xxVgaWord[kR82xxVgaPoints] = {
    -8192, -7500, -7000, -6500, -6000, -5500, -5000, -4500, -4000, -3500, -3000,
    -2500, -2000, -1500, -1000, -500, 0, 500, 1000, 1500, 2000, 2500, 3000, 3500,
    4000, 4500, 5000, 5500, 6000, 6500, 7000, 7500, 8191
};
static const float kR82xxVgaGainDb[kR82xxVgaPoints] = {
    0.00f, 0.00f, 0.00f, 0.00f, 0.15f, 0.34f, 1.03f, 2.17f, 4.36f, 6.48f, 8.46f,
    10.26f, 11.99f, 13.68f, 15.70f, 17.62f, 19.62f, 22.05f, 24.33f, 27.16f, 30.67f,
    34.72f, 37.94f, 40.67f, 42.87f, 44.94f, 46.49f, 48.00f, 49.13f, 49.78f, 50.00f,
    50.00f, 50.00f
};

static inline float r82xxClamp(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

// Clamp a signed 14-bit IF_AGC_MAN_VAL word to the 14-bit signed encoding range.
static inline int r82xxClampIfAgcRaw(int raw)
{
    return raw < kR82xxIfAgcRawMin ? kR82xxIfAgcRawMin
         : (raw > kR82xxIfAgcRawMax ? kR82xxIfAgcRawMax : raw);
}

// Raw IF_AGC_MAN word (may be fractional for inverse search) -> IF VGA gain (dB).
static inline float r82xxWordToGainDb(float word)
{
    if (word <= (float) kR82xxVgaWord[0]) return kR82xxVgaGainDb[0];
    if (word >= (float) kR82xxVgaWord[kR82xxVgaPoints - 1]) return kR82xxVgaGainDb[kR82xxVgaPoints - 1];

    int i = 0;
    while (i < kR82xxVgaPoints - 2 && word > (float) kR82xxVgaWord[i + 1]) i++;
    const float x0 = (float) kR82xxVgaWord[i];
    const float x1 = (float) kR82xxVgaWord[i + 1];
    const float h = x1 - x0;
    const float t = (word - x0) / h;
    const float y0 = kR82xxVgaGainDb[i];
    const float y1 = kR82xxVgaGainDb[i + 1];
    const float mPrev = (i > 0)
        ? (y1 - kR82xxVgaGainDb[i - 1]) / (x1 - (float) kR82xxVgaWord[i - 1])
        : (y1 - y0) / h;
    const float mNext = (i < kR82xxVgaPoints - 2)
        ? (kR82xxVgaGainDb[i + 2] - y0) / ((float) kR82xxVgaWord[i + 2] - x0)
        : (y1 - y0) / h;
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    float g = h00 * y0 + h10 * (mPrev * h) + h01 * y1 + h11 * (mNext * h);
    return r82xxClamp(g, y0, y1);
}

static inline float r82xxIfAgcRawToGainDb(int raw)
{
    raw = r82xxClampIfAgcRaw(raw);
    return r82xxWordToGainDb((float) raw);
}

// Inverse: desired IF VGA gain (dB) -> signed 14-bit IF_AGC_MAN_VAL code.
static inline int r82xxGainDbToIfAgcRaw(float gainDb)
{
    const float minGainDb = kR82xxVgaGainDb[0];
    const float maxGainDb = kR82xxVgaGainDb[kR82xxVgaPoints - 1];

    if (gainDb <= minGainDb) return kR82xxIfAgcRawMin;
    if (gainDb >= maxGainDb) return kR82xxIfAgcRawMax;

    float lo = (float) kR82xxVgaWord[0];
    float hi = (float) kR82xxVgaWord[kR82xxVgaPoints - 1];
    for (int it = 0; it < 24; it++) {
        const float mid = 0.5f * (lo + hi);
        if (r82xxWordToGainDb(mid) < gainDb) lo = mid;
        else hi = mid;
    }
    return r82xxClampIfAgcRaw((int) std::lround(0.5f * (lo + hi)));
}

#endif // INCLUDE_RTLSDRVGACURVE_H
