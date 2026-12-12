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

#include "ampsvoice.h"

#include <algorithm>
#include <cmath>

#include "ampsfsk.h"
#include "ampsmessages.h"

namespace modemamps
{

namespace
{

const double kPi = 3.14159265358979323846;
const double kWindowSeconds = 1.0 / 15.0;
const int kHammingPoints = 256;
const double kNoiseHz = 5790.0;
const double kSatQuality = 0.85;
const double kSatLevelHigh = 0.50;          // to detect a SAT, relative to its deviation
const double kSatLevelLow = 0.35;           // to keep it
const double kSatFreqRatio = 2.0;           // the strongest 6 dB above the others
const int kSatDetectCount = 5;
const int kSatLostCount = 5;
const int kSatChangeCount = 5;
const double kSigQuality = 0.80;
const double kSigLevel = 0.20;              // relative to the FSK deviation
// 4 windows (267 ms): with 6 (400 ms, the whole flash, 553-A 2.6.4.4) a flash a little short or
// weak was missed
const int kSigDetectCount = 4;
const int kSigLostCount = 4;
// the fast detector
const double kFastWindowSeconds = 0.020;
const double kFastQuality = 0.70;
const double kFastLevel = 0.15;
const int kFastCount = 2;

// The amplitude of the frequency in the window: SDRangel's Goertzel over the window with the
// Hamming window, which takes the amplitude to 0.54 of it
double windowAmplitude(Goertzel& goertzel, const std::vector<float>& window, const std::vector<double>& hamming)
{
    const size_t length = window.size();

    goertzel.reset();
    for (size_t n = 0; n + 1 < length; n++) {
        goertzel.filter(window[n] * hamming[n * kHammingPoints / length]);
    }
    goertzel.goertzel(window[length - 1] * hamming[(length - 1) * kHammingPoints / length]);
    return goertzel.mag() / 0.54;
}

std::vector<double> hammingWindow()
{
    std::vector<double> h(kHammingPoints);

    for (int i = 0; i < kHammingPoints; i++) {
        h[static_cast<size_t>(i)] = 0.54 - 0.46 * std::cos(2.0 * kPi * i / kHammingPoints);
    }
    return h;
}

} // namespace

SatTone::SatTone(const AmpsAir& air, double sampleRate, int scc) :
    m_deviation(air.satDeviation),
    m_enabled(satFrequency(scc) > 0.0)
{
    if (m_enabled) {
        m_nco.setFreq(static_cast<Real>(satFrequency(scc)), static_cast<Real>(sampleRate));
    }
}

void SatTone::add(float* samples, int length)
{
    if (!m_enabled) {
        return;
    }

    for (int i = 0; i < length; i++) {
        samples[i] += static_cast<float>(m_nco.next() * m_deviation);
    }
}

SatDetector::SatDetector(const AmpsAir& air, double sampleRate) :
    m_satDeviation(air.satDeviation),
    m_fskDeviation(air.fskDeviation),
    m_window(static_cast<size_t>(sampleRate * kWindowSeconds + 0.5)),
    m_filled(0),
    m_hamming(hammingWindow()),
    m_goertzel{{Goertzel(satFrequency(0), static_cast<int>(sampleRate)), Goertzel(satFrequency(1), static_cast<int>(sampleRate)),
        Goertzel(satFrequency(2), static_cast<int>(sampleRate)), Goertzel(kNoiseHz, static_cast<int>(sampleRate)),
        Goertzel(air.signallingToneHz, static_cast<int>(sampleRate))}},
    m_state(-1),
    m_pending(-1),
    m_pendingCount(0),
    m_tone(false),
    m_toneCount(0),
    m_windowSeconds(static_cast<double>(m_window.size()) / sampleRate),
    m_windows(0),
    m_toneWindow(0)
{
}

void SatDetector::reset(bool keepSat)
{
    m_filled = 0;
    if (!keepSat) {
        m_state = -1;
    }
    m_pending = m_state;
    m_pendingCount = 0;
    m_tone = false;
    m_toneCount = 0;
}

void SatDetector::process(const float* samples, int length)
{
    for (int i = 0; i < length; i++)
    {
        m_window[m_filled++] = samples[i];
        if (m_filled == m_window.size())
        {
            m_filled = 0;
            decode();
        }
    }
}

double SatDetector::amplitude(Goertzel& goertzel)
{
    return windowAmplitude(goertzel, m_window, m_hamming);
}

void SatDetector::decode()
{
    double results[5];

    for (int i = 0; i < 5; i++) {
        results[i] = amplitude(m_goertzel[static_cast<size_t>(i)]);
    }

    // the SAT: the strongest of the three, 6 dB above the others
    double levels[3];
    int strongest = 0;
    double second = 0.0;

    for (int i = 0; i < 3; i++) {
        levels[i] = results[i] / m_satDeviation;
    }
    for (int i = 1; i < 3; i++)
    {
        if (levels[i] > levels[strongest]) {
            strongest = i;
        }
    }
    for (int i = 0; i < 3; i++)
    {
        if (i != strongest && levels[i] > second) {
            second = levels[i];
        }
    }
    const double satLevel = levels[strongest];
    const double noiseLevel = results[3] / m_satDeviation;
    const bool valid = satLevel >= second * kSatFreqRatio;
    double satQuality = (satLevel > noiseLevel && satLevel > 0.001) ? (satLevel - noiseLevel) / satLevel : 0.0;
    satQuality = std::max(satQuality, 0.0);

    int state = -1;
    if (valid && satQuality > kSatQuality && satLevel >= ((m_state < 0) ? kSatLevelHigh : kSatLevelLow)) {
        state = strongest;
    }

    if (m_state >= 0 && m_qualitySink) {
        m_qualitySink(satQuality);
    }

    // a new state counts after some windows of it
    if (state == m_pending) {
        m_pendingCount++;
    }
    else
    {
        m_pending = state;
        m_pendingCount = 1;
    }
    int required = 1;
    if (state < 0 && m_state >= 0) {
        required = kSatLostCount;
    } else if (state >= 0 && m_state < 0) {
        required = kSatDetectCount;
    } else if (state != m_state) {
        required = kSatChangeCount;
    }
    if (m_pendingCount >= required && state != m_state)
    {
        m_state = state;
        if (m_satSink) {
            m_satSink(state, (state >= 0) ? satQuality : 0.0);
        }
    }

    // the signalling tone
    const double sigLevel = results[4] / m_fskDeviation;
    double sigQuality = (results[4] > results[3] && results[4] > 0.001) ? (results[4] - results[3]) / results[4] : 0.0;
    sigQuality = std::max(sigQuality, 0.0);

    // the tone's length from the windows, not from the detection times (those are its length
    // minus 2 windows: a flash of 400 ms read 267 ms): the first window with it to the first without
    m_windows++;
    if (sigQuality > kSigQuality && sigLevel > kSigLevel)
    {
        if (!m_tone)
        {
            if (++m_toneCount >= kSigDetectCount)
            {
                m_tone = true;
                m_toneCount = 0;
                m_toneWindow = m_windows - static_cast<uint64_t>(kSigDetectCount - 1);
                if (m_toneSink) {
                    m_toneSink(true, sigQuality, 0.0);
                }
            }
        }
        else {
            m_toneCount = 0;
        }
    }
    else
    {
        if (m_tone)
        {
            if (++m_toneCount == kSigLostCount)
            {
                m_tone = false;
                m_toneCount = 0;
                const uint64_t offWindow = m_windows - static_cast<uint64_t>(kSigLostCount - 1);
                if (m_toneSink) {
                    m_toneSink(false, 0.0, static_cast<double>(offWindow - m_toneWindow) * m_windowSeconds);
                }
            }
        }
        else {
            m_toneCount = 0;
        }
    }
}

FastToneDetector::FastToneDetector(const AmpsAir& air, double sampleRate) :
    m_fskDeviation(air.fskDeviation),
    m_window(static_cast<size_t>(sampleRate * kFastWindowSeconds + 0.5)),
    m_filled(0),
    m_hamming(hammingWindow()),
    m_goertzel{{Goertzel(air.signallingToneHz, static_cast<int>(sampleRate)), Goertzel(kNoiseHz, static_cast<int>(sampleRate))}},
    m_tone(false),
    m_count(0)
{
}

void FastToneDetector::reset()
{
    m_filled = 0;
    m_tone = false;
    m_count = 0;
}

void FastToneDetector::process(const float* samples, int length)
{
    for (int i = 0; i < length; i++)
    {
        m_window[m_filled++] = samples[i];
        if (m_filled == m_window.size())
        {
            m_filled = 0;
            decode();
        }
    }
}

void FastToneDetector::decode()
{
    const double tone = windowAmplitude(m_goertzel[0], m_window, m_hamming);
    const double noise = windowAmplitude(m_goertzel[1], m_window, m_hamming);
    const double level = tone / m_fskDeviation;
    const double quality = (tone > noise && tone > 0.001) ? (tone - noise) / tone : 0.0;
    const bool seen = quality > kFastQuality && level > kFastLevel;

    if (seen == m_tone)
    {
        m_count = 0;
        return;
    }
    if (++m_count >= kFastCount)
    {
        m_tone = seen;
        m_count = 0;
        if (m_toneSink) {
            m_toneSink(m_tone);
        }
    }
}

} // namespace modemamps
