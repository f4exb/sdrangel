// R820T gain model shared by the GUI and the AGC controller.
// Values are the tuner's measured step tables in dB (the same tables the stock driver uses).
#ifndef INCLUDE_RTLSDRGAIN_H
#define INCLUDE_RTLSDRGAIN_H

#include <cmath>

static const float kLnaGainDb[16] = {
    0.0f, 0.9f, 2.2f, 6.2f, 10.0f, 11.3f, 14.4f, 16.6f,
    19.2f, 22.3f, 24.9f, 26.3f, 28.2f, 28.7f, 32.2f, 33.5f
};

// Cumulative R820T driver slope table. The last mixer step is -0.8 dB, so index 15 really is
// 15.3 dB, below index 14's 16.1 dB.
static const float kMixGainDb[16] = {
    0.0f, 0.5f, 1.5f, 2.5f, 4.4f, 5.3f, 6.3f, 8.8f,
    10.5f, 11.5f, 12.3f, 13.9f, 15.2f, 15.8f, 16.1f, 15.3f
};

// R820T manual IF VGA register codes (R0C[3:0]).
static const float kVgaGainDb[16] = {
    -4.7f, -2.1f, 0.5f, 3.5f, 7.7f, 11.2f, 13.6f, 14.9f,
    16.3f, 19.5f, 23.1f, 26.5f, 30.0f, 33.7f, 37.2f, 40.8f
};

static const int kLnaGainSteps[16] = { 0, 9, 13, 40, 38, 13, 31, 22, 26, 31, 26, 14, 19, 5, 35, 13 };
static const int kMixGainSteps[16] = { 0, 5, 10, 10, 19, 9, 10, 25, 17, 10, 8, 16, 13, 6, 3, -8 };

// Composite Gain slider ladder: the stock driver's 29 gain steps in tenths of dB, each mapped
// to an (LNA index, MIX index) pair with the VGA fixed at code 8 (16.3 dB).
static const int kCompositeGainTenths[29] = {
    0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229,
    254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496
};

static inline void r82xxCompositeToIndices(int gainTenths, int *lnaIdx, int *mixIdx)
{
    int total = 0, li = 0, mi = 0;
    for (int i = 0; i < 15; i++) {
        if (total >= gainTenths) break;
        total += kLnaGainSteps[++li];
        if (total >= gainTenths) break;
        total += kMixGainSteps[++mi];
    }
    *lnaIdx = li;
    *mixIdx = mi;
}

static inline float r82xxAnalogGainDb(int lna, int mix, int vga)
{
    lna = lna < 0 ? 0 : (lna > 15 ? 15 : lna);
    mix = mix < 0 ? 0 : (mix > 15 ? 15 : mix);
    vga = vga < 0 ? 0 : (vga > 15 ? 15 : vga);
    return kLnaGainDb[lna] + kMixGainDb[mix] + kVgaGainDb[vga];
}

#endif // INCLUDE_RTLSDRGAIN_H
