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

#ifndef INCLUDE_AUDIORATECONVERTER_H
#define INCLUDE_AUDIORATECONVERTER_H

#include <algorithm>
#include <cmath>

#include "dsp/dsptypes.h"
#include "dsp/interpolator.h"
#include "audio/audioblockwriter.h"
#include "export.h"

// Converts audio from one rate to another: one Kaiser low pass (80 dB) with 128 phase steps, as the WDSP receiver
// does. The output goes to a sink with push(const AudioSample&): an AudioBlockWriter (a channel's audio on its way
// to the output device) or a buffer of the consumer (a microphone's audio on its way to a modulator).
// - equal rates: the samples go to the sink unchanged and no filter runs
// - the pass band is flat up to the given frequency; the stop band starts at half the lower rate
// Used from one thread only, the sink's.
class SDRBASE_API AudioRateConverter
{
public:
    AudioRateConverter();
    AudioRateConverter(const AudioRateConverter&) = delete; // the Interpolator owns its taps
    AudioRateConverter& operator=(const AudioRateConverter&) = delete;

    //! passband: highest frequency to keep (Hz), lowered if needed to leave a transition band of at least
    //! min(4 kHz, a quarter of the stop band edge). Equal rates or a rate <= 0: off, samples pass unchanged.
    //! True when the settings changed (the stage was rebuilt and its history lost, or it was switched off);
    //! false when nothing changed
    bool setRates(int inputRate, int outputRate, double passband);
    bool isActive() const { return m_active; }
    int getInputRate() const { return m_inputRate; }
    int getOutputRate() const { return m_outputRate; }

    template <typename Sink>
    void push(const AudioSample& sample, Sink& sink)
    {
        if (m_active) {
            convert(sample, sink);
        } else {
            sink.push(sample);
        }
    }

private:
    Interpolator m_interpolator;
    int m_inputRate;
    int m_outputRate;
    double m_passband;
    bool m_active;
    Real m_distance;
    Real m_distanceRemain;

    static qint16 toAudio(Real value)
    {
        return static_cast<qint16>(std::lround(std::max(-32768.0f, std::min(32767.0f, value)))); // the filter rings: saturate
    }

    template <typename Sink>
    void convert(const AudioSample& sample, Sink& sink)
    {
        Complex in(sample.l, sample.r);
        Complex out;

        if (m_distance < 1.0f) // to a higher rate
        {
            while (!m_interpolator.interpolate(&m_distanceRemain, in, &out))
            {
                sink.push(AudioSample{toAudio(out.real()), toAudio(out.imag())});
                m_distanceRemain += m_distance;
            }
        }
        else if (m_interpolator.decimate(&m_distanceRemain, in, &out))
        {
            sink.push(AudioSample{toAudio(out.real()), toAudio(out.imag())});
            m_distanceRemain += m_distance;
        }
    }
};

#endif // INCLUDE_AUDIORATECONVERTER_H
