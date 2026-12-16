///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Vasyl Samoilov                                             //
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

#include <algorithm>
#include <cmath>

#include "fmsubcarrier.h"

// All filters have 80 dB of stop band attenuation. The channel filters pass the subcarrier up to
// its deviation plus 3 kHz. The transmit filter stops from the deviation plus 5 kHz. The receive
// filter stops from the deviation plus 4 kHz below 75 kHz, where RDS is near, and plus 5 kHz above.
static const double filterAttenuation = 80.0;
static const double txPassGuard = 3000.0;
static const double txStopGuard = 5000.0;
static const double rxPassGuard = 3000.0;
static const double rxStopGuard = 4000.0;
static const double rxStopGuardHigh = 5000.0;
static const double audioStop = 1.3;            //!< The audio low-pass filter stops from 1.3 times its bandwidth
static const double emphasisPole = 20000.0;     //!< Upper corner of the pre-emphasis (Hz)
static const double rxLevel = 0.5;              //!< Received audio level at the rated deviation (-6 dBFS)
static const double intermediateRate = 64000.0; //!< Lowest sample rate after the first receive stage
static const double rdsHalfBandwidth = 2400.0;  //!< RDS occupies 57 kHz plus and minus 2.4 kHz
static const int phaseSteps = 64;

FMSubcarrierSettings::FMSubcarrierSettings()
{
    resetToDefaults(67000.0f);
}

void FMSubcarrierSettings::resetToDefaults(float frequency)
{
    m_enabled = false;
    m_frequency = frequency;
    // Above 75 kHz 5 kHz of deviation keeps the subcarrier below 99 kHz
    m_deviation = frequency > 75000.0f ? 5000.0f : 6000.0f;
    m_injection = 10.0f;
    m_audioBandwidth = 5000.0f;
    m_emphasis = 0.0f;
}

void FMSubcarrierSettings::bound()
{
    m_frequency = std::clamp(m_frequency, 20000.0f, 99000.0f);
    m_deviation = std::clamp(m_deviation, 1000.0f, 15000.0f);
    m_injection = std::clamp(m_injection, 0.5f, 30.0f);
    m_audioBandwidth = std::clamp(m_audioBandwidth, 1000.0f, 10000.0f);
    m_emphasis = std::clamp(m_emphasis, 0.0f, 300.0f);
}

bool FMSubcarrierSettings::overlapsRDS() const
{
    return std::fabs(m_frequency - 57000.0f) < m_deviation + txPassGuard + rdsHalfBandwidth;
}

float FMSubcarrierSettings::extent() const
{
    return m_frequency + m_deviation + txStopGuard;
}

// Modified Bessel function of the first kind, order 0, for the Kaiser window
static double besselI0(double x)
{
    double sum = 1.0;
    double term = 1.0;

    for (int k = 1; k < 60; k++)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;

        if (term < sum * 1e-15) {
            break;
        }
    }

    return sum;
}

// Kaiser windowed low-pass filter with an odd number of taps. It passes up to pass Hz and
// attenuates from stop Hz at the sample rate fs.
static std::vector<Real> kaiserLowPass(double fs, double pass, double stop, double attenuation)
{
    double beta = attenuation > 50.0 ? 0.1102 * (attenuation - 8.7) : 0.5842 * std::pow(attenuation - 21.0, 0.4) + 0.07886 * (attenuation - 21.0);
    int n = (int) std::ceil((attenuation - 8.0) / (2.285 * 2.0 * M_PI * (stop - pass) / fs));
    n |= 1;
    double fc = 0.5 * (pass + stop) / fs;
    double center = 0.5 * (n - 1);
    std::vector<Real> taps(n);

    for (int i = 0; i < n; i++)
    {
        double t = i - center;
        double r = t / center;
        double sinc = (t == 0.0) ? 2.0 * fc : std::sin(2.0 * M_PI * fc * t) / (M_PI * t);
        taps[i] = sinc * besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / besselI0(beta);
    }

    return taps;
}

// The audio low-pass filter, kept below half the audio sample rate
static std::vector<Real> audioLowPass(double fs, double bandwidth)
{
    double stop = std::min(bandwidth * audioStop, 0.49 * fs);
    double pass = std::min(bandwidth, 0.9 * stop);
    return kaiserLowPass(fs, pass, stop, filterAttenuation);
}

// Runs a symmetric filter with an odd number of taps. The history holds every sample twice so
// that the last n samples are always contiguous.
static Real firRun(const std::vector<Real>& taps, std::vector<Real>& history, unsigned int& pos, Real x)
{
    const unsigned int n = taps.size();
    history[pos] = x;
    history[pos + n] = x;
    pos = (pos + 1) % n;
    const Real *h = &history[pos];
    const unsigned int half = n / 2;
    Real acc = taps[half] * h[half];

    for (unsigned int i = 0; i < half; i++) {
        acc += taps[i] * (h[i] + h[n - 1 - i]);
    }

    return acc;
}

// First order emphasis filter by the bilinear transform, with a gain of 1 at 0 Hz.
// The pre-emphasis rises from the corner set by the time constant and flattens again at
// emphasisPole; the de-emphasis falls from the corner set by the time constant.
static bool emphasisInit(double fs, double tauUs, bool pre, double& b0, double& b1, double& a1)
{
    double tau = tauUs * 1e-6;

    if (tau <= 0.0) {
        return false;
    }

    double k = 2.0 * fs;
    double nb0, nb1, a0, na1;

    if (pre)
    {
        double pole = std::min(emphasisPole, 0.4 * fs);
        double tauPole = 1.0 / (2.0 * M_PI * pole);
        nb0 = 1.0 + tau * k;
        nb1 = 1.0 - tau * k;
        a0 = 1.0 + tauPole * k;
        na1 = 1.0 - tauPole * k;
    }
    else
    {
        nb0 = 1.0;
        nb1 = 1.0;
        a0 = 1.0 + tau * k;
        na1 = 1.0 - tau * k;
    }

    b0 = nb0 / a0;
    b1 = nb1 / a0;
    a1 = na1 / a0;
    return true;
}

bool FMSubcarrierRx::init(int multiplexRate, int audioRate, const FMSubcarrierSettings& settings)
{
    m_settings = settings;
    m_ready = false;
    const double fs = multiplexRate;
    const double fa = audioRate;
    double pass = settings.m_deviation + rxPassGuard;
    double stopEdge = settings.m_deviation + (settings.m_frequency > 75000.0f ? rxStopGuardHigh : rxStopGuard);

    if ((fs <= 0) || (fa <= 0) || (fa > fs) || (settings.m_deviation <= 0.0f) || (settings.m_audioBandwidth <= 0.0f)
        || (settings.m_frequency + stopEdge >= fs / 2.0) || (stopEdge >= fa / 2.0)) {
        return false;
    }

    // The first stage decimates by an integer factor to the intermediate rate, but not below the
    // audio rate, and only removes what would alias onto the channel. The second stage is the
    // channel filter and decimates to the audio rate.
    int decimation = std::max(1, (int) std::floor(fs / std::max(intermediateRate, fa)));
    double fi = fs / decimation;
    m_stage1.createKaiser(phaseSteps, fs, pass, fi - stopEdge, filterAttenuation);
    m_step1 = (Real) decimation;
    m_distance1 = m_step1;
    m_stage2.createKaiser(phaseSteps, fi, pass, stopEdge, filterAttenuation);
    m_step2 = (Real) (fi / fa);
    m_distance2 = m_step2;

    m_ncoRe = 1.0;
    m_ncoIm = 0.0;
    m_rotRe = std::cos(2.0 * M_PI * settings.m_frequency / fs);
    m_rotIm = std::sin(2.0 * M_PI * settings.m_frequency / fs);
    m_ncoCount = 0;
    m_last = Complex(1.0f, 0.0f);
    m_k = fa / (2.0 * M_PI * settings.m_deviation);
    m_emphasis = emphasisInit(fa, settings.m_emphasis, false, m_eb0, m_eb1, m_ea1);
    m_ex1 = 0.0;
    m_ey1 = 0.0;
    m_audioTaps = audioLowPass(fa, settings.m_audioBandwidth);
    m_audioHistory.assign(2 * m_audioTaps.size(), 0.0f);
    m_audioPos = 0;

    m_sum = 0.0;
    m_sum2 = 0.0;
    m_magnitude = 0.0;
    m_count = -audioRate / 10; // The first 100 ms are not measured while the filters fill
    m_measureLength = audioRate;
    m_offsetHz = 0.0;
    m_deviationRmsHz = 0.0;
    m_injection = 0.0;
    m_ready = true;
    return true;
}

bool FMSubcarrierRx::process(Real multiplex, Real *audio)
{
    if (!m_ready) {
        return false;
    }

    // Shift the subcarrier to 0 Hz. Only one of the two mixing products is kept, hence the factor 2.
    Complex z((Real) (2.0 * multiplex * m_ncoRe), (Real) (-2.0 * multiplex * m_ncoIm));
    double a = m_ncoRe * m_rotRe - m_ncoIm * m_rotIm;
    double b = m_ncoRe * m_rotIm + m_ncoIm * m_rotRe;

    if ((++m_ncoCount & 1023) == 0) // Keep the oscillator amplitude at 1
    {
        double g = 1.5 - 0.5 * (a * a + b * b);
        a *= g;
        b *= g;
    }

    m_ncoRe = a;
    m_ncoIm = b;
    Complex c1;

    if (!m_stage1.decimate(&m_distance1, z, &c1)) {
        return false;
    }

    m_distance1 += m_step1;
    Complex c2;

    if (!m_stage2.decimate(&m_distance2, c1, &c2)) {
        return false;
    }

    m_distance2 += m_step2;

    // FM discriminator, in units of the rated deviation
    Complex p = c2 * std::conj(m_last);
    m_last = c2;
    double d = std::atan2(p.imag(), p.real()) * m_k;
    double power = std::norm(c2);

    if (m_count >= 0)
    {
        m_sum += d;
        m_sum2 += d * d;
        m_magnitude += std::sqrt(power);
    }

    if (++m_count >= m_measureLength)
    {
        double mean = m_sum / m_count;
        double variance = m_sum2 / m_count - mean * mean;
        m_offsetHz = mean * m_settings.m_deviation;
        m_deviationRmsHz = std::sqrt(std::max(variance, 0.0)) * m_settings.m_deviation;
        m_injection = 100.0 * m_magnitude / m_count;
        m_sum = 0.0;
        m_sum2 = 0.0;
        m_magnitude = 0.0;
        m_count = 0;
    }

    double e = d;

    if (m_emphasis)
    {
        e = m_eb0 * d + m_eb1 * m_ex1 - m_ea1 * m_ey1;
        m_ex1 = d;
        m_ey1 = e;
    }

    Real y = firRun(m_audioTaps, m_audioHistory, m_audioPos, (Real) e);
    *audio = (Real) (y * rxLevel);
    return true;
}

static const double limAheadS = 0.005;  //!< Look-ahead of the limiter
static const double limReleaseS = 1.5;  //!< Recovery time of the limiter
static const double limTarget = 0.98;   //!< The limiter keeps the audio below 98 % of the rated deviation

bool FMSubcarrierTx::init(int audioRate, int multiplexRate, const FMSubcarrierSettings& settings)
{
    m_ready = false;
    const double fa = audioRate;
    const double fs = multiplexRate;
    double pass = settings.m_deviation + txPassGuard;
    double stopEdge = settings.m_deviation + txStopGuard;

    if ((fs <= 0) || (fa <= 0) || (fa > fs) || (settings.m_deviation <= 0.0f) || (settings.m_audioBandwidth <= 0.0f)
        || (settings.m_frequency + stopEdge >= fs / 2.0) || (stopEdge >= fa / 2.0)) {
        return false;
    }

    m_injection = settings.m_injection / 100.0;
    m_audioTaps = audioLowPass(fa, settings.m_audioBandwidth);
    m_audioHistory.assign(2 * m_audioTaps.size(), 0.0f);
    m_audioPos = 0;
    m_emphasis = emphasisInit(fa, settings.m_emphasis, true, m_eb0, m_eb1, m_ea1);
    m_ex1 = 0.0;
    m_ey1 = 0.0;
    m_limiter.configure(std::max(1, (int) (limAheadS * fa)), (int) (limReleaseS * fa));
    m_phase = 0.0;
    m_k = 2.0 * M_PI * settings.m_deviation / fa;
    m_shaping.createKaiser(phaseSteps, fa, pass, stopEdge, filterAttenuation);
    m_step = (Real) (fa / fs);
    m_distance = 1.0f; // The first modulate needs an audio sample
    m_current = Complex(1.0f, 0.0f);
    m_ncoRe = 1.0;
    m_ncoIm = 0.0;
    m_rotRe = std::cos(2.0 * M_PI * settings.m_frequency / fs);
    m_rotIm = std::sin(2.0 * M_PI * settings.m_frequency / fs);
    m_ncoCount = 0;
    m_peakNow = 0.0;
    m_peak = 0.0;
    m_peakCount = 0;
    m_peakLength = audioRate;
    m_ready = true;
    return true;
}

void FMSubcarrierTx::pushAudio(Real audio)
{
    double x = audio;

    if (m_emphasis)
    {
        double e = m_eb0 * x + m_eb1 * m_ex1 - m_ea1 * m_ey1;
        m_ex1 = x;
        m_ey1 = e;
        x = e;
    }

    Real y = firRun(m_audioTaps, m_audioHistory, m_audioPos, (Real) x);
    double v = m_limiter.process(Complex((Real) (y / limTarget), 0.0f)).real() * limTarget;
    m_peakNow = std::max(m_peakNow, std::fabs(v));

    if (++m_peakCount >= m_peakLength)
    {
        m_peak = m_peakNow;
        m_peakNow = 0.0;
        m_peakCount = 0;
    }

    m_phase += m_k * v;

    if (m_phase > M_PI) {
        m_phase -= 2.0 * M_PI;
    } else if (m_phase < -M_PI) {
        m_phase += 2.0 * M_PI;
    }

    m_current = Complex((Real) std::cos(m_phase), (Real) std::sin(m_phase));
}

Real FMSubcarrierTx::modulate()
{
    Complex z;
    m_shaping.interpolate(&m_distance, m_current, &z);
    m_distance += m_step;
    Real s = (Real) (m_injection * (z.real() * m_ncoRe - z.imag() * m_ncoIm));
    double a = m_ncoRe * m_rotRe - m_ncoIm * m_rotIm;
    double b = m_ncoRe * m_rotIm + m_ncoIm * m_rotRe;

    if ((++m_ncoCount & 1023) == 0) // Keep the oscillator amplitude at 1
    {
        double g = 1.5 - 0.5 * (a * a + b * b);
        a *= g;
        b *= g;
    }

    m_ncoRe = a;
    m_ncoIm = b;
    return s;
}
