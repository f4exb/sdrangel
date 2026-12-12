///////////////////////////////////////////////////////////////////////////////////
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

#include <cmath>
#include <cstdio>
#include <vector>

#include "ampsspeech.h"
#include "ampsvoice.h"

using namespace modemamps;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static const double kPi = 3.14159265358979323846;
static const double kRate = 48000.0;
static const AmpsAir& kAmps = ampsAir(AmpsVariant::Amps);

// the amplitude of a frequency in the second half of x
static double amplitude(const std::vector<float>& x, double hz, double rate)
{
    double re = 0.0, im = 0.0;
    const size_t from = x.size() / 2;

    for (size_t i = from; i < x.size(); i++)
    {
        re += x[i] * std::cos(2.0 * kPi * hz * i / rate);
        im += x[i] * std::sin(2.0 * kPi * hz * i / rate);
    }
    return 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(x.size() - from);
}

// one second of a 1 kHz tone of level (1.0 = the speech deviation, AMPS 2.9 kHz) with the SAT, through
// the receiver
static std::vector<float> receive(double level, const AmpsAir& air = kAmps)
{
    AmpsRxSpeech rx(air, kRate);
    SatTone sat(air, kRate, 1);
    std::vector<float> out;
    std::vector<float> block(480);
    int n = 0;

    rx.setSink([&out](float* s, int count) { out.insert(out.end(), s, s + count); });
    for (int b = 0; b < 100; b++)
    {
        for (auto& v : block) {
            v = static_cast<float>(level * air.speechDeviation * std::sin(2.0 * kPi * 1000.0 * n++ / kRate));
        }
        sat.add(block.data(), 480);
        rx.process(block.data(), 480);
    }
    return out;
}

// From the radio: the speech level stays (the de-emphasis and the expander are neutral at 1 kHz and
// 1.0), the SAT is gone, below the gate nothing
static void testReceive()
{
    const std::vector<float> out = receive(1.0);

    CHECK(out.size() == 8000);
    const double a = amplitude(out, 1000.0, 8000.0);
    CHECK(a > 0.85 && a < 1.15);
    CHECK(amplitude(out, 2000.0, 8000.0) < 0.02);       // 6 kHz would fold to 2 kHz

    const std::vector<float> quiet = receive(0.05);
    CHECK(amplitude(quiet, 1000.0, 8000.0) < 0.01);
}

// The meter of the phone's audio measures before the noise gate: a 1 kHz at 0.22, 0.18 and 0.05
// (the last under the gate 0.10, zeros for the call) each at its own level as sent, -16.2, -17.9
// and -29.0 dB rms (the de-emphasis is neutral at 1 kHz)
static void testMeterQuiet()
{
    double previousDb = 100.0;

    for (double level : {0.22, 0.18, 0.05})
    {
        AmpsRxSpeech rx(kAmps, kRate);
        modemcellular::SpeechMeter meter(kAmps.voiceMaxDeviation / kAmps.speechDeviation);
        std::vector<float> block(480);
        int n = 0;

        rx.setMeter(&meter);
        for (int b = 0; b < 100; b++)
        {
            for (auto& v : block) {
                v = static_cast<float>(level * kAmps.speechDeviation * std::sin(2.0 * kPi * 1000.0 * n++ / kRate));
            }
            rx.process(block.data(), 480);
        }
        const modemcellular::SpeechStats s = meter.call();
        const double expectedDb = 20.0 * std::log10(level / std::sqrt(2.0));
        std::printf("meter at %.2f: %.1f dB rms (expected %.1f)\n", level, s.levelDb(), expectedDb);
        CHECK(s.samples > 0 && std::fabs(s.levelDb() - expectedDb) < 0.7 && s.levelDb() < previousDb);
        CHECK(s.bandsDb()[2] > -3.0);                       // the 800-1200 Hz band holds it
        previousDb = s.levelDb();
    }
}

// one second of the call's 1 kHz at level towards the radio
static std::vector<float> transmit(double level, double hz, AmpsTxSpeech& tx)
{
    int n = 0;
    std::vector<float> out(48000);

    tx.setPull([&](float* s, int count) {
        for (int i = 0; i < count; i++) {
            s[i] = static_cast<float>(level * std::sin(2.0 * kPi * hz * n++ / 8000.0));
        }
    });
    for (int b = 0; b < 100; b++) {
        tx.generate(out.data() + b * 480, 480);
    }
    return out;
}

// Towards the radio: +3 dB, the compressor, the pre-emphasis; a loud tone held at 12 kHz
static void testTransmit()
{
    AmpsTxSpeech tx(kAmps, kRate);
    const std::vector<float> out = transmit(1.0, 1000.0, tx);
    const double a = amplitude(out, 1000.0, kRate) / kAmps.speechDeviation;
    // +3 dB and the 2:1 compressor: 1.414^0.5 = 1.189; the shelf (318.3 us to 2 kHz) is 2.13 at
    // 1 kHz, halved 1.066 (a scale of 0.5 takes 2.0 out): 1.267
    const double expected = std::sqrt(std::pow(10.0, kAmps.txGainDb / 20.0)) * 1.066;

    CHECK(std::fabs(a / expected - 1.0) < 0.03);
    CHECK(tx.limited() == 0);

    AmpsTxSpeech loud(kAmps, kRate);
    const std::vector<float> l = transmit(20.0, 3000.0, loud);
    double peak = 0.0;
    for (float v : l) {
        peak = std::max(peak, static_cast<double>(std::fabs(v)));
    }
    CHECK(peak <= kAmps.voiceMaxDeviation + 1.0 && peak > 0.9 * kAmps.voiceMaxDeviation);
    CHECK(loud.limited() > 0);
}

// TACS: the speech level 2.3 kHz both ways; towards the radio no gain and a plain
// compressor (neutral at 1.0), the shelf's 1.066 at 1 kHz; the voice held at 9.5 kHz less the SAT
static void testTacs()
{
    const AmpsAir& tacs = ampsAir(AmpsVariant::Tacs);

    CHECK(tacs.speechDeviation == 2300.0 && tacs.voiceMaxDeviation == 7800.0 && tacs.txGainDb == 0.0 && !tacs.txCompressorShaping);

    const std::vector<float> in = receive(1.0, tacs);
    const double r = amplitude(in, 1000.0, 8000.0);
    CHECK(r > 0.85 && r < 1.15);
    CHECK(amplitude(in, 2000.0, 8000.0) < 0.02);

    AmpsTxSpeech tx(tacs, kRate);
    const std::vector<float> out = transmit(1.0, 1000.0, tx);
    const double a = amplitude(out, 1000.0, kRate) / tacs.speechDeviation;
    CHECK(std::fabs(a / 1.066 - 1.0) < 0.03);
    CHECK(tx.limited() == 0);

    AmpsTxSpeech loud(tacs, kRate);
    const std::vector<float> l = transmit(20.0, 3000.0, loud);
    double peak = 0.0;
    for (float v : l) {
        peak = std::max(peak, static_cast<double>(std::fabs(v)));
    }
    CHECK(peak <= 7800.0 + 1.0 && peak > 0.9 * 7800.0);
    CHECK(loud.limited() > 0);
}

int main()
{
    testReceive();
    testMeterQuiet();
    testTransmit();
    testTacs();

    if (g_failures == 0) {
        std::printf("all speech tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
