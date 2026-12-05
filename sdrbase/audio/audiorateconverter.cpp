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

#include "audiorateconverter.h"

static qint16 toAudio(Real value)
{
    return static_cast<qint16>(std::lround(std::max(-32768.0f, std::min(32767.0f, value)))); // the filter rings: saturate
}

AudioRateConverter::AudioRateConverter() :
    m_inputRate(0),
    m_outputRate(0),
    m_passband(0.0),
    m_active(false),
    m_distance(1.0f),
    m_distanceRemain(0.0f)
{
}

bool AudioRateConverter::setRates(int inputRate, int outputRate, double passband)
{
    if ((inputRate == m_inputRate) && (outputRate == m_outputRate) && (passband == m_passband)) {
        return false;
    }

    m_inputRate = inputRate;
    m_outputRate = outputRate;
    m_passband = passband;
    m_active = (inputRate > 0) && (outputRate > 0) && (inputRate != outputRate);

    if (m_active)
    {
        double stop = 0.5 * std::min(inputRate, outputRate);
        double pass = std::max(0.0, std::min(passband, stop - std::min(4000.0, 0.25 * stop)));
        m_interpolator.createKaiser(128, inputRate, pass, stop, 80.0);
        m_distance = static_cast<Real>(inputRate) / static_cast<Real>(outputRate);
        // Down: decimate() takes one off before it tests, so the first output comes after distance - 1 inputs
        // at a phase in [0, 1), not at once with an extra sample
        m_distanceRemain = (m_distance >= 1.0f) ? m_distance : 0.0f;
    }

    return true;
}

void AudioRateConverter::convert(const AudioSample& sample, AudioBlockWriter& writer)
{
    Complex in(sample.l, sample.r);
    Complex out;

    if (m_distance < 1.0f) // to a higher rate
    {
        while (!m_interpolator.interpolate(&m_distanceRemain, in, &out))
        {
            writer.push(AudioSample{toAudio(out.real()), toAudio(out.imag())});
            m_distanceRemain += m_distance;
        }
    }
    else if (m_interpolator.decimate(&m_distanceRemain, in, &out))
    {
        writer.push(AudioSample{toAudio(out.real()), toAudio(out.imag())});
        m_distanceRemain += m_distance;
    }
}
