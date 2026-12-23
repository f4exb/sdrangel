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
 * TETRA pi/4-DQPSK demodulator.
 *
 * Derived from libtetra tools/tetra_demod.c (GPL-3.0-or-later), the host-side
 * demodulator that turns complex baseband samples into the soft bit stream the
 * libtetra receivers consume.
 *
 * Pipeline: RRC matched filter evaluated at arbitrary time instants -> Gardner
 * timing recovery -> differential detection with residual-rotation tracking ->
 * soft bits. Bursts start after gaps in which the loops drift: a jump in power
 * just ahead of the sampling point marks a burst start, and the timing phase
 * and rotation are then estimated from its first symbols before they are
 * output.
 *
 * Works at any sample rate that leaves at least two samples per symbol.
 */

#ifndef PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODMODEM_H_
#define PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODMODEM_H_

#include <complex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

class TetraDemodModem
{
public:
    //! Called with pairs of soft bits, > 0 means '1'
    using SoftBitSink = std::function<void(const int8_t *soft, size_t count)>;

    TetraDemodModem();

    void setSoftBitSink(SoftBitSink sink) { m_softBitSink = std::move(sink); }
    void setSampleRate(double sampleRate);
    double getSampleRate() const { return m_sampleRate; }
    //! False when the sample rate is below two samples per symbol
    bool isUsable() const { return m_sps >= 2.0; }
    void reset();
    void push(const std::complex<float>& sample);
    void flush();

    long getSymbolCount() const { return m_nsym; }
    long getAcquisitionCount() const { return m_nacq; }

private:
    double m_sampleRate;
    double m_sps; //!< input samples per symbol
    std::vector<std::complex<float>> m_buf; //!< input samples
    long m_bufBase; //!< absolute index of m_buf[0]

    double m_tNext; //!< absolute sample time of next symbol
    std::complex<float> m_prevSym;
    double m_rot; //!< residual rotation per symbol (rad)
    double m_pwrFast;
    double m_pwrSlow;
    double m_pwrPeak;
    double m_aheadFast;
    double m_aheadSlow; //!< power ACQ_LEAD symbols ahead
    long m_acqHold;
    long m_lowSyms; //!< symbols spent below the loop-active threshold
    long m_nacq;
    double m_gainTed;
    double m_gainRot;
    bool m_havePrev;
    long m_nsym;

    SoftBitSink m_softBitSink;

    std::complex<float> mfAt(double t) const;
    void emitSoft(const std::complex<float>& w);
    void acquire();
    void run(bool flush);
};

#endif /* PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODMODEM_H_ */
