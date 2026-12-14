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

#include <cmath>
#include <cstdio>
#include <vector>

#include "calllistener.h"

using namespace modemcellular;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static const int kOut = 48000;

static std::vector<float> tone(double hz, double amplitude, int count, int first = 0)
{
    std::vector<float> v(static_cast<size_t>(count));
    for (int i = 0; i < count; i++) {
        v[static_cast<size_t>(i)] = static_cast<float>(amplitude * std::sin(2.0 * M_PI * hz * (first + i) / 8000.0));
    }
    return v;
}

// amplitude of a tone in one side of the stereo output (from frame `from` on), 0..1 of full scale
static double amplitude(const std::vector<int16_t>& stereo, int side, double hz, size_t from)
{
    double re = 0.0, im = 0.0;
    size_t n = 0;
    for (size_t f = from; 2 * f + 1 < stereo.size(); f++, n++)
    {
        const double v = stereo[2 * f + static_cast<size_t>(side)] / 32767.0;
        re += v * std::cos(2.0 * M_PI * hz * f / kOut);
        im += v * std::sin(2.0 * M_PI * hz * f / kOut);
    }
    return n ? 2.0 * std::sqrt(re * re + im * im) / n : 0.0;
}

// The speech of the call in blocks of 160 (as the channel hands it), 1 s; the phone at 1 kHz, the
// far end at 2 kHz, both at the reference (1.0)
static std::vector<int16_t> run(CallListener& l, double seconds)
{
    std::vector<int16_t> out;
    const int blocks = static_cast<int>(seconds * 50);
    for (int b = 0; b < blocks; b++)
    {
        const std::vector<float> a = tone(1000.0, 1.0, 160, b * 160);
        const std::vector<float> c = tone(2000.0, 1.0, 160, b * 160);
        l.fromPhone(a.data(), 160);
        l.toPhone(c.data(), 160);
        l.take(out);
    }
    return out;
}

static void testModes()
{
    const double ref = CallListener::kReferenceLevel;

    CallListener both(kOut);
    both.setMode(CallListener::Mode::Both);
    std::vector<int16_t> s = run(both, 1.0);
    CHECK(s.size() / 2 >= 47994 && s.size() / 2 <= 48006);       // 6 frames per call sample
    CHECK(std::fabs(amplitude(s, 0, 1000.0, 4800) - ref) < 0.01);   // the phone on the left
    CHECK(amplitude(s, 0, 2000.0, 4800) < 0.002);
    CHECK(std::fabs(amplitude(s, 1, 2000.0, 4800) - ref) < 0.01);   // the far end on the right
    CHECK(amplitude(s, 1, 1000.0, 4800) < 0.002);
    std::printf("both: %zu frames for 8000 call samples, left 1 kHz %.3f, right 2 kHz %.3f of full scale (reference %.3f)\n",
        s.size() / 2, amplitude(s, 0, 1000.0, 4800), amplitude(s, 1, 2000.0, 4800), ref);

    CallListener phone(kOut);
    phone.setMode(CallListener::Mode::FromPhone);
    s = run(phone, 1.0);
    for (int side = 0; side < 2; side++)
    {
        CHECK(std::fabs(amplitude(s, side, 1000.0, 4800) - ref) < 0.01);
        CHECK(amplitude(s, side, 2000.0, 4800) < 0.002);
    }

    CallListener far(kOut);
    far.setMode(CallListener::Mode::ToPhone);
    s = run(far, 1.0);
    for (int side = 0; side < 2; side++)
    {
        CHECK(std::fabs(amplitude(s, side, 2000.0, 4800) - ref) < 0.01);
        CHECK(amplitude(s, side, 1000.0, 4800) < 0.002);
    }

    CallListener off(kOut);
    CHECK(run(off, 1.0).empty());

    // the volume only lowers
    CallListener quiet(kOut);
    quiet.setMode(CallListener::Mode::Both);
    quiet.setVolumeDb(-6.0);
    s = run(quiet, 1.0);
    CHECK(std::fabs(amplitude(s, 0, 1000.0, 4800) - ref * 0.501) < 0.01);
    quiet.setVolumeDb(+6.0);
    s = run(quiet, 1.0);
    CHECK(std::fabs(amplitude(s, 0, 1000.0, 4800) - ref) < 0.01);
}

// One direction that stops does not hold the other up for more than 200 ms.
static void testOneDirection()
{
    CallListener l(kOut);
    l.setMode(CallListener::Mode::Both);
    std::vector<int16_t> out;
    for (int b = 0; b < 50; b++)
    {
        const std::vector<float> a = tone(1000.0, 1.0, 160, b * 160);
        l.fromPhone(a.data(), 160);
        l.take(out);
    }
    CHECK(out.size() / 2 >= 6 * (8000 - 1600 - 160) && out.size() / 2 <= 6 * 8000);
    CHECK(amplitude(out, 1, 1000.0, 4800) < 0.002);                // nothing on the far end's side
}

// The speaker's device changes its rate during a call: the call goes on at the new rate, at its
// speed (the 1 kHz tone stays 1 kHz), nothing dropped or played twice.
static void testOutputRate()
{
    const double ref = CallListener::kReferenceLevel;
    CallListener l(kOut);
    l.setMode(CallListener::Mode::FromPhone);
    std::vector<int16_t> before = run(l, 1.0);
    const size_t framesBefore = before.size() / 2;

    l.setOutputRate(44100);
    std::vector<int16_t> after;
    const int blocks = 50;
    for (int b = 0; b < blocks; b++)
    {
        const std::vector<float> a = tone(1000.0, 1.0, 160, (50 + b) * 160);
        l.fromPhone(a.data(), 160);
        l.toPhone(a.data(), 160);
        l.take(after);
    }
    const size_t framesAfter = after.size() / 2;
    // 1 s of the call at each rate (give or take the interpolator's few samples)
    CHECK(framesBefore > 48000 - 100 && framesBefore < 48000 + 100);
    CHECK(framesAfter > 44100 - 100 && framesAfter < 44100 + 100);

    // the tone at 1 kHz at the new rate, at the reference level
    double re = 0.0, im = 0.0;
    size_t n = 0;
    for (size_t f = 4410; 2 * f < after.size(); f++, n++)
    {
        const double v = after[2 * f] / 32767.0;
        re += v * std::cos(2.0 * M_PI * 1000.0 * f / 44100.0);
        im += v * std::sin(2.0 * M_PI * 1000.0 * f / 44100.0);
    }
    const double a = n ? 2.0 * std::sqrt(re * re + im * im) / n : 0.0;
    CHECK(std::fabs(a / ref - 1.0) < 0.05);

    // an unchanged rate changes nothing
    l.setOutputRate(44100);
    std::vector<int16_t> again = run(l, 0.2);
    CHECK(again.size() / 2 > 8820 - 100 && again.size() / 2 < 8820 + 100);
}

// Speech far above the reference (a phone shouting into the microphone): the speaker saturates at
// -1 dB of full scale, it does not wrap and never reaches full scale.
static void testSaturation()
{
    CallListener l(kOut);
    l.setMode(CallListener::Mode::Both);
    std::vector<int16_t> out;
    for (int b = 0; b < 25; b++)
    {
        const std::vector<float> a = tone(1000.0, 8.0, 160, b * 160);     // 2 x full scale on the speaker
        l.fromPhone(a.data(), 160);
        l.toPhone(a.data(), 160);
        l.take(out);
    }
    const int limit = static_cast<int>(std::lround(32767.0 * std::pow(10.0, -1.0 / 20.0)));
    int high = 0, low = 0;
    size_t wrapped = 0;
    for (size_t i = 2 * 480; i + 2 < out.size(); i++)
    {
        high = std::max(high, static_cast<int>(out[i]));
        low = std::min(low, static_cast<int>(out[i]));
        // the same side 1 frame on: a 1 kHz tone at 48 kHz moves by much less than half the range
        if (std::abs(static_cast<int>(out[i + 2]) - static_cast<int>(out[i])) > 32767) {
            wrapped++;
        }
    }
    CHECK(high == limit && low == -limit);
    CHECK(wrapped == 0);
}

int main()
{
    testModes();
    testOneDirection();
    testOutputRate();
    testSaturation();
    if (g_failures == 0) {
        std::printf("all call listener tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
