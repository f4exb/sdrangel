///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026, Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

/*
 * Derived from libtetra tools/tetra_demod.c (GPL-3.0-or-later).
 */

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

#include "tetrademodmodem.h"

namespace {

constexpr double TETRA_SYMBOL_RATE = 18000.0;
constexpr double RRC_ALPHA = 0.35;
constexpr int RRC_SPAN = 4;  // symbols on each side
constexpr int RRC_RES = 256; // table points per symbol

constexpr int ACQ_LEAD = 8;     // symbols of look-ahead for burst starts
constexpr int ACQ_LEN = 48;     // symbols used to acquire a burst
constexpr int ACQ_PHASES = 16;  // timing phases tried per symbol
constexpr double ACQ_JUMP = 10.0; // power rise marking a burst start (10 dB)
constexpr int ACQ_HOLD = 128;   // symbols before another burst start

// A signal that stays this long below the loop-active threshold is taken as
// faded to a new level: the peak follows it so the loops can track again.
constexpr int LOW_SIG_SYMS = 4500; // ~0.25 s at 18 ksymbol/s

/*
 * Residual rotation tracking uses the 4th power of the differential
 * symbols, so it is periodic by pi/2: without a bound, noise during a fade
 * can push the estimate past pi/4, where it settles on a wrong quadrant
 * (pi/2 away) and the bits stay rotated for good. Keep it inside the
 * unambiguous range, with a small margin from the boundary.
 */
constexpr double ROT_LIMIT = 0.95 * M_PI / 4.0;

constexpr size_t RUN_CHUNK = 32768;

double rrc(double t)
{
    const double a = RRC_ALPHA;
    double x;

    if (std::fabs(t) < 1e-9) {
        return 1.0 - a + 4.0 * a / M_PI;
    }
    if (std::fabs(std::fabs(t) - 1.0 / (4.0 * a)) < 1e-9)
    {
        x = (1.0 + 2.0 / M_PI) * std::sin(M_PI / (4.0 * a)) +
            (1.0 - 2.0 / M_PI) * std::cos(M_PI / (4.0 * a));
        return a / std::sqrt(2.0) * x;
    }
    x = std::sin(M_PI * t * (1.0 - a)) + 4.0 * a * t * std::cos(M_PI * t * (1.0 + a));
    return x / (M_PI * t * (1.0 - 16.0 * a * a * t * t));
}

std::vector<float> makeRrcTable()
{
    std::vector<float> tab(2 * RRC_SPAN * RRC_RES + 1);

    for (int i = 0; i <= 2 * RRC_SPAN * RRC_RES; i++) {
        tab[i] = (float) rrc((double) (i - RRC_SPAN * RRC_RES) / RRC_RES);
    }

    return tab;
}

const std::vector<float>& rrcTable()
{
    static const std::vector<float> tab = makeRrcTable();
    return tab;
}

} // namespace

TetraDemodModem::TetraDemodModem() :
    m_sampleRate(72000.0),
    m_sps(72000.0 / TETRA_SYMBOL_RATE),
    m_bufBase(0),
    m_tNext(0.0),
    m_prevSym(0.0f, 0.0f),
    m_rot(0.0),
    m_pwrFast(0.0),
    m_pwrSlow(0.0),
    m_pwrPeak(0.0),
    m_aheadFast(0.0),
    m_aheadSlow(0.0),
    m_acqHold(0),
    m_lowSyms(0),
    m_nacq(0),
    m_gainTed(0.02),
    m_gainRot(0.01),
    m_havePrev(false),
    m_nsym(0)
{
    m_buf.reserve(RUN_CHUNK);
    reset();
}

void TetraDemodModem::setSampleRate(double sampleRate)
{
    m_sampleRate = sampleRate;
    m_sps = m_sampleRate / TETRA_SYMBOL_RATE;
    reset();
}

void TetraDemodModem::reset()
{
    m_buf.clear();
    m_bufBase = 0;
    m_tNext = RRC_SPAN * m_sps + 1;
    m_prevSym = std::complex<float>(0.0f, 0.0f);
    m_rot = 0.0;
    m_pwrFast = 0.0;
    m_pwrSlow = 0.0;
    m_pwrPeak = 0.0;
    m_aheadFast = 0.0;
    m_aheadSlow = 0.0;
    m_acqHold = 0;
    m_lowSyms = 0;
    m_nacq = 0;
    m_gainTed = 0.02;
    m_gainRot = 0.01;
    m_havePrev = false;
    m_nsym = 0;
}

std::complex<float> TetraDemodModem::mfAt(double t) const
{
    const std::vector<float>& tab = rrcTable();
    long lo = (long) std::ceil(t - RRC_SPAN * m_sps);
    long hi = (long) std::floor(t + RRC_SPAN * m_sps);
    std::complex<float> acc(0.0f, 0.0f);

    for (long n = lo; n <= hi; n++)
    {
        long i = n - m_bufBase;
        if ((i < 0) || (i >= (long) m_buf.size())) {
            continue;
        }
        double u = (t - n) / m_sps;
        long k = std::lround((u + RRC_SPAN) * RRC_RES);
        if ((k < 0) || (k > 2 * RRC_SPAN * RRC_RES)) {
            continue;
        }
        acc += m_buf[i] * tab[k];
    }

    return acc;
}

void TetraDemodModem::emitSoft(const std::complex<float>& w)
{
    if (m_softBitSink)
    {
        float m = std::abs(w) + 1e-12f;
        float sb1 = -w.imag() / m; // B(2k-1) = 1 when Im < 0
        float sb2 = -w.real() / m; // B(2k)   = 1 when Re < 0
        int8_t s[2];

        s[0] = (int8_t) std::lrintf(std::max(-127.0f, std::min(127.0f, sb1 * 127.0f)));
        s[1] = (int8_t) std::lrintf(std::max(-127.0f, std::min(127.0f, sb2 * 127.0f)));
        m_softBitSink(s, 2);
    }

    m_nsym++;
}

/*
 * Burst start: timing phase and rotation from the 4th power of the
 * differential symbols over the first ACQ_LEN symbols.
 */
void TetraDemodModem::acquire()
{
    double t0 = m_tNext + (ACQ_LEAD - 3) * m_sps;
    double best = -1.0;
    double bestPh = 0.0;
    double bestPwr = 0.0;
    std::complex<float> bestSum(0.0f, 0.0f);

    for (int i = 0; i < ACQ_PHASES; i++)
    {
        double ph = (i - ACQ_PHASES / 2) * m_sps / ACQ_PHASES;
        std::complex<float> prev = mfAt(t0 + ph);
        std::complex<float> sum(0.0f, 0.0f);
        double pwr = 0.0;

        for (int k = 1; k <= ACQ_LEN; k++)
        {
            std::complex<float> y = mfAt(t0 + ph + k * m_sps);
            std::complex<float> z = y * std::conj(prev);
            float m = std::abs(z) + 1e-12f;

            z /= m;
            sum += z * z * z * z;
            pwr += std::real(y * std::conj(y));
            prev = y;
        }

        if (std::abs(sum) > best)
        {
            best = std::abs(sum);
            bestPh = ph;
            bestSum = sum;
            bestPwr = pwr / ACQ_LEN;
        }
    }

    m_tNext += bestPh;
    m_rot = std::arg(-bestSum) / 4.0;
    m_rot = std::max(-ROT_LIMIT, std::min(ROT_LIMIT, m_rot));
    // The timing error is normalised by pwr_slow: start from the burst's
    // level, not from the noise before it.
    m_pwrFast = m_pwrSlow = bestPwr;
    m_pwrPeak = bestPwr;
    m_lowSyms = 0;
    m_acqHold = ACQ_HOLD;
    m_nacq++;
}

/* Produce all symbols whose filter support is inside the buffer. */
void TetraDemodModem::run(bool flush)
{
    double margin = RRC_SPAN * m_sps + 2;
    double look = (ACQ_LEAD + ACQ_LEN + 2) * m_sps + margin;
    double end = (double) (m_bufBase + (long) m_buf.size());

    while ((m_tNext + look < end) || (flush && (m_tNext < end)))
    {
        std::complex<float> ya = mfAt(m_tNext + ACQ_LEAD * m_sps);
        double pa = std::real(ya * std::conj(ya));

        if ((m_nsym == 0) && (m_aheadSlow == 0)) {
            m_aheadSlow = m_aheadFast = pa;
        }
        m_aheadFast = 0.75 * m_aheadFast + 0.25 * pa;
        if (m_acqHold > 0) {
            m_acqHold--;
        } else if (!flush && (m_aheadFast > ACQ_JUMP * m_aheadSlow)) {
            acquire();
        }
        m_aheadSlow = (1 - 1.0 / 256) * m_aheadSlow + pa / 256;

        std::complex<float> y = mfAt(m_tNext);
        std::complex<float> ym = mfAt(m_tNext - m_sps / 2);
        double p = std::real(y * std::conj(y));
        bool active;

        m_pwrFast = 0.9 * m_pwrFast + 0.1 * p;
        m_pwrSlow = 0.999 * m_pwrSlow + 0.001 * p;
        if (m_pwrSlow > m_pwrPeak) {
            m_pwrPeak = m_pwrSlow;
            m_lowSyms = 0;
        } else {
            m_pwrPeak *= 0.99999;

            if (m_pwrFast > 0.05 * m_pwrPeak) {
                m_lowSyms = 0;
            } else if (++m_lowSyms >= LOW_SIG_SYMS) {
                // Signal faded to a lower level and stayed there.
                m_pwrPeak = m_pwrSlow;
                m_lowSyms = 0;
            }
        }
        // Freeze loops in the gaps between bursts.
        active = m_pwrFast > 0.05 * m_pwrPeak;

        if (m_havePrev)
        {
            std::complex<float> z = y * std::conj(m_prevSym);
            float cr = (float) std::cos(m_rot);
            float sr = (float) std::sin(m_rot);
            std::complex<float> w = z * std::complex<float>(cr, -sr);

            if (active)
            {
                std::complex<float> w4 = w * w * w * w;
                double e = std::arg(-w4) / 4.0;
                double ted = std::real((y - m_prevSym) * std::conj(ym)) /
                             (m_pwrSlow + 1e-9);

                m_rot += m_gainRot * e;
                m_rot = std::max(-ROT_LIMIT, std::min(ROT_LIMIT, m_rot));
                m_tNext -= m_gainTed * ted * m_sps;
            }
            emitSoft(w);
        }
        m_prevSym = y;
        m_havePrev = true;
        m_tNext += m_sps;
    }

    // Drop samples no longer needed.
    long keepFrom = (long) std::floor(m_tNext - margin) - 1 - m_bufBase;

    if ((keepFrom > 0) && (keepFrom < (long) m_buf.size()))
    {
        m_buf.erase(m_buf.begin(), m_buf.begin() + keepFrom);
        m_bufBase += keepFrom;
    }
}

void TetraDemodModem::push(const std::complex<float>& sample)
{
    if (!isUsable()) {
        return;
    }

    m_buf.push_back(sample);

    if (m_buf.size() >= RUN_CHUNK) {
        run(false);
    }
}

void TetraDemodModem::flush()
{
    if (isUsable()) {
        run(true);
    }
}
