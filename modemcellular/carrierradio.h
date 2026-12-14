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

#ifndef MODEMCELLULAR_CARRIERRADIO_H_
#define MODEMCELLULAR_CARRIERRADIO_H_

#include <complex>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "carrierbatch.h"
#include "firfilter.h"
#include "export.h"

namespace modemcellular
{

// The FM radio of several carriers of one stream (the span of one SDR). The audio side is the
// instantaneous frequency deviation in Hz at 48 kHz; emphasis and the deviation of the standard
// are the business of the network. Any stream rate from 96 kHz works: a whole factor down to
// between 96 and 192 kHz, a fractional resampler to 96 kHz (left out when the rate is a multiple
// of 96 kHz), the channel filter and a factor 2 to the audio rate.

// Where a carrier is in the stream, and the filter it needs.
struct CarrierTuning
{
    int id = 0;
    double offset = 0.0;            // Hz from the centre of the stream
    double passband = 9000.0;       // Hz either side: deviation plus modulation
    double spacing = 25000.0;       // Hz to the next carrier of the plan
};

class MODEMCELLULAR_API CarrierRadio
{
public:
    static constexpr double kAudioRate = 48000.0;
    static constexpr int kBlock = 480;              // 10 ms
    // The transmitter sums the carriers at kTxLevel / N each. The channel filters overshoot when
    // they band-limit the FM (up to about 9 % at the full deviation of NMT), so the sum stays about
    // 1.4 dB below full scale and does not clip.
    static constexpr double kTxLevel = 0.85;

    static constexpr double kMinRate = 2.0 * kAudioRate;

    static bool rateSupported(double streamRate);
    // the whole factor from the stream rate to the rate before the resampler (96 to 192 kHz), 0 if
    // the rate is not supported
    static int stageFactor(double streamRate);
    // the rate after the whole factor divided by 96 kHz: 1 when no resampler is needed
    static double resampleRatio(double streamRate);
    // The centre of a stream that takes carriers at these frequencies (half: half the band of a
    // carrier) nearest their middle where no carrier's mirror (2 x centre - f, the image of a
    // quadrature receiver or transmitter) comes within two half bands of a carrier: carriers of
    // two networks symmetric about the centre would hear each other's phones. This also keeps
    // carriers off the DC of the device. No such centre: the one with the most room (rate 0:
    // unknown, a band around the middle; a rate too low for the span: the middle).
    static double centreFor(const std::vector<double>& frequencies, double half, double rate);
    // the distance of the nearest mirror to a carrier at this centre; clear: two half bands or more
    static double mirrorClearance(const std::vector<double>& frequencies, double centre);
    static bool mirrorsClear(const std::vector<double>& frequencies, double half, double centre);
    // the part of a stream its carriers may use (as the base stations take it), and the lowest
    // rate (whole kS/s, at least kMinRate) whose usable part takes carriers at these frequencies
    static constexpr double kUsableFraction = 0.75;
    static double rateFor(const std::vector<double>& frequencies, double half);
};

// Receiver: stream samples in, a batch of all carriers per block out.
class MODEMCELLULAR_API CarrierReceiver
{
public:
    using BatchHandler = std::function<void(const CarrierBatch&)>;

    explicit CarrierReceiver(double streamRate);
    ~CarrierReceiver();
    CarrierReceiver(const CarrierReceiver&) = delete;
    CarrierReceiver& operator=(const CarrierReceiver&) = delete;

    bool valid() const { return m_stage > 0; }
    // a new set of carriers starts a new block (the sample count goes on)
    void setCarriers(const std::vector<CarrierTuning>& carriers);
    const std::vector<CarrierTuning>& carriers() const { return m_tuning; }
    void setBatchHandler(BatchHandler handler) { m_handler = std::move(handler); }

    // One carrier's signal as the receiver has it, at kAudioRate: its samples after the channel
    // filter and the discriminator's frequency in Hz (a scope). Called from feed() for the carrier
    // at index `carrier` of setCarriers; a null tap or -1: none (nothing runs for it).
    using CarrierTap = std::function<void(const std::complex<float>* base, const float* hz, size_t count)>;
    void setTap(int carrier, CarrierTap tap);

    // samples of the stream, full scale 1.0
    void feed(const std::complex<float>* samples, size_t count);
    // audio samples per carrier handed out so far: the clock of the networks on this stream
    uint64_t samples() const { return m_samples; }

private:
    struct Carrier;

    double m_rate;
    int m_stage;                    // whole factor of the first stage, 0 if the rate is not supported
    double m_ratio;                 // of the resampler, 1 if there is none
    std::vector<CarrierTuning> m_tuning;
    std::vector<std::unique_ptr<Carrier>> m_carriers;
    std::vector<std::complex<float>> m_mixed;
    CarrierBatch m_batch;
    std::vector<double> m_power;
    int m_fill;                     // audio samples in the current block
    uint64_t m_samples;
    size_t m_idle;                  // stream samples without carriers not counted yet
    double m_idleAudio;             // with a resampler: audio samples without carriers not counted yet
    BatchHandler m_handler;
    int m_tapCarrier = -1;
    CarrierTap m_tap;
};

// Transmitter: the audio of each carrier from a source, stream samples out. The carriers are
// summed at kTxLevel / N each, so the stream never goes over full scale.
class MODEMCELLULAR_API CarrierTransmitter
{
public:
    // fills count audio samples (Hz) of the carrier with the index into the carriers
    using AudioSource = std::function<void(size_t index, float* audio, size_t count)>;

    explicit CarrierTransmitter(double streamRate);
    ~CarrierTransmitter();
    CarrierTransmitter(const CarrierTransmitter&) = delete;
    CarrierTransmitter& operator=(const CarrierTransmitter&) = delete;

    bool valid() const { return m_stage > 0; }
    void setCarriers(const std::vector<CarrierTuning>& carriers);
    const std::vector<CarrierTuning>& carriers() const { return m_tuning; }
    void setAudioSource(AudioSource source) { m_source = std::move(source); }

    // count stream samples, full scale 1.0
    void pull(std::complex<float>* samples, size_t count);

private:
    struct Carrier;

    void renderBlock();

    double m_rate;
    int m_stage;                    // whole factor of the last stage, 0 if the rate is not supported
    double m_ratio;                 // of the resampler, 1 if there is none
    std::vector<CarrierTuning> m_tuning;
    std::vector<std::unique_ptr<Carrier>> m_carriers;
    std::vector<std::unique_ptr<Carrier>> m_fading;     // removed, going down over the next block
    std::vector<std::complex<float>> m_pending;     // rendered stream samples not taken yet
    size_t m_taken;
    std::vector<float> m_audio;
    std::vector<std::complex<float>> m_base;
    std::vector<std::complex<float>> m_mid;
    std::vector<std::complex<float>> m_resampled;
    std::vector<std::complex<float>> m_up;
    std::vector<double> m_rise;                     // the keying ramp over one block, 0 to 1 (its length varies with a resampler)
    AudioSource m_source;
};

} // namespace modemcellular

#endif // MODEMCELLULAR_CARRIERRADIO_H_
