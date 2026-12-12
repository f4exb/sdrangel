///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016 Andreas Eversberg <jolly@eversberg.eu>                     //
// Copyright (C) 2026 Vasyl Samoilov <vasyl.samoilov@gmail.com>                  //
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

#ifndef MODEMAMPS_AMPSVOICE_H_
#define MODEMAMPS_AMPSVOICE_H_

#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "dsp/goertzel.h"
#include "dsp/nco.h"
#include "ampsvariant.h"
#include "export.h"

// The tones of an AMPS voice channel (TIA/EIA-553-A 3.4.1, 2.4.1): the supervisory audio tone (SAT,
// 5970, 6000 or 6030 Hz, AMPS 2 kHz deviation) the base station sends and the phone transponds, and
// the signalling tone (ST, AMPS 10 kHz at the FSK deviation) of the phone; the deviations and the
// ST frequency are the system's (AmpsAir). The audio side is the deviation in Hz.
namespace modemamps
{

// The SAT towards the phone, SDRangel's oscillator.
class MODEMAMPS_API SatTone
{
public:
    // scc 0..2; another value switches the tone off
    SatTone(const AmpsAir& air, double sampleRate, int scc);

    bool enabled() const { return m_enabled; }
    // adds the tone to the samples
    void add(float* samples, int length);

private:
    double m_deviation;
    bool m_enabled;
    NCO m_nco;
};

// Detects the SAT the phone transponds and its signalling tone, with SDRangel's Goertzel filters
// over windows of 1/15 s (30 Hz wide: the SAT frequencies are apart, the noise at 5790 Hz is
// measured next to them) with a Hamming window. A window has a SAT when one of the three is
// 6 dB above the other two, clearly above the noise (quality over 0.85) and at half its deviation
// (0.35 once it is there); a change counts after 5 windows (333 ms) of the new state. The signalling
// tone counts at quality 0.8 and a fifth of the FSK deviation, on after 4 windows, off after 4; its
// length is counted in windows, from the first with the tone to the first without.
class MODEMAMPS_API SatDetector
{
public:
    // the SAT of the phone changed: its colour code 0..2, or -1 for lost; the quality of the window
    using SatSink = std::function<void(int scc, double quality)>;
    // every window while the SAT is there: its quality (for power control)
    using QualitySink = std::function<void(double quality)>;
    // the signalling tone on (its quality, length 0) or lost (quality 0, its length in s: from the
    // first window with it to the first without, to +-1 window, on the samples)
    using ToneSink = std::function<void(bool on, double quality, double length)>;

    SatDetector(const AmpsAir& air, double sampleRate);

    void setSatSink(SatSink sink) { m_satSink = std::move(sink); }
    void setQualitySink(QualitySink sink) { m_qualitySink = std::move(sink); }
    void setToneSink(ToneSink sink) { m_toneSink = std::move(sink); }
    // the deviation in Hz, after the DC filter
    void process(const float* samples, int length);
    // forget the state, so that a tone that is there is detected again; keepSat: the SAT state
    // stays (the same phone over a change of mode in its call), a loss of it is still reported
    void reset(bool keepSat = false);
    int sat() const { return m_state; }
    bool tone() const { return m_tone; }

private:
    void decode();
    double amplitude(Goertzel& goertzel);

    double m_satDeviation;
    double m_fskDeviation;
    SatSink m_satSink;
    QualitySink m_qualitySink;
    ToneSink m_toneSink;
    std::vector<float> m_window;
    size_t m_filled;
    std::vector<double> m_hamming;
    std::array<Goertzel, 5> m_goertzel;     // 5970, 6000, 6030, the noise at 5790, the ST
    int m_state;                            // -1 no SAT, else its colour code
    int m_pending;
    int m_pendingCount;
    bool m_tone;
    int m_toneCount;
    double m_windowSeconds;
    uint64_t m_windows;                     // windows decoded so far
    uint64_t m_toneWindow;                  // the first window of the tone now on
};

// The fast detector of the signalling tone: windows of 20 ms, the tone
// against the noise at 5790 Hz, at quality 0.70 and 0.15 of the FSK deviation (below the slow
// detector's 0.80 and 0.20), on after 2 windows and off after 2: it sees a tone some 36 ms after it
// starts (at most 46). It only tells that the tone is there, for the orders to wait; the slow
// detector times and classifies it.
class MODEMAMPS_API FastToneDetector
{
public:
    using ToneSink = std::function<void(bool on)>;

    FastToneDetector(const AmpsAir& air, double sampleRate);

    void setToneSink(ToneSink sink) { m_toneSink = std::move(sink); }
    // the deviation in Hz, after the DC filter
    void process(const float* samples, int length);
    // forget the state (the tone is off without a call of the sink)
    void reset();
    bool tone() const { return m_tone; }

private:
    void decode();

    double m_fskDeviation;
    ToneSink m_toneSink;
    std::vector<float> m_window;
    size_t m_filled;
    std::vector<double> m_hamming;
    std::array<Goertzel, 2> m_goertzel;     // the ST, the noise at 5790 Hz
    bool m_tone;
    int m_count;
};

} // namespace modemamps

#endif // MODEMAMPS_AMPSVOICE_H_
