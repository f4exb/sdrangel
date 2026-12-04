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

// Self test of AudioFifoReader through AudioFifoMixer, in simulated time, not built by default:
//   cmake --build <build dir> --target audiofiforeadertest
// A producer writes at exactly the output rate, in 20 ms blocks or in 16384 frame bursts; the output reads 10 ms
// every 10 ms from a 250 ms sink buffer it keeps topped up, and may stop for a while (an output stall).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "audio/audiofifo.h"
#include "audio/audioblockwriter.h"
#include "audio/audiofiforeader.h"

static int s_passed = 0;
static int s_failed = 0;

static void check(bool ok, const char *what)
{
    if (ok) {
        s_passed++;
    } else {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

static const unsigned int kRate = 48000;

struct Run
{
    bool bursts = false;           // 16384 frame bursts written straight to the FIFO, else 20 ms blocks
    double fifoSeconds = 1.0;
    int64_t stallStartMs = -1;     // no stall when < 0
    int64_t stallMs = 0;
    int64_t restartMs = -1;        // the output restarts here (a new rate), none when < 0
    int64_t restartPauseMs = 0;    // the output is gone this long before the restart
    int64_t endMs = 60000;
};

struct Result
{
    double ppmBefore = 0.0;
    double ppmAfter = 0.0;
    unsigned int fillAfterResume = 0;   // FIFO fill 100 ms after the output resumed
    unsigned int mixedAfterResume = 0;  // frames mixed in the second after the resume
    unsigned int mixedTotal = 0;
    unsigned int stalls = 0;
    uint64_t refused = 0;
    double ppmMaxAfterResume = 0.0;     // largest ratio after the output resumed
    unsigned int fillAfterResume2s = 0; // FIFO fill 2 s after the resume
    unsigned int fillEnd = 0;
    unsigned int fillAfterRestart3s = 0;   // FIFO fill 3 s after the restart
    unsigned int mixedAfterRestart = 0;    // frames mixed in the 2 s after the restart
};

static Result run(const Run& p)
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, p.fifoSeconds, kRate);
    AudioFifoMixer mixer;
    mixer.setSampleRate(kRate);
    mixer.setSinkBuffer(kRate / 4); // 250 ms
    mixer.addFifo(&fifo);
    std::vector<int32_t> out(2 * kRate);
    std::vector<AudioSample> burst(16384, AudioSample{1000, -1000});
    unsigned int pending = 0;
    unsigned int sinkLevel = 0; // frames in the sink's 250 ms buffer
    Result r;
    int64_t resumeMs = p.stallStartMs + p.stallMs;

    for (int64_t t = 0; t <= p.endMs; t += 10)
    {
        if ((p.restartMs >= 0) && (t == p.restartMs + 20)) {
            fifo.clear(); // the producer applies the new rate: audio for the old one is dropped
        }

        if (p.bursts)
        {
            pending += kRate / 100;

            if (pending >= burst.size())
            {
                fifo.write(reinterpret_cast<const quint8*>(burst.data()), (uint32_t) burst.size());
                pending -= (unsigned int) burst.size();
            }
        }
        else
        {
            for (unsigned int i = 0; i < kRate / 100; i++) { // 10 ms of audio
                writer.push(AudioSample{1000, -1000});
            }
        }

        bool stalled = (p.stallStartMs >= 0) && (t >= p.stallStartMs) && (t < resumeMs);
        stalled = stalled || ((p.restartMs >= 0) && (t >= p.restartMs - p.restartPauseMs) && (t < p.restartMs));

        if (t == p.restartMs) // a new sink pulls at once, from an empty buffer
        {
            mixer.setSampleRate(kRate);
            sinkLevel = 0;
        }

        if (!stalled)
        {
            // the sink plays 10 ms of its buffer and tops the buffer up to 250 ms
            sinkLevel -= std::min(sinkLevel, kRate / 100);
            unsigned int k = std::min(mixer.available(t), kRate / 4 - sinkLevel);

            if (k > 0)
            {
                k = mixer.mix(out.data(), k);
                sinkLevel += k;
                r.mixedTotal += k;

                if ((p.stallStartMs >= 0) && (t >= resumeMs) && (t < resumeMs + 1000)) {
                    r.mixedAfterResume += k;
                }

                if ((p.restartMs >= 0) && (t >= p.restartMs) && (t < p.restartMs + 2000)) {
                    r.mixedAfterRestart += k;
                }
            }
        }

        if (t == p.stallStartMs - 1000) {
            r.ppmBefore = mixer.getReaders().front()->getRatioPPM();
        }

        if (t == resumeMs + 100) {
            r.fillAfterResume = fifo.fill();
        }

        if ((p.stallStartMs >= 0) && (t >= resumeMs)) {
            r.ppmMaxAfterResume = std::max(r.ppmMaxAfterResume, mixer.getReaders().front()->getRatioPPM());
        }

        if (t == resumeMs + 2000) {
            r.fillAfterResume2s = fifo.fill();
        }

        if ((p.restartMs >= 0) && (t == p.restartMs + 3000)) {
            r.fillAfterRestart3s = fifo.fill();
        }
    }

    r.fillEnd = fifo.fill();
    r.ppmAfter = mixer.getReaders().front()->getRatioPPM();
    r.stalls = mixer.getReaders().front()->getStalls();
    r.refused = fifo.getRefused();
    return r;
}

static void testStall(bool bursts)
{
    const char *name = bursts ? "16384 bursts" : "20 ms blocks";
    Run p;
    p.bursts = bursts;
    p.stallStartMs = 20000;
    p.stallMs = 3000;
    Result r = run(p);
    std::printf("stall, %s: ratio before %.0f ppm, at the end %.0f ppm, FIFO after the resume %u, mixed in the second after %u, stalls %u, refused %llu\n",
        name, r.ppmBefore, r.ppmAfter, r.fillAfterResume, r.mixedAfterResume, r.stalls, (unsigned long long) r.refused);
    char what[160];
    std::snprintf(what, sizeof(what), "stall, %s: the full FIFO refused audio (the test really overflows)", name);
    check(r.refused > kRate, what);
    std::snprintf(what, sizeof(what), "stall, %s: ratio near 0 before the stall", name);
    check(std::fabs(r.ppmBefore) < 300.0, what);
    std::snprintf(what, sizeof(what), "stall, %s: ratio near 0 at the end (refused audio counted as offered)", name);
    check(std::fabs(r.ppmAfter) < 300.0, what);
    // kept: reserve 50 ms + the largest write (+ 100 ms of writes); a full FIFO holds 1 s
    std::snprintf(what, sizeof(what), "stall, %s: piled up audio dropped at once (FIFO well under 1 s after the resume)", name);
    check(r.fillAfterResume < (bursts ? kRate * 6 / 10 : kRate / 4), what);
    std::snprintf(what, sizeof(what), "stall, %s: audio plays on in the second after the resume", name);
    check(r.mixedAfterResume >= kRate * 95 / 100, what);
    std::snprintf(what, sizeof(what), "stall, %s: the reader never ran dry", name);
    check(r.stalls == 0, what);
}

static void testClean(bool bursts)
{
    const char *name = bursts ? "16384 bursts" : "20 ms blocks";
    Run p;
    p.bursts = bursts;
    p.endMs = 40000;
    Result r = run(p);
    std::printf("clean, %s: ratio %.0f ppm, stalls %u, refused %llu\n", name, r.ppmAfter, r.stalls, (unsigned long long) r.refused);
    char what[160];
    std::snprintf(what, sizeof(what), "clean, %s: nothing refused, never dry, ratio near 0", name);
    check((r.refused == 0) && (r.stalls == 0) && (std::fabs(r.ppmAfter) < 300.0), what);
}

// A FIFO smaller than the start threshold fills up while the producer goes on offering: the reader must start
static void testStartWithFullFifo()
{
    Run p;
    p.fifoSeconds = 0.25;
    p.endMs = 5000;
    Result r = run(p);
    std::printf("small FIFO: mixed %u frames, refused %llu\n", r.mixedTotal, (unsigned long long) r.refused);
    check(r.refused > 0, "small FIFO: the FIFO filled up (the test really overflows)");
    check(r.mixedTotal >= 3 * kRate, "small FIFO: playback started and goes on");
}

// The output pauses shorter than a stall (as a loaded machine does at a start): the producer is on time, the FIFO
// holds that much more than its reserve. The reserve correction removes it slowly, and a little more never makes the
// ratio jump (reserve 50 ms: up to 100 ms over the reserve 100 ppm at most; beyond it the excess removed in a minute)
static void testExcess(int64_t pauseMs, double maxPpm, bool shrinks)
{
    Run p;
    p.stallStartMs = 15000;
    p.stallMs = pauseMs;
    p.endMs = 90000;
    Result r = run(p);
    std::printf("output pause %lld ms: largest ratio %.0f ppm, FIFO 2 s after %u, at the end %u, stalls %u\n",
        (long long) pauseMs, r.ppmMaxAfterResume, r.fillAfterResume2s, r.fillEnd, r.stalls);
    char what[160];
    std::snprintf(what, sizeof(what), "output pause %lld ms: ratio stays under %.0f ppm (no jump)", (long long) pauseMs, maxPpm);
    check(r.ppmMaxAfterResume < maxPpm, what);
    std::snprintf(what, sizeof(what), "output pause %lld ms: never dry, nothing refused", (long long) pauseMs);
    check((r.stalls == 0) && (r.refused == 0), what);

    if (shrinks)
    {
        std::snprintf(what, sizeof(what), "output pause %lld ms: the excess is being removed (40 ms less at the end)", (long long) pauseMs);
        check(r.fillEnd + kRate * 40 / 1000 < r.fillAfterResume2s, what);
    }
}

// The output restarts at a new rate after a pause; the new sink pulls at once, while the FIFO still holds what the
// producer wrote for the old output, which the producer drops 20 ms later. That old audio is not one write: the start
// amount and the reserve after the start stay as usual (it was the whole of it: 600 ms more latency, then dropped)
static void testRestartWithOldAudio()
{
    Run p;
    p.restartMs = 10000;
    p.restartPauseMs = 600;
    p.endMs = 15000;
    Result r = run(p);
    std::printf("restart with old audio in the FIFO: FIFO 3 s after %u, mixed in the 2 s after %u, stalls %u\n",
        r.fillAfterRestart3s, r.mixedAfterRestart, r.stalls);
    check(r.fillAfterRestart3s < kRate / 5, "restart with old audio: the reserve after the start stays as usual (under 200 ms)");
    check(r.mixedAfterRestart >= kRate * 3 / 2, "restart with old audio: playback starts again within 500 ms");
}

// The output starts again at another rate: audio written for the old rate is dropped, at the same rate it is kept
static void testRestartDropsOldRateAudio()
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 1.0, kRate);
    AudioFifoMixer mixer;
    mixer.setSampleRate(kRate);
    mixer.addFifo(&fifo);

    for (unsigned int i = 0; i < kRate / 5; i++) { // 200 ms
        writer.push(AudioSample{1000, -1000});
    }

    unsigned int before = fifo.fill();
    mixer.setSampleRate(kRate);
    unsigned int sameRate = fifo.fill();
    mixer.setSampleRate(11025);
    unsigned int newRate = fifo.fill();
    std::printf("restart: FIFO %u, after a start at the same rate %u, at another rate %u\n", before, sameRate, newRate);
    check((before > 0) && (sameRate == before), "restart at the same rate: the FIFO is kept");
    check(newRate == 0, "restart at another rate: the audio for the old rate is dropped");
}

int main()
{
    testStall(false);
    testStall(true);
    testClean(false);
    testClean(true);
    testStartWithFullFifo();
    testExcess(140, 1200.0, false); // the earlier step from 100 ppm to the full correction gave 2370 ppm here
    testExcess(300, 4000.0, true);  // and 4573 ppm here
    testRestartWithOldAudio();
    testRestartDropsOldRateAudio();
    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed == 0 ? 0 : 1;
}
