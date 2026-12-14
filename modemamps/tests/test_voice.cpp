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
#include <random>
#include <vector>

#include "ampsfsk.h"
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

static const double kRate = 48000.0;
static const int kWindow = 3200;            // 1/15 s
static const AmpsAir& kAmps = ampsAir(AmpsVariant::Amps);

struct Events
{
    std::vector<std::pair<int, int>> sat;   // (window, scc)
    std::vector<std::pair<int, bool>> tone; // (window, on)
    std::vector<double> toneLength;         // the length given with each tone event
    int window = 0;
};

// windows of the SAT of scc at level (of its deviation; scc -1 none), with the ST at toneLevel (of
// the FSK deviation), and noise of 300 Hz rms
static void feed(SatDetector& d, Events& e, int windows, int scc, double level, double toneLevel, std::mt19937& gen)
{
    static double t = 0.0;
    std::normal_distribution<double> noise(0.0, 300.0);
    std::vector<float> block(kWindow);
    SatTone sat(kAmps, kRate, scc);

    for (int w = 0; w < windows; w++)
    {
        for (int i = 0; i < kWindow; i++)
        {
            block[i] = static_cast<float>(noise(gen) + toneLevel * kAmps.fskDeviation * std::sin(2.0 * M_PI * kAmps.signallingToneHz * t));
            t += 1.0 / kRate;
        }
        std::vector<float> tone(kWindow, 0.0f);
        sat.add(tone.data(), kWindow);
        for (int i = 0; i < kWindow; i++) {
            block[i] += static_cast<float>(level) * tone[i];
        }
        d.process(block.data(), kWindow);
        e.window++;
    }
}

static SatDetector detector(Events& e)
{
    SatDetector d(kAmps, kRate);
    d.setSatSink([&e](int scc, double) { e.sat.push_back({e.window, scc}); });
    d.setToneSink([&e](bool on, double, double length) {
        e.tone.push_back({e.window, on});
        e.toneLength.push_back(length);
    });
    return d;
}

// Detected after 5 windows, a change of the colour code after 5, lost after 5
static void testSat()
{
    std::mt19937 gen(1);
    Events e;
    SatDetector d = detector(e);

    feed(d, e, 10, 1, 1.0, 0.0, gen);
    CHECK(e.sat.size() == 1 && e.sat[0].second == 1 && e.sat[0].first == 4);    // in the 5th window
    CHECK(d.sat() == 1);
    feed(d, e, 10, 2, 1.0, 0.0, gen);
    CHECK(e.sat.size() == 2 && e.sat[1].second == 2 && e.sat[1].first == 14);
    feed(d, e, 10, -1, 0.0, 0.0, gen);
    CHECK(e.sat.size() == 3 && e.sat[2].second == -1 && e.sat[2].first == 24);
    CHECK(d.sat() == -1);
}

// Hysteresis: at 0.4 of the deviation a SAT is not found, but one found is kept
static void testLevels()
{
    std::mt19937 gen(2);
    Events e;
    SatDetector d = detector(e);

    feed(d, e, 10, 0, 0.4, 0.0, gen);
    CHECK(e.sat.empty());
    feed(d, e, 10, 0, 1.0, 0.0, gen);
    CHECK(e.sat.size() == 1 && e.sat[0].second == 0);
    feed(d, e, 10, 0, 0.4, 0.0, gen);
    CHECK(e.sat.size() == 1 && d.sat() == 0);
    feed(d, e, 10, 0, 0.2, 0.0, gen);
    CHECK(e.sat.size() == 2 && e.sat[1].second == -1);
}

// The signalling tone: on after 4 windows, off after 4, its length the windows with it (10 of 1/15 s,
// not the 8 between the detections); at a tenth of the deviation not at all
static void testSignallingTone()
{
    std::mt19937 gen(3);
    Events e;
    SatDetector d = detector(e);

    feed(d, e, 3, 1, 1.0, 0.1, gen);
    feed(d, e, 10, 1, 1.0, 1.0, gen);
    CHECK(e.tone.size() == 1 && e.tone[0].second && e.tone[0].first == 6);
    CHECK(e.toneLength.size() == 1 && e.toneLength[0] == 0.0);
    CHECK(d.tone());
    feed(d, e, 10, 1, 1.0, 0.0, gen);
    CHECK(e.tone.size() == 2 && !e.tone[1].second && e.tone[1].first == 16);
    CHECK(e.toneLength.size() == 2 && std::fabs(e.toneLength[1] - 10.0 / 15.0) < 1e-3);
    CHECK(d.sat() == 1);                    // the SAT stays through the tone
}

// The fast detector: a tone starting at a random place is seen within 60 ms (2 windows of 20 ms after
// the one it starts in, which may count), lost within 60 ms of its end; the SAT and a tone at a tenth
// of the deviation are none (measured here: on 20-40 ms after the start, off 31-51 ms after the end)
static void testFastTone()
{
    std::mt19937 gen(4);
    std::normal_distribution<double> noise(0.0, 300.0);
    std::uniform_int_distribution<int> start(0, 959);   // within a window of 20 ms
    const int block = 48;                               // 1 ms

    for (int k = 0; k < 20; k++)
    {
        FastToneDetector d(kAmps, kRate);
        SatTone sat(kAmps, kRate, 0);
        std::vector<int> events;                        // the ms of each change
        int ms = 0;
        d.setToneSink([&events, &ms](bool) { events.push_back(ms); });
        const int toneStart = 200 + start(gen) / block; // ms
        const int toneEnd = toneStart + 400;
        std::vector<float> b(block);
        for (ms = 0; ms < 800; ms++)
        {
            std::fill(b.begin(), b.end(), 0.0f);
            sat.add(b.data(), block);
            for (int i = 0; i < block; i++)
            {
                const double t = (ms * block + i) / kRate;
                const bool on = ms >= toneStart && ms < toneEnd;
                b[i] += static_cast<float>(noise(gen) + (on ? 1.0 : 0.1) * kAmps.fskDeviation * std::sin(2.0 * M_PI * kAmps.signallingToneHz * t));
            }
            d.process(b.data(), block);
        }
        CHECK(events.size() == 2 && events[0] >= toneStart && events[0] <= toneStart + 60
            && events[1] >= toneEnd && events[1] <= toneEnd + 60);
    }
}

// 20 windows of the SAT of air (scc 1) and a tone of toneHz at the FSK deviation of the phone's system,
// and noise of 300 Hz rms, into the detectors of air: whether they found the SAT and the tone
struct Found
{
    bool sat = false;
    bool tone = false;
    bool fastTone = false;
};

static Found detect(const AmpsAir& air, double toneHz, double toneDeviation)
{
    std::mt19937 gen(5);
    std::normal_distribution<double> noise(0.0, 300.0);
    SatDetector d(air, kRate);
    FastToneDetector fast(air, kRate);
    SatTone sat(air, kRate, 1);
    Found found;
    std::vector<float> block(kWindow);

    d.setSatSink([&found](int scc, double) { found.sat = found.sat || scc == 1; });
    d.setToneSink([&found](bool on, double, double) { found.tone = found.tone || on; });
    fast.setToneSink([&found](bool on) { found.fastTone = found.fastTone || on; });
    for (int w = 0; w < 20; w++)
    {
        std::fill(block.begin(), block.end(), 0.0f);
        sat.add(block.data(), kWindow);
        for (int i = 0; i < kWindow; i++)
        {
            const double t = (w * kWindow + i) / kRate;
            block[i] += static_cast<float>(noise(gen) + toneDeviation * std::sin(2.0 * M_PI * toneHz * t));
        }
        d.process(block.data(), kWindow);
        fast.process(block.data(), kWindow);
    }
    return found;
}

// TACS: the SAT at 1.7 kHz deviation, the signalling tone at 8 kHz with the FSK at 6.4 kHz;
// the detectors of one system do not take the other's tone
static void testTacs()
{
    const AmpsAir& tacs = ampsAir(AmpsVariant::Tacs);
    const AmpsAir& jtacs = ampsAir(AmpsVariant::Jtacs);

    CHECK(tacs.satDeviation == 1700.0 && tacs.signallingToneHz == 8000.0 && tacs.fskDeviation == 6400.0);
    CHECK(jtacs.satDeviation == tacs.satDeviation && jtacs.signallingToneHz == tacs.signallingToneHz && jtacs.bitRate == tacs.bitRate);

    // the SAT's peak
    SatTone sat(tacs, kRate, 0);
    std::vector<float> b(4800, 0.0f);
    double peak = 0.0;
    sat.add(b.data(), 4800);
    for (float v : b) {
        peak = std::max(peak, static_cast<double>(std::fabs(v)));
    }
    CHECK(std::fabs(peak - 1700.0) < 5.0);

    Found f = detect(tacs, 8000.0, tacs.fskDeviation);
    CHECK(f.sat && f.tone && f.fastTone);
    f = detect(tacs, 10000.0, tacs.fskDeviation);
    CHECK(f.sat && !f.tone && !f.fastTone);
    f = detect(kAmps, 8000.0, kAmps.fskDeviation);
    CHECK(f.sat && !f.tone && !f.fastTone);
    f = detect(kAmps, 10000.0, kAmps.fskDeviation);
    CHECK(f.sat && f.tone && f.fastTone);
    // the tone at a fifth of the TACS deviation (the slow detector's level 0.2) and below
    f = detect(tacs, 8000.0, 0.3 * tacs.fskDeviation);
    CHECK(f.tone);
    f = detect(tacs, 8000.0, 0.1 * tacs.fskDeviation);
    CHECK(!f.tone && !f.fastTone);
}

int main()
{
    testSat();
    testLevels();
    testSignallingTone();
    testFastTone();
    testTacs();

    if (g_failures == 0) {
        std::printf("all voice channel tone tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
