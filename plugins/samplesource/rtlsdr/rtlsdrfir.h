///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026                                                             //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_RTLSDRFIR_H
#define INCLUDE_RTLSDRFIR_H

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <cmath>

// RTL2832U 32-tap symmetric baseband FIR (16 unique half-taps, outer to inner) at 28.8 MHz.
// Page 1 registers 0x1C..0x2F hold the first 8 half-taps as signed 8-bit values and the last
// 8 half-taps as signed 12-bit values packed into four 3-byte groups. The hardware mirrors the
// 16 values to form the 32-tap filter (h[n] == h[31-n]).
namespace RtlSdrFir {

constexpr int kTapCount = 16;
constexpr int kCoeffCount = 32;
constexpr double kSampleRateHz = 28800000.0;
constexpr double kPi = 3.14159265358979323846;
constexpr int kInvalidTap = -1000000;

// Default is librtlsdr's DAB/FM set; Wide flat trades some stopband at 2 MHz for a flatter
// passband to ~1.05 MHz and deeper rejection beyond 2.2 MHz (sum 2048, A <= 0.9 dB to 1.05 MHz).
static const int kDefaultTaps[kTapCount] = {
    -54, -36, -41, -40, -32, -14, 14, 53,
    101, 156, 215, 273, 327, 372, 404, 421
};
static const int kWideTaps[kTapCount] = {
    -26, -40, -52, -59, -58, -46, -21, 18,
    70, 134, 204, 276, 343, 400, 442, 463
};

inline int tapMin(int index)  { return index < 8 ? -128 : -2048; }
inline int tapMax(int index)  { return index < 8 ? 127 : 2047; }

inline bool tapsValid(const int taps[kTapCount])
{
    for (int i = 0; i < kTapCount; i++) {
        if (taps[i] < tapMin(i) || taps[i] > tapMax(i)) return false;
    }
    return true;
}

inline int sumHalf(const int taps[kTapCount])
{
    int sum = 0;
    for (int i = 0; i < kTapCount; i++) sum += taps[i];
    return sum;
}

inline QString formatTaps(const int taps[kTapCount])
{
    QStringList parts;
    for (int i = 0; i < kTapCount; i++) parts << QString::number(taps[i]);
    return parts.join(QLatin1Char(','));
}

inline bool parseTapsExact(const QString &text, int taps[kTapCount])
{
    QStringList parts = text.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    if (parts.size() != kTapCount) return false;
    for (int i = 0; i < kTapCount; i++) {
        bool ok = false;
        const int v = parts[i].toInt(&ok);
        if (!ok || v < tapMin(i) || v > tapMax(i)) return false;
        taps[i] = v;
    }
    return true;
}

// Parse a 16-value tap list and clamp each value to the range the chip can store. Returns
// false only when the list does not contain 16 integers.
inline bool parseTapsClamped(const QString &text, int taps[kTapCount], bool *clamped = nullptr)
{
    QStringList parts = text.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    if (parts.size() != kTapCount) return false;
    bool didClamp = false;
    for (int i = 0; i < kTapCount; i++) {
        bool ok = false;
        int v = parts[i].toInt(&ok);
        if (!ok) return false;
        const int bounded = qBound(tapMin(i), v, tapMax(i));
        if (bounded != v) didClamp = true;
        taps[i] = bounded;
    }
    if (clamped) *clamped = didClamp;
    return true;
}

// Magnitude response at freqHz for the 32-tap symmetric filter, in dB relative to 4096
// (the unity DC sum of the Wide flat profile). Frequencies above 14.4 MHz are symmetric.
inline double magnitudeDb(const int taps[kTapCount], double freqHz)
{
    double acc = 0.0;
    for (int i = 0; i < kTapCount; i++) {
        acc += 2.0 * (double) taps[i]
             * std::cos(2.0 * kPi * freqHz * (15.5 - (double) i) / kSampleRateHz);
    }
    const double mag = std::fabs(acc) / 4096.0;
    return 20.0 * std::log10(qMax(mag, 1e-9));
}

// First frequency from DC where the response falls dropDb below its DC value. Returns false
// when the response never drops that far up to Nyquist (14.4 MHz).
inline bool findCutoffDb(const int taps[kTapCount], double dropDb, double *freqHz)
{
    const double dcDb = magnitudeDb(taps, 0.0);
    const int steps = 2880; // 5 kHz resolution
    for (int i = 1; i <= steps; i++) {
        const double f = (double) i * (kSampleRateHz * 0.5) / (double) steps;
        if (magnitudeDb(taps, f) <= dcDb - dropDb) {
            if (freqHz) *freqHz = f;
            return true;
        }
    }
    return false;
}

enum LowpassWindow {
    WindowBlackman = 0,
    WindowHamming = 1,
    WindowHann = 2,
    WindowRectangular = 3
};

inline double windowValue(int window, int n, int count)
{
    const double phase = 2.0 * kPi * (double) n / (double) (count - 1);
    switch (window) {
    case WindowHamming: return 0.54 - 0.46 * std::cos(phase);
    case WindowHann: return 0.5 - 0.5 * std::cos(phase);
    case WindowRectangular: return 1.0;
    case WindowBlackman:
    default: return 0.42 - 0.5 * std::cos(phase) + 0.08 * std::cos(2.0 * phase);
    }
}

// Design a 32-tap symmetric low-pass with a windowed sinc, normalized to unity DC sum
// (full sum 4096, half sum 2048), rounded to integers and clamped to the chip ranges.
inline void designLowpass(double cutoffHz, int window, int taps[kTapCount], bool *clamped = nullptr)
{
    const double fc = qBound(50000.0, cutoffHz, kSampleRateHz * 0.45);
    const double x = 2.0 * fc / kSampleRateHz;
    double h[kCoeffCount];
    double sum = 0.0;
    for (int n = 0; n < kCoeffCount; n++) {
        const double m = (double) n - 15.5;
        const double arg = x * m;
        const double sinc = std::fabs(arg) < 1e-12 ? 1.0 : std::sin(kPi * arg) / (kPi * arg);
        h[n] = x * sinc * windowValue(window, n, kCoeffCount);
        sum += h[n];
    }
    const double scale = sum > 1e-12 ? 4096.0 / sum : 0.0;
    bool didClamp = false;
    for (int i = 0; i < kTapCount; i++) {
        const int v = (int) std::lround(h[i] * scale);
        const int bounded = qBound(tapMin(i), v, tapMax(i));
        if (bounded != v) didClamp = true;
        taps[i] = bounded;
    }
    if (clamped) *clamped = didClamp;
}

// Scale the current taps so the 16-tap sum is 2048 (full DC sum 4096, unity gain).
inline bool normalizeTaps(int taps[kTapCount], bool *clamped = nullptr)
{
    const int sum = sumHalf(taps);
    if (sum <= 0) return false;
    const double scale = 2048.0 / (double) sum;
    bool didClamp = false;
    for (int i = 0; i < kTapCount; i++) {
        const int v = (int) std::lround((double) taps[i] * scale);
        const int bounded = qBound(tapMin(i), v, tapMax(i));
        if (bounded != v) didClamp = true;
        taps[i] = bounded;
    }
    if (clamped) *clamped = didClamp;
    return true;
}

} // namespace RtlSdrFir

#endif // INCLUDE_RTLSDRFIR_H
