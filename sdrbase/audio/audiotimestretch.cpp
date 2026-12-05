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

#include "audiotimestretch.h"

AudioTimeStretch::AudioTimeStretch() :
    m_sampleRate(0),
    m_ratio(1.0),
    m_window(0),
    m_hop(0),
    m_search(0),
    m_inFill(0),
    m_inBase(0),
    m_nominal(0.0),
    m_previous(-1)
{
    setSampleRate(8000);
}

void AudioTimeStretch::setSampleRate(int sampleRate)
{
    m_sampleRate = std::max(sampleRate, 1000);
    m_hop = (m_sampleRate * 12) / 1000;      // 12 ms
    m_window = 2 * m_hop;                    // 24 ms
    m_search = m_sampleRate / 100;           // 10 ms

    // Periodic Hann: a window and the one half a window later add up to 1
    m_hann.resize(m_window);

    for (int i = 0; i < m_window; i++) {
        m_hann[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * M_PI * i / m_window));
    }

    // The widest span a segment needs: the last segment's second half (ratio 0.5: a hop and the search before the
    // next candidates) to the end of the last candidate, plus room so that compact() runs rarely
    m_in.assign(4 * (m_window + m_search), 0);
    m_tail.assign(m_hop, 0.0f);
    m_out.assign(m_hop, 0);
    reset();
}

void AudioTimeStretch::setRatio(double ratio)
{
    m_ratio = std::max(0.5, std::min(2.0, ratio));
}

void AudioTimeStretch::reset()
{
    m_inFill = 0;
    m_inBase = 0;
    m_nominal = 0.0;
    m_previous = -1;
    std::fill(m_tail.begin(), m_tail.end(), 0.0f);
}

qint64 AudioTimeStretch::nextNominal() const
{
    // At 1.0 the segment continues the input where the last one was taken, so the input comes out unchanged
    return ((m_previous >= 0) && (m_ratio == 1.0)) ? m_previous + m_hop : std::llround(m_nominal);
}

bool AudioTimeStretch::frameReady() const
{
    return m_inBase + m_inFill >= nextNominal() + m_search + m_window;
}

// The start within +-m_search of the nominal one whose first half looks most like the input that follows the last
// segment's first half (normalised cross-correlation); the nominal start when no other is better (silence)
qint64 AudioTimeStretch::bestStart(qint64 nominal) const
{
    const qint16 *x = m_in.data();
    const qint64 target = m_previous + m_hop - m_inBase; // indexes into m_in
    const qint64 first = std::max(nominal - m_search, m_inBase) - m_inBase;
    const qint64 last = nominal + m_search - m_inBase;
    const qint64 nominalIndex = nominal - m_inBase;
    double energy = 0.0;

    for (int i = 0; i < m_hop; i++) {
        energy += static_cast<double>(x[first + i]) * x[first + i];
    }

    qint64 best = nominalIndex;
    double bestScore = -1e300;
    double nominalScore = -1e300;

    for (qint64 c = first; c <= last; c++)
    {
        double sum = 0.0;

        for (int i = 0; i < m_hop; i++) {
            sum += static_cast<double>(x[target + i]) * x[c + i];
        }

        const double score = (energy > 0.0) ? sum / std::sqrt(energy) : 0.0;

        if (c == nominalIndex) {
            nominalScore = score;
        }

        if (score > bestScore)
        {
            best = c;
            bestScore = score;
        }

        energy += static_cast<double>(x[c + m_hop]) * x[c + m_hop] - static_cast<double>(x[c]) * x[c];
        energy = std::max(energy, 0.0);
    }

    return ((bestScore > nominalScore) ? best : nominalIndex) + m_inBase;
}

int AudioTimeStretch::processFrame()
{
    const qint64 nominal = nextNominal();
    const qint64 start = ((m_previous < 0) || (m_ratio == 1.0)) ? nominal : bestStart(nominal);
    const qint16 *x = m_in.data() + (start - m_inBase);

    for (int i = 0; i < m_hop; i++)
    {
        // The first segment has nothing before it: its first half is the input itself
        const float v = (m_previous < 0) ? static_cast<float>(x[i]) : m_tail[i] + m_hann[i] * x[i];
        m_out[i] = static_cast<qint16>(std::lround(std::max(-32768.0f, std::min(32767.0f, v))));
        m_tail[i] = m_hann[m_hop + i] * x[m_hop + i];
    }

    m_previous = start;
    m_nominal = (m_ratio == 1.0) ? static_cast<double>(start + m_hop) : m_nominal + m_hop / m_ratio;
    return m_hop;
}

void AudioTimeStretch::compact()
{
    qint64 keep = std::llround(m_nominal) - m_search;

    if (m_previous >= 0) {
        keep = std::min(keep, m_previous + m_hop);
    }

    // At least one sample goes: the buffer is sized for the widest span a segment needs, so this is only reached
    // when the input runs ahead of a segment by more than that (it cannot: a segment is taken as soon as it can)
    const auto drop = static_cast<int>(std::max<qint64>(1, std::min<qint64>(keep - m_inBase, m_inFill)));
    std::copy(m_in.begin() + drop, m_in.begin() + m_inFill, m_in.begin());
    m_inFill -= drop;
    m_inBase += drop;
}
