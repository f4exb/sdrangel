// R820T IF VGA gain vs AGC control voltage, digitised from datasheet Figure 4-2
// (R820T_datasheet, section 4.4, page 21). 31 equally spaced points, VAGC 0.0..3.0 V.
// RTL2832U IF_AGC_MAN_VAL is mapped to VAGC as a 14-bit signed code over 0..3.3 V:
// V = 3.3 * (code + 8192) / 16384.
// Cubic Hermite spline interpolation (finite-difference tangents) gives smooth, accurate
// voltage-to-gain and inverse gain-to-code conversion for the VGA pin path.
#ifndef INCLUDE_RTLSDRVGACURVE_H
#define INCLUDE_RTLSDRVGACURVE_H

#include <cmath>

// Highest useful IF_AGC_MAN word: the VAGC curve reaches its 49.2 dB ceiling at 2.9 V
// (RTL2832U 14-bit signed word over 0..3.3 V: lround(2.9/3.3 * 16384) - 8192 = 6206).
// Words above this drive the VAGC pin past the curve's flat top and produce no more VGA gain;
// this is also the maximum output of r82xxGainDbToIfAgcRaw() and the SAGC loop.
static const int kR82xxIfAgcRawMax = 6206;
static const int kR82xxVagcPoints = 31;
static const float kR82xxVagcV[kR82xxVagcPoints] = {
    0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f,
    1.0f, 1.1f, 1.2f, 1.3f, 1.4f, 1.5f, 1.6f, 1.7f, 1.8f, 1.9f,
    2.0f, 2.1f, 2.2f, 2.3f, 2.4f, 2.5f, 2.6f, 2.7f, 2.8f, 2.9f, 3.0f
};
static const float kR82xxVagcGainDb[kR82xxVagcPoints] = {
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.7f, 2.9f, 3.3f, 6.2f,
    8.1f, 10.1f, 12.2f, 14.7f, 17.2f, 19.6f, 21.9f, 24.2f, 27.1f, 30.8f,
    34.5f, 37.6f, 40.1f, 42.2f, 44.2f, 45.9f, 47.3f, 48.4f, 49.0f, 49.2f, 49.2f
};

static inline float r82xxClamp(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

// Datasheet VAGC voltage (V) -> IF VGA gain (dB).
static inline float r82xxVagcToGainDb(float v)
{
    if (v <= kR82xxVagcV[0]) return kR82xxVagcGainDb[0];
    if (v >= kR82xxVagcV[kR82xxVagcPoints - 1]) return kR82xxVagcGainDb[kR82xxVagcPoints - 1];
    int i = 0;
    while (i < kR82xxVagcPoints - 2 && v > kR82xxVagcV[i + 1]) i++;
    const float h = kR82xxVagcV[i + 1] - kR82xxVagcV[i];
    const float t = (v - kR82xxVagcV[i]) / h;
    const float y0 = kR82xxVagcGainDb[i];
    const float y1 = kR82xxVagcGainDb[i + 1];
    const float mPrev = (i > 0)
        ? (kR82xxVagcGainDb[i + 1] - kR82xxVagcGainDb[i - 1]) / (2.0f * h)
        : (y1 - y0) / h;
    const float mNext = (i < kR82xxVagcPoints - 2)
        ? (kR82xxVagcGainDb[i + 2] - kR82xxVagcGainDb[i]) / (2.0f * h)
        : (y1 - y0) / h;
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    float g = h00 * y0 + h10 * (mPrev * h) + h01 * y1 + h11 * (mNext * h);
    const float lo = y0 < y1 ? y0 : y1;
    const float hi = y0 > y1 ? y0 : y1;
    return r82xxClamp(g, lo, hi);
}

static inline float r82xxIfAgcRawToVoltage(int raw)
{
    if (raw < -8192) raw = -8192;
    if (raw > 8191) raw = 8191;
    return 3.3f * (float) (raw + 8192) / 16384.0f;
}

static inline float r82xxIfAgcRawToGainDb(int raw)
{
    return r82xxVagcToGainDb(r82xxIfAgcRawToVoltage(raw));
}

// Inverse: desired IF VGA gain (dB) -> signed 14-bit IF_AGC_MAN_VAL code.
static inline int r82xxGainDbToIfAgcRaw(float gainDb)
{
    if (gainDb <= kR82xxVagcGainDb[0]) return -8192;
    if (gainDb >= kR82xxVagcGainDb[kR82xxVagcPoints - 1]) {
        // Saturated region: pick 2.9 V, where the curve reaches 49.2 dB.
        return kR82xxIfAgcRawMax;
    }
    float lo = 0.0f;
    float hi = 3.0f;
    for (int it = 0; it < 24; it++) {
        const float mid = 0.5f * (lo + hi);
        if (r82xxVagcToGainDb(mid) < gainDb) lo = mid;
        else hi = mid;
    }
    int raw = (int) std::lround(0.5f * (lo + hi) / 3.3f * 16384.0f) - 8192;
    if (raw < -8192) raw = -8192;
    if (raw > 8191) raw = 8191;
    return raw;
}

#endif // INCLUDE_RTLSDRVGACURVE_H
