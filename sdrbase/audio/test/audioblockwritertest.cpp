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

// Self test of AudioBlockWriter, not built by default:
//   cmake --build <build dir> --target audioblockwritertest

#include <cstdio>
#include <vector>

#include "audio/audiofifo.h"
#include "audio/audioblockwriter.h"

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

static std::vector<AudioSample> ramp(int start, int count)
{
    std::vector<AudioSample> v(count);

    for (int i = 0; i < count; i++) {
        v[i] = AudioSample{(qint16) (start + i), (qint16) -(start + i)};
    }

    return v;
}

static std::vector<AudioSample> readAll(AudioFifo& fifo)
{
    std::vector<AudioSample> v(fifo.fill());

    if (!v.empty()) {
        v.resize(fifo.read(reinterpret_cast<quint8*>(v.data()), static_cast<uint32_t>(v.size())));
    }

    return v;
}

static bool isRamp(const std::vector<AudioSample>& v, int start)
{
    for (std::size_t i = 0; i < v.size(); i++)
    {
        if ((v[i].l != (qint16) (start + i)) || (v[i].r != (qint16) -(start + i))) {
            return false;
        }
    }

    return true;
}

// A default-constructed FIFO has no buffer: the writer must size it before any write
static void testSizedAtConstruction()
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 1.0);
    check(fifo.size() == 48000, "constructed: FIFO sized for 1 s at 48 kHz");
    check(writer.getSampleRate() == 48000, "constructed: rate 48000");

    std::vector<AudioSample> s = ramp(0, 960);
    writer.push(s.data(), (unsigned int) s.size());
    check(fifo.fill() == 960, "constructed: first 20 ms block written");
    check(writer.getDroppedSamples() == 0, "constructed: nothing dropped");

    AudioFifo fifo2;
    AudioBlockWriter writer2(&fifo2, 0.5, 24000);
    check(fifo2.size() == 12000, "constructed with 24 kHz: FIFO 0.5 s");
}

// One sample at a time: a block reaches the FIFO only when it is full (20 ms)
static void testBlocks()
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 1.0);

    for (int i = 0; i < 959; i++) {
        writer.push(AudioSample{(qint16) i, (qint16) -i});
    }

    check(fifo.fill() == 0, "blocks: 959 samples stay in the block");
    writer.push(AudioSample{959, -959});
    check(fifo.fill() == 960, "blocks: the 960th sample writes the block");
    check(isRamp(readAll(fifo), 0), "blocks: samples in order");
}

// An array push crosses block boundaries; flush writes the partial block
static void testArrayPushAndFlush()
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 1.0);
    std::vector<AudioSample> s = ramp(100, 2000);
    writer.push(s.data(), (unsigned int) s.size());
    check(fifo.fill() == 1920, "array: two full blocks written, 80 held");
    writer.flush();
    check(fifo.fill() == 2000, "array: flush writes the partial block");
    std::vector<AudioSample> out = readAll(fifo);
    check((out.size() == 2000) && isRamp(out, 100), "array: all samples in order");
    writer.flush();
    check(fifo.fill() == 0, "array: flush of an empty block writes nothing");
}

// discard drops the partial block only: the FIFO content and the rate stay
static void testDiscard()
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 1.0);
    std::vector<AudioSample> s = ramp(0, 1000);
    writer.push(s.data(), (unsigned int) s.size()); // 960 in the FIFO, 40 in the block
    writer.discard();
    writer.flush();
    check(fifo.fill() == 960, "discard: the partial block is not written");
    check((fifo.size() == 48000) && (writer.getSampleRate() == 48000), "discard: FIFO size and rate unchanged");
    s = ramp(2000, 960);
    writer.push(s.data(), (unsigned int) s.size());
    std::vector<AudioSample> out = readAll(fifo);
    check((out.size() == 1920) && isRamp(std::vector<AudioSample>(out.begin(), out.begin() + 960), 0)
        && isRamp(std::vector<AudioSample>(out.begin() + 960, out.end()), 2000), "discard: the next block is whole and new");
}

// An unchanged or invalid rate touches nothing; a changed rate resizes FIFO and block
static void testRateChanges()
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 1.0);
    std::vector<AudioSample> s = ramp(0, 1000);
    writer.push(s.data(), (unsigned int) s.size()); // 960 in the FIFO, 40 in the block

    check(!writer.setSampleRate(48000), "rate: unchanged rate returns false");
    check(fifo.fill() == 960, "rate: unchanged rate keeps the FIFO content");
    writer.flush();
    check(fifo.fill() == 1000, "rate: unchanged rate keeps the partial block");

    check(!writer.setSampleRate(0), "rate: 0 is refused");
    check(!writer.setSampleRate(-1), "rate: negative is refused");
    check((fifo.size() == 48000) && (fifo.fill() == 1000), "rate: invalid rate touches nothing");

    check(writer.setSampleRate(44100), "rate: changed rate returns true");
    check((fifo.size() == 44100) && (fifo.fill() == 0), "rate: FIFO resized (and emptied) for 44.1 kHz");
    check(writer.getSampleRate() == 44100, "rate: new rate kept");

    s = ramp(0, 882);
    writer.push(s.data(), 881);
    check(fifo.fill() == 0, "rate: block is 882 samples (20 ms) at 44.1 kHz");
    writer.push(s[881]);
    check(fifo.fill() == 882, "rate: full 882 block written");

    AudioFifo fifo2;
    AudioBlockWriter writer2(&fifo2, 250000.0 / 48000.0);
    check(fifo2.size() == 250000, "rate: 250000 frames at 48 kHz kept exactly");
}

// A full FIFO keeps its content; what does not fit is dropped and counted
static void testOverflow()
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 0.05); // 2400 samples at 48 kHz
    check(fifo.size() == 2400, "overflow: FIFO 2400");

    std::vector<AudioSample> s = ramp(0, 2880); // 3 blocks
    writer.push(s.data(), (unsigned int) s.size());
    check(fifo.fill() == 2400, "overflow: FIFO full");
    check(writer.getDroppedSamples() == 480, "overflow: 480 samples dropped and counted");
    check(fifo.getRefused() == 480, "overflow: the FIFO counts the 480 refused samples");

    s = ramp(5000, 960);
    writer.push(s.data(), (unsigned int) s.size());
    check(writer.getDroppedSamples() == 1440, "overflow: a block into a full FIFO is dropped");
    check(fifo.getRefused() == 1440, "overflow: the FIFO count follows");

    std::vector<AudioSample> out = readAll(fifo);
    check((out.size() == 2400) && isRamp(out, 0), "overflow: FIFO content kept, oldest first, not cleared");

    s = ramp(9000, 960);
    writer.push(s.data(), (unsigned int) s.size());
    check(fifo.fill() == 960, "overflow: writing again once there is room");
    check(writer.getDroppedSamples() == 1440, "overflow: no more drops");
    check(isRamp(readAll(fifo), 9000), "overflow: new block in order");
}

int main()
{
    testSizedAtConstruction();
    testBlocks();
    testArrayPushAndFlush();
    testDiscard();
    testRateChanges();
    testOverflow();
    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed == 0 ? 0 : 1;
}
