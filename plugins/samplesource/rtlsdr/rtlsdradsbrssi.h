#ifndef INCLUDE_RTLSDRADSB_RSSI_H
#define INCLUDE_RTLSDRADSB_RSSI_H

#include <algorithm>
#include <cmath>
#include <complex>
#include <QtGlobal>

#include "dsp/dsptypes.h"
#include "dsp/interpolator.h"

// Device-local ADS-B pulse RSSI estimator. It mirrors the ADS-B demodulator's
// magnitude-squared / interpolator / preamble-correlation measurement, but performs
// it entirely inside the RTL-SDR sample source so the device has no dependency on
// an ADS-B demodulator channel. It does not decode frames; it measures the preamble
// amplitude of detected ADS-B pulses and holds the strongest recent pulse level with a
// slow decay, so the SAGC sees the strongest aircraft rather than weak/false preambles.
class RtlSdrAdsbRssiEstimator
{
public:
    // Matches the ADS-B demodulator's default pipeline: 4 samples/bit at 1 Mbit/s
    // (4 MS/s output), 2 samples/chip and a 32-sample (8 us) preamble window.
    static constexpr int kSamplesPerBit = 4;
    static constexpr int kSamplesPerChip = 2;
    static constexpr int kOutputSampleRate = 1000000 * kSamplesPerBit;
    static constexpr int kPreambleSamples = 32; // 16 chips * 2 samples/chip
    // Output samples at 4 MS/s corresponding to 0.5 s: a longer gap starts a fresh hold.
    static constexpr int kGapResetSamples = kOutputSampleRate / 2;
    // Peak hold release rate in dB/s (the tuned ADS-B peak tracker decay rate).
    static constexpr double kPeakDecayDbPerSec = 1.05;

    void reset()
    {
        std::fill(std::begin(m_ring), std::end(m_ring), 0.0f);
        m_pos = 0;
        m_count = 0;
        m_total = 0.0;
        m_valid = false;
        m_rssiDb = -120.0f;
        m_matches = 0;
        m_cooldown = 0;
        m_remain = 0.0f;
        m_outputsSinceMatch = 0;
        m_peakCorrOnes = 0.0;
    }

    void configure(int sampleRateHz, int rfBandwidthHz)
    {
        if (sampleRateHz <= 0) {
            return;
        }
        if (sampleRateHz == m_sampleRate && rfBandwidthHz == m_rfBandwidth) {
            return;
        }
        m_sampleRate = sampleRateHz;
        m_rfBandwidth = rfBandwidthHz;
        const double cutoff = std::max(100000.0, rfBandwidthHz / 2.2);
        m_interpolator.create(4, sampleRateHz, cutoff, 3.5);
        m_distance = (Real) sampleRateHz / (Real) (1000000 * kSamplesPerBit);
        reset();
    }

    void feed(const quint8 *inBuf, qint32 len, int sampleRateHz, int rfBandwidthHz)
    {
        if (!inBuf || len < 2) {
            return;
        }
        if (sampleRateHz != m_sampleRate || rfBandwidthHz != m_rfBandwidth) {
            configure(sampleRateHz, rfBandwidthHz);
        }
        if (m_sampleRate <= 0) {
            return;
        }
        const float scale = 1.0f / 127.5f;
        for (qint32 i = 0; i + 1 < len; i += 2) {
            const float re = ((float) inBuf[i] - 127.5f) * scale;
            const float im = ((float) inBuf[i + 1] - 127.5f) * scale;
            const Complex c(re, im);
            Complex ci;
            while (!m_interpolator.interpolate(&m_remain, c, &ci)) {
                processOutput(ci);
                m_remain += m_distance;
            }
        }
    }

    bool valid() const { return m_valid; }
    float rssiDb() const { return m_rssiDb; }
    quint64 matches() const { return m_matches; }

private:
    void processOutput(const Complex &ci)
    {
        if (m_outputsSinceMatch < kGapResetSamples + 1) {
            ++m_outputsSinceMatch;
        }
        // Slow release of the held pulse level (output rate is always 4 MS/s).
        static const double decayPerOutput =
            std::pow(10.0, -kPeakDecayDbPerSec / ((double) kOutputSampleRate * 10.0));
        if (m_peakCorrOnes > 0.0) {
            m_peakCorrOnes *= decayPerOutput;
            if (m_peakCorrOnes < 1.0e-15) {
                m_peakCorrOnes = 0.0;
            }
        }

        const float magsq = ci.real() * ci.real() + ci.imag() * ci.imag();
        float &slot = m_ring[m_pos];
        if (m_count >= kPreambleSamples) {
            m_total -= slot;
        } else {
            ++m_count;
        }
        slot = magsq;
        m_total += magsq;
        m_pos = (m_pos + 1) & (kPreambleSamples - 1);

        if (m_cooldown > 0) {
            --m_cooldown;
            return;
        }
        if (m_count < kPreambleSamples) {
            return;
        }
        // Preamble ones are chips 0, 2, 7, 9. With 2 samples/chip that is
        // positions 0,1, 4,5, 14,15, 18,19 in the 32-sample window.
        const int oldest = m_pos;
        const float ones =
            m_ring[(oldest + 0) & (kPreambleSamples - 1)] +
            m_ring[(oldest + 1) & (kPreambleSamples - 1)] +
            m_ring[(oldest + 4) & (kPreambleSamples - 1)] +
            m_ring[(oldest + 5) & (kPreambleSamples - 1)] +
            m_ring[(oldest + 14) & (kPreambleSamples - 1)] +
            m_ring[(oldest + 15) & (kPreambleSamples - 1)] +
            m_ring[(oldest + 18) & (kPreambleSamples - 1)] +
            m_ring[(oldest + 19) & (kPreambleSamples - 1)];
        const double zeros = m_total - (double) ones;
        // Same 7 dB correlation threshold used by the ADS-B demodulator, including its
        // correlation scale divisor (3.0), so the match rate matches the demod's.
        static const double correlationThresholdLinear = std::pow(10.0, 7.0 / 10.0) / 3.0;
        if (zeros > 0.0 && ones > 0.0
                && (double) ones > correlationThresholdLinear * zeros) {
            const double correlationOnes = (double) ones / (double) kSamplesPerChip;
            if (m_outputsSinceMatch > kGapResetSamples) {
                m_peakCorrOnes = correlationOnes;
            } else if (correlationOnes > m_peakCorrOnes) {
                m_peakCorrOnes = correlationOnes;
            }
            m_outputsSinceMatch = 0;
            m_rssiDb = (float) (10.0 * std::log10(std::max(m_peakCorrOnes, 1.0e-15)));
            m_valid = true;
            ++m_matches;
            // Skip the rest of this frame/preamble to avoid repeated hits on the same frame.
            m_cooldown = kSamplesPerBit * (8 + 112);
        }
    }

    Interpolator m_interpolator;
    Real m_distance = 1.0f;
    Real m_remain = 0.0f;
    int m_sampleRate = 0;
    int m_rfBandwidth = 0;
    float m_ring[kPreambleSamples]{};
    int m_pos = 0;
    int m_count = 0;
    double m_total = 0.0;
    double m_peakCorrOnes = 0.0;
    bool m_valid = false;
    float m_rssiDb = -120.0f;
    quint64 m_matches = 0;
    int m_cooldown = 0;
    int m_outputsSinceMatch = 0;
};

#endif // INCLUDE_RTLSDRADSB_RSSI_H
