#include "rtlsdrgaincurve.h"
#include "rtlsdrvgain.h"
#include "rtlsdrgainmap.h"

#include <algorithm>
#include <cmath>

namespace {

float clampf(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

// PCHIP (Fritsch-Carlson) monotone cubic Hermite interpolation over the built-in VGA table.
// Guaranteed non-decreasing for non-decreasing data and preserves flat plateaus, so the
// inverse used by SAGC cannot jump between overshoot branches.
float wordToGain(float word)
{
    static_assert(kR82xxVgaPoints >= 3, "PCHIP interpolation needs at least three VGA points");
    const int *w = kR82xxVgaWord;
    const float *g = kR82xxVgaGainDb;
    const int n = kR82xxVgaPoints;
    if (word <= (float) w[0]) return g[0];
    if (word >= (float) w[n - 1]) return g[n - 1];
    int i = 0;
    while (i < n - 2 && word > (float) w[i + 1]) i++;
    const float x0 = (float) w[i];
    const float x1 = (float) w[i + 1];
    const float h = x1 - x0;
    const float t = (word - x0) / h;
    const float y0 = g[i];
    const float y1 = g[i + 1];

    auto slopeAt = [&](int idx) -> float {
        if (idx <= 0) {
            const float h0 = (float) (w[1] - w[0]);
            const float h1 = (float) (w[2] - w[1]);
            const float d0 = (g[1] - g[0]) / h0;
            const float d1 = (g[2] - g[1]) / h1;
            float m = ((2.0f * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
            if (m * d0 <= 0.0f) m = 0.0f;
            else if (d0 * d1 <= 0.0f && std::fabs(m) > 3.0f * std::fabs(d0)) m = 3.0f * d0;
            return m;
        }
        if (idx >= n - 1) {
            const float h0 = (float) (w[n - 1] - w[n - 2]);
            const float h1 = (float) (w[n - 2] - w[n - 3]);
            const float d0 = (g[n - 1] - g[n - 2]) / h0;
            const float d1 = (g[n - 2] - g[n - 3]) / h1;
            float m = ((2.0f * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
            if (m * d0 <= 0.0f) m = 0.0f;
            else if (d0 * d1 <= 0.0f && std::fabs(m) > 3.0f * std::fabs(d0)) m = 3.0f * d0;
            return m;
        }
        const float hPrev = (float) (w[idx] - w[idx - 1]);
        const float hNext = (float) (w[idx + 1] - w[idx]);
        const float dPrev = (g[idx] - g[idx - 1]) / hPrev;
        const float dNext = (g[idx + 1] - g[idx]) / hNext;
        if (dPrev * dNext <= 0.0f) return 0.0f;
        const float w1 = 2.0f * hNext + hPrev;
        const float w2 = hNext + 2.0f * hPrev;
        return (w1 + w2) / (w1 / dPrev + w2 / dNext);
    };

    const float m0 = slopeAt(i);
    const float m1 = slopeAt(i + 1);
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    const float gain = h00 * y0 + h10 * (m0 * h) + h01 * y1 + h11 * (m1 * h);
    return clampf(gain, y0, y1);
}

} // namespace

float r82xxIfAgcRawToGainDb(int raw)
{
    raw = r82xxClampIfAgcRaw(raw);
    return wordToGain((float) raw);
}

int r82xxGainDbToIfAgcRaw(float gainDb)
{
    const int n = kR82xxVgaPoints;
    if (!std::isfinite(gainDb) || gainDb <= kR82xxVgaGainDb[0]) return kR82xxIfAgcRawMin;
    if (gainDb >= kR82xxVgaGainDb[n - 1]) return kR82xxIfAgcRawMax;
    float lo = (float) kR82xxVgaWord[0];
    float hi = (float) kR82xxVgaWord[n - 1];
    for (int it = 0; it < 24; it++) {
        const float mid = 0.5f * (lo + hi);
        if (wordToGain(mid) < gainDb) lo = mid;
        else hi = mid;
    }
    return r82xxClampIfAgcRaw((int) std::lround(0.5f * (lo + hi)));
}

float rtlsdrLnaGainDb(int index)
{
    index = std::max(0, std::min(15, index));
    return kRtlSdrLnaGainDb[index];
}

float rtlsdrMixGainDb(int index)
{
    index = std::max(0, std::min(15, index));
    return kRtlSdrMixGainDb[index];
}
