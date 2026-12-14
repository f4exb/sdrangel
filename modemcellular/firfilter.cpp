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

#include "firfilter.h"

#include <algorithm>
#include <cmath>

#include "dsp/firfilter.h"

namespace modemcellular
{

namespace
{

// The sum of x[k] * taps[k]: four partial sums, so that the multiply-adds do not wait for one
// another (one sum makes each wait for the one before; any compiler, no fast math needed)
inline std::complex<float> dot(const std::complex<float>* x, const float* taps, size_t n)
{
    float re0 = 0.0f, re1 = 0.0f, re2 = 0.0f, re3 = 0.0f;
    float im0 = 0.0f, im1 = 0.0f, im2 = 0.0f, im3 = 0.0f;
    size_t k = 0;

    for (; k + 4 <= n; k += 4)
    {
        re0 += x[k].real() * taps[k];
        im0 += x[k].imag() * taps[k];
        re1 += x[k + 1].real() * taps[k + 1];
        im1 += x[k + 1].imag() * taps[k + 1];
        re2 += x[k + 2].real() * taps[k + 2];
        im2 += x[k + 2].imag() * taps[k + 2];
        re3 += x[k + 3].real() * taps[k + 3];
        im3 += x[k + 3].imag() * taps[k + 3];
    }
    for (; k < n; k++)
    {
        re0 += x[k].real() * taps[k];
        im0 += x[k].imag() * taps[k];
    }
    return {(re0 + re1) + (re2 + re3), (im0 + im1) + (im2 + im3)};
}

} // namespace

std::vector<float> designLowpass(double cutoff, double sampleRate, int taps)
{
    // SDRangel's Blackman windowed sinc gives the first half of the symmetric taps, the middle
    // one last
    taps = std::max(1, taps | 1);
    std::vector<Real> half;
    FirFilterGenerators::generateLowPassFilter(taps, sampleRate, cutoff, half);

    std::vector<float> out(static_cast<size_t>(taps));
    const size_t mid = static_cast<size_t>(taps / 2);
    for (size_t i = 0; i <= mid; i++)
    {
        out[i] = static_cast<float>(half[i]);
        out[static_cast<size_t>(taps) - 1 - i] = static_cast<float>(half[i]);
    }
    return out;
}

int lowpassTaps(double transition, double sampleRate)
{
    // Blackman: about 5.5 / (transition / rate) taps for 74 dB
    const int taps = static_cast<int>(std::ceil(5.5 * sampleRate / transition));

    return std::max(3, taps | 1);
}

FirDecimator::FirDecimator(int factor, const std::vector<float>& taps) :
    m_factor(std::max(1, factor)),
    m_taps(taps.empty() ? std::vector<float>{1.0f} : taps)
{
    // reversed, so that the history (oldest first) multiplies straight
    std::reverse(m_taps.begin(), m_taps.end());
    reset();
}

void FirDecimator::reset()
{
    m_history.assign(2 * m_taps.size(), std::complex<float>(0.0f, 0.0f));
    m_pos = 0;
    m_phase = 0;
}

void FirDecimator::process(const std::complex<float>* in, size_t count, std::vector<std::complex<float>>& out)
{
    const size_t n = m_taps.size();

    for (size_t i = 0; i < count; i++)
    {
        m_history[m_pos] = in[i];
        m_history[m_pos + n] = in[i];
        m_pos = m_pos + 1 == n ? 0 : m_pos + 1;
        if (++m_phase < m_factor) {
            continue;
        }
        m_phase = 0;

        // the oldest sample is at m_pos
        out.push_back(dot(&m_history[m_pos], m_taps.data(), n));
    }
}

FirInterpolator::FirInterpolator(int factor, const std::vector<float>& taps) :
    m_factor(std::max(1, factor))
{
    const std::vector<float> h = taps.empty() ? std::vector<float>{1.0f} : taps;

    m_phaseTaps = static_cast<int>((h.size() + static_cast<size_t>(m_factor) - 1) / static_cast<size_t>(m_factor));
    m_phases.assign(static_cast<size_t>(m_factor), std::vector<float>(static_cast<size_t>(m_phaseTaps), 0.0f));
    // branch p, tap k is h[k * factor + p]; reversed for the oldest-first history
    for (int p = 0; p < m_factor; p++)
    {
        for (int k = 0; k < m_phaseTaps; k++)
        {
            const size_t index = static_cast<size_t>(k * m_factor + p);
            const float value = index < h.size() ? h[index] * static_cast<float>(m_factor) : 0.0f;
            m_phases[static_cast<size_t>(p)][static_cast<size_t>(m_phaseTaps - 1 - k)] = value;
        }
    }
    reset();
}

void FirInterpolator::reset()
{
    m_history.assign(2 * static_cast<size_t>(m_phaseTaps), std::complex<float>(0.0f, 0.0f));
    m_pos = 0;
}

void FirInterpolator::process(const std::complex<float>* in, size_t count, std::vector<std::complex<float>>& out)
{
    const size_t n = static_cast<size_t>(m_phaseTaps);

    for (size_t i = 0; i < count; i++)
    {
        m_history[m_pos] = in[i];
        m_history[m_pos + n] = in[i];
        m_pos = m_pos + 1 == n ? 0 : m_pos + 1;

        const std::complex<float>* x = &m_history[m_pos];
        for (const std::vector<float>& branch : m_phases) {
            out.push_back(dot(x, branch.data(), n));
        }
    }
}

} // namespace modemcellular
