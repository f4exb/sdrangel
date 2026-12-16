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

#ifndef INCLUDE_FMSUBCARRIER_H
#define INCLUDE_FMSUBCARRIER_H

#include <vector>

#include "dsp/dsptypes.h"
#include "dsp/interpolator.h"
#include "dsp/lookaheadlimiter.h"
#include "export.h"

// SCA subcarriers: narrow FM channels in the FM broadcast multiplex, usually at 67 kHz and 92 kHz.
// Where they may be placed and how strongly they may modulate the carrier: 47 CFR 73.319 and
// ITU-R BS.450.
//
// The subcarrier audio is scaled so that 1.0 is the rated deviation of the subcarrier.
// The multiplex is scaled so that 1.0 is a deviation of 75 kHz of the main carrier.

//! Settings of one subcarrier, shared by the receiver and the transmitter
struct SDRBASE_API FMSubcarrierSettings
{
    bool m_enabled;
    float m_frequency;      //!< Subcarrier frequency in the multiplex (Hz)
    float m_deviation;      //!< Rated deviation of the subcarrier (Hz)
    float m_injection;      //!< Transmit only: share of the carrier deviation (%)
    float m_audioBandwidth; //!< Hz
    float m_emphasis;       //!< Pre-emphasis or de-emphasis time constant (us), 0 for none

    FMSubcarrierSettings();
    //! Defaults for a subcarrier at this frequency
    void resetToDefaults(float frequency);
    //! Brings every value into its allowed range
    void bound();
    //! True when the subcarrier's channel overlaps the RDS band (57 kHz)
    bool overlapsRDS() const;
    //! The highest multiplex frequency the subcarrier occupies (Hz)
    float extent() const;
};

//! Receives one subcarrier: from the multiplex to audio at the audio sample rate
class SDRBASE_API FMSubcarrierRx
{
public:
    FMSubcarrierRx() = default;
    FMSubcarrierRx(const FMSubcarrierRx&) = delete;
    FMSubcarrierRx& operator=(const FMSubcarrierRx&) = delete;

    //! Returns false when the subcarrier does not fit the multiplex or the audio sample rate
    bool init(int multiplexRate, int audioRate, const FMSubcarrierSettings& settings);
    bool ready() const { return m_ready; }
    void stop() { m_ready = false; }
    //! Takes one multiplex sample; returns true when an audio sample was written to audio
    bool process(Real multiplex, Real *audio);
    // Measured over the last second
    double offsetHz() const { return m_offsetHz; }
    double deviationRmsHz() const { return m_deviationRmsHz; }
    double injectionPercent() const { return m_injection; }

private:
    FMSubcarrierSettings m_settings;
    bool m_ready = false;
    double m_ncoRe = 1.0;
    double m_ncoIm = 0.0;
    double m_rotRe = 1.0;
    double m_rotIm = 0.0;
    unsigned int m_ncoCount = 0;
    Interpolator m_stage1;  //!< Decimation to the intermediate rate
    Interpolator m_stage2;  //!< Channel filter and decimation to the audio rate
    Real m_distance1 = 1.0f;
    Real m_step1 = 1.0f;
    Real m_distance2 = 1.0f;
    Real m_step2 = 1.0f;
    Complex m_last;
    double m_k = 0.0;       //!< Discriminator scale to units of the rated deviation
    bool m_emphasis = false;
    double m_eb0 = 0.0;
    double m_eb1 = 0.0;
    double m_ea1 = 0.0;
    double m_ex1 = 0.0;
    double m_ey1 = 0.0;
    std::vector<Real> m_audioTaps;
    std::vector<Real> m_audioHistory;
    unsigned int m_audioPos = 0;
    double m_sum = 0.0;
    double m_sum2 = 0.0;
    double m_magnitude = 0.0;
    int m_count = 0;
    int m_measureLength = 1;
    double m_offsetHz = 0.0;
    double m_deviationRmsHz = 0.0;
    double m_injection = 0.0;
};

//! Transmits one subcarrier: from audio at the audio sample rate into the multiplex
class SDRBASE_API FMSubcarrierTx
{
public:
    FMSubcarrierTx() = default;
    FMSubcarrierTx(const FMSubcarrierTx&) = delete;
    FMSubcarrierTx& operator=(const FMSubcarrierTx&) = delete;

    //! Returns false when the subcarrier does not fit the multiplex or the audio sample rate
    bool init(int audioRate, int multiplexRate, const FMSubcarrierSettings& settings);
    bool ready() const { return m_ready; }
    void stop() { m_ready = false; }
    //! Changes the injection without restarting the subcarrier
    void setInjection(float percent) { m_injection = percent / 100.0; }
    //! Share of the multiplex the subcarrier takes (1.0 = 75 kHz), 0 while it is not sent
    double injection() const { return m_ready ? m_injection : 0.0; }
    //! True when pushAudio must be called before the next modulate
    bool needAudio() const { return m_distance >= 1.0f; }
    void pushAudio(Real audio);
    //! Returns the next multiplex sample of the subcarrier
    Real modulate();
    //! Highest audio level sent during the last second, in units of the rated deviation
    double peak() const { return m_peak; }

private:
    bool m_ready = false;
    double m_injection = 0.0;
    std::vector<Real> m_audioTaps;
    std::vector<Real> m_audioHistory;
    unsigned int m_audioPos = 0;
    bool m_emphasis = false;
    double m_eb0 = 0.0;
    double m_eb1 = 0.0;
    double m_ea1 = 0.0;
    double m_ex1 = 0.0;
    double m_ey1 = 0.0;
    LookaheadLimiter m_limiter;
    double m_phase = 0.0;
    double m_k = 0.0;       //!< Phase step per audio sample at the rated deviation
    Interpolator m_shaping; //!< Channel filter and interpolation to the multiplex rate
    Real m_distance = 1.0f;
    Real m_step = 1.0f;
    Complex m_current;
    double m_ncoRe = 1.0;
    double m_ncoIm = 0.0;
    double m_rotRe = 1.0;
    double m_rotIm = 0.0;
    unsigned int m_ncoCount = 0;
    double m_peakNow = 0.0;
    double m_peak = 0.0;
    int m_peakCount = 0;
    int m_peakLength = 1;
};

#endif // INCLUDE_FMSUBCARRIER_H
