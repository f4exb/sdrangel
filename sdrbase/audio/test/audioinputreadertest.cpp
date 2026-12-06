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

// Self test of AudioInputReader (simulated time), not built by default:
//   cmake --build <build dir> --target audioinputreadertest
// Every sample the producer writes carries its index (a label that is never zero), so each replay, drop and zero
// fill on the consumer's side is seen exactly. The legacy modulator read path is run through the same checker as a
// negative control: it must fail, which shows that the checker finds replays.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <random>
#include <utility>
#include <vector>

#include "audio/audiofifo.h"
#include "audio/audioinputreader.h"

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

// Label of sample i (from 0): l in 1..32767, r from 1 up: never the zero sample
static AudioSample label(uint64_t i)
{
    return AudioSample{(qint16) (1 + (i % 32767)), (qint16) (1 + (i / 32767))};
}

static bool isZero(const AudioSample& s)
{
    return (s.l == 0) && (s.r == 0);
}

static uint64_t labelIndex(const AudioSample& s)
{
    return (uint64_t) (s.r - 1) * 32767 + (uint64_t) (s.l - 1);
}

// The modulator read path before AudioInputReader (AMModSource, same in NFM, SSB, WFM): the negative control
class LegacyReader
{
public:
    explicit LegacyReader(AudioFifo *fifo) : m_fifo(fifo), m_buffer(24000), m_bufferFill(0), m_readBuffer(24000), m_readBufferFill(0) {}

    void readFifo()
    {
        unsigned int nbRead;

        while ((nbRead = m_fifo->read(reinterpret_cast<quint8*>(&m_readBuffer[m_readBufferFill]), 4096)) != 0)
        {
            if (m_readBufferFill + nbRead + 4096 < m_readBuffer.size()) {
                m_readBufferFill += nbRead;
            }
        }
    }

    void prefetch(unsigned int nbSamples)
    {
        if (nbSamples > m_buffer.size()) {
            m_buffer.resize(nbSamples);
        }

        std::copy(&m_readBuffer[0], &m_readBuffer[nbSamples], &m_buffer[0]);
        m_bufferFill = 0;

        if (m_readBufferFill > nbSamples)
        {
            std::copy(&m_readBuffer[nbSamples], &m_readBuffer[m_readBufferFill], &m_readBuffer[0]);
            m_readBufferFill = m_readBufferFill - nbSamples;
        }
    }

    AudioSample next() { return m_buffer[m_bufferFill++]; }

private:
    AudioFifo *m_fifo;
    AudioVector m_buffer;
    unsigned int m_bufferFill;
    AudioVector m_readBuffer;
    unsigned int m_readBufferFill;
};

struct SimConfig
{
    int micRate = 48000;
    double producerPpm = 0.0;           //!< producer clock offset
    unsigned int producerChunk = 1024;  //!< samples per FIFO write
    double channelRate = 62500.0;       //!< consumer: channel samples per second
    unsigned int blockChannel = 3125;   //!< channel samples per block (50 ms at 62.5 kS/s)
    double seconds = 10.0;
    double pauseAt = -1.0, pauseFor = 0.0;       //!< producer writes nothing
    double stallAt = -1.0, stallFor = 0.0;       //!< the slot (readFifo) does not run
    double stopAt = -1.0, stopFor = 0.0;         //!< the consumer does not run (transmission stopped)
    bool legacyPrefetch = false;                 //!< truncated request, as the legacy modulators
    double jitter = 0.0;                         //!< each chunk reaches the FIFO up to this late (uniform), in order
    double startPhase = 0.0;                     //!< the consumer's first block, s after the start
    double consumerJitter = 0.0;                 //!< each block runs up to this late (uniform)
    unsigned int splitEvery = 0;                 //!< every n-th block is prefetched in two pieces (0: never)
    unsigned int splitPiece = 7;                 //!< the first piece
    double slotPeriod = 0.0;                     //!< readFifo() only this often (0: every step)
    bool framePrefetch = false;                  //!< exactly the block is asked (a codec frame read at once)
    unsigned int seed = 1;
    // Start-up: the reader hands out nothing until the request plus its reserve (largest chunk + 10 ms) is there:
    // zeros and latency are counted from 1 s on
    double countFrom = 1.0;
};

struct SimResult
{
    uint64_t produced = 0;
    uint64_t consumed = 0;      //!< samples taken by the consumer (labels and zeros)
    uint64_t zeros = 0;
    uint64_t zerosLate = 0;     //!< from countFrom on (start-up excluded)
    uint64_t replays = 0;       //!< a label not above the last one: played again
    uint64_t skipped = 0;       //!< labels never played (dropped)
    uint64_t maxLatency = 0;    //!< produced - last label consumed, after each block, from countFrom on
    double lastZeroTime = -1.0; //!< when the last zero was returned
    long firstAgeAfterRestart = -1; //!< newest produced - first label played after the consumer restarts
};

template <class Reader>
static SimResult simulate(Reader& reader, AudioFifo& fifo, const SimConfig& c)
{
    SimResult r;
    const double step = 0.001; // 1 ms
    const double producerRate = c.micRate * (1.0 + c.producerPpm * 1e-6);
    const double ratio = c.micRate / c.channelRate; // mic samples consumed per channel sample
    const double blockPeriod = c.blockChannel / c.channelRate;
    double producerAcc = 0.0;
    double consumeAcc = 0.0;
    double nextBlock = c.startPhase;
    bool havePlayed = false;
    uint64_t last = 0;
    bool wasStopped = false;
    std::vector<AudioSample> chunk(c.producerChunk);
    std::mt19937 rng(c.seed);
    std::uniform_real_distribution<double> late(0.0, c.jitter);
    std::uniform_real_distribution<double> blockLate(0.0, c.consumerJitter);
    double curBlockLate = 0.0;
    unsigned int blockCount = 0;
    double nextSlot = 0.0;
    std::deque<std::pair<double, uint64_t>> pending; // chunks captured, not yet in the FIFO: (due time, first label)
    uint64_t captured = 0;

    for (double t = 0.0; t < c.seconds; t += step)
    {
        const bool paused = (c.pauseAt >= 0.0) && (t >= c.pauseAt) && (t < c.pauseAt + c.pauseFor);
        const bool stalled = (c.stallAt >= 0.0) && (t >= c.stallAt) && (t < c.stallAt + c.stallFor);
        const bool stopped = (c.stopAt >= 0.0) && (t >= c.stopAt) && (t < c.stopAt + c.stopFor);

        if (!paused)
        {
            producerAcc += producerRate * step;

            while (producerAcc >= c.producerChunk)
            {
                const double due = std::max(t + (c.jitter > 0.0 ? late(rng) : 0.0), pending.empty() ? 0.0 : pending.back().first);
                pending.emplace_back(due, captured);
                captured += c.producerChunk;
                producerAcc -= c.producerChunk;
            }
        }

        while (!pending.empty() && (pending.front().first <= t + 1e-9))
        {
            for (unsigned int i = 0; i < c.producerChunk; i++) {
                chunk[i] = label(pending.front().second + i);
            }

            // The FIFO keeps what fits (the device side): what it refuses is lost before the reader
            uint32_t written = fifo.write(reinterpret_cast<const quint8*>(chunk.data()), c.producerChunk);
            r.produced += c.producerChunk;
            (void) written;
            pending.pop_front();
        }

        if (!stalled && ((c.slotPeriod <= 0.0) || (t >= nextSlot)))
        {
            reader.readFifo();
            nextSlot = t + c.slotPeriod;
        }

        if (stopped)
        {
            wasStopped = true;
            nextBlock = t + step;
            continue;
        }

        while (t >= nextBlock + curBlockLate)
        {
            const double need = c.blockChannel * ratio;
            consumeAcc += need;
            const unsigned int n = (unsigned int) consumeAcc;
            consumeAcc -= n;
            bool first = wasStopped;
            // Every splitEvery-th block comes in two pieces: splitPiece samples first, then the rest
            const bool split = (c.splitEvery > 0) && ((blockCount++ % c.splitEvery) == 0) && (c.splitPiece < n);
            const unsigned int pieceEnd = split ? c.splitPiece : n;
            reader.prefetch(c.legacyPrefetch ? (unsigned int) need :
                (split ? c.splitPiece + 1 : (c.framePrefetch ? n : (unsigned int) std::ceil(need) + 1)));

            for (unsigned int i = 0; i < n; i++)
            {
                if (split && (i == pieceEnd)) {
                    reader.prefetch(n - pieceEnd + 1);
                }

                AudioSample s = reader.next();
                r.consumed++;

                if (isZero(s))
                {
                    r.zeros++;
                    r.lastZeroTime = t;
                    if (t >= c.countFrom) {
                        r.zerosLate++;
                    }
                    continue;
                }

                uint64_t k = labelIndex(s);

                if (first)
                {
                    r.firstAgeAfterRestart = (long) (r.produced - 1 - k);
                    first = false;
                    wasStopped = false;
                }

                if (havePlayed && (k <= last)) {
                    r.replays++;
                    continue;
                }

                if (havePlayed) {
                    r.skipped += k - last - 1;
                } else {
                    r.skipped += k;
                }

                last = k;
                havePlayed = true;
            }

            if (havePlayed && (t >= c.countFrom)) {
                r.maxLatency = std::max<uint64_t>(r.maxLatency, r.produced - 1 - last);
            }

            nextBlock += blockPeriod;
            curBlockLate = c.consumerJitter > 0.0 ? blockLate(rng) : 0.0;
        }
    }

    return r;
}

// Labels first .. first + count - 1 into the FIFO in chunks, each read by readFifo() when readEach: the reader sees
// chunks of that size (its reserve is the largest chunk + 10 ms)
static void writeChunks(AudioFifo& fifo, AudioInputReader& reader, unsigned int first, unsigned int count,
    unsigned int chunk, bool readEach)
{
    std::vector<AudioSample> v(chunk);

    for (unsigned int done = 0; done < count; done += chunk)
    {
        const unsigned int n = std::min(chunk, count - done);

        for (unsigned int i = 0; i < n; i++) {
            v[i] = label(first + done + i);
        }

        fifo.write(reinterpret_cast<const quint8*>(v.data()), n);

        if (readEach) {
            reader.readFifo();
        }
    }
}

static void testConstruction()
{
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    check(fifo.size() == 12000, "constructed: FIFO 250 ms at 48 kHz");
    check(reader.getInputSampleRate() == 48000, "constructed: rate 48000");
    check((reader.getUnderrunSamples() == 0) && (reader.getTrimmedSamples() == 0) && (reader.getOverflowSamples() == 0),
        "constructed: counters zero");
    reader.prefetch(100);
    check(reader.remaining() == 0, "constructed: nothing to read");
    AudioSample s = reader.next();
    check(isZero(s), "constructed: next() of an empty block is zero");
    reader.prefetch(100);
    check(reader.getUnderrunSamples() == 1, "constructed: the zero is counted at the next prefetch");
}

static void testBlock()
{
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    writeChunks(fifo, reader, 0, 1000, 100, true); // chunks of 100: reserve 580
    check(fifo.fill() == 0, "block: readFifo empties the FIFO");
    reader.prefetch(300);
    check(reader.remaining() == 300, "block: 300 + reserve there: 300 prepared");
    bool ok = true;

    for (unsigned int i = 0; i < 200; i++) {
        ok = ok && (labelIndex(reader.next()) == i);
    }

    check(ok, "block: first 200 in order");
    reader.prefetch(300); // 100 unused kept first, 200 more
    check(reader.remaining() == 300, "block: unused rest kept and topped up to 300");

    for (unsigned int i = 200; i < 500; i++) {
        ok = ok && (labelIndex(reader.next()) == i);
    }

    check(ok, "block: rest then new samples, in order");
    check(isZero(reader.next()), "block: used up: zero, not an old sample");
    reader.prefetch(10000); // 500 left in the read buffer
    check(reader.remaining() == 500, "block: a larger request takes what is there");
    check(reader.getUnderrunSamples() == 1, "block: one zero counted");

    for (unsigned int i = 500; i < 1000; i++) {
        ok = ok && (labelIndex(reader.next()) == i);
    }

    check(ok, "block: all 1000 in order, each once");

    // Large request after a stall: the block grows, nothing is read past what is there
    std::vector<AudioSample> w(4000);

    for (unsigned int k = 0; k < 6; k++)
    {
        for (unsigned int i = 0; i < w.size(); i++) {
            w[i] = label(1000 + k * 4000 + i);
        }

        fifo.write(reinterpret_cast<const quint8*>(w.data()), 4000);
        reader.readFifo();
    }

    reader.prefetch(30720); // 0.64 s at 48 kHz
    check(reader.remaining() == 24000, "block: 0.64 s request: the 24000 there, no more");
}

static void testDrainsFifoInPrefetch()
{
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    std::vector<AudioSample> v(960);

    for (unsigned int i = 0; i < v.size(); i++) {
        v[i] = label(i);
    }

    fifo.write(reinterpret_cast<const quint8*>(v.data()), 960);
    reader.prefetch(400); // no readFifo (the slot is late)
    check(fifo.fill() == 0, "prefetch: reads the FIFO itself");
    check(reader.remaining() == 0, "start: nothing before the request + reserve (one chunk of 960 + 480) is there");
    writeChunks(fifo, reader, 960, 960, 960, false);
    reader.prefetch(400);
    check(reader.remaining() == 400, "start: request + reserve there: handed out");
    bool ok = true;

    for (unsigned int i = 0; i < 400; i++) {
        ok = ok && (labelIndex(reader.next()) == i);
    }

    check(ok, "start: from the oldest, in order");
    reader.prefetch(1520); // the rest: 1520
    check(reader.remaining() == 1520, "start: then what is there");

    for (unsigned int i = 0; i < 1520; i++) {
        reader.next();
    }

    reader.next(); // one zero: a late chunk, not starved
    reader.prefetch(100);
    writeChunks(fifo, reader, 1920, 10, 10, true); // 10 come: handed out (no reserve wait)
    reader.prefetch(100);
    check(reader.remaining() == 10, "late chunk: what comes is handed out at once");

    for (unsigned int i = 0; i < 10 + 1441; i++) { // then zero filled for longer than the reserve (1440)
        reader.next();
    }

    reader.prefetch(100);
    check(reader.remaining() == 0, "starved: refilling again");
    writeChunks(fifo, reader, 1930, 960, 960, true);
    reader.prefetch(100);
    check(reader.remaining() == 0, "starved: 960 < 100 + reserve 1440");
    writeChunks(fifo, reader, 2890, 960, 960, true);
    reader.prefetch(100);
    check((reader.remaining() == 100) && (labelIndex(reader.next()) == 1930), "starved: then from the oldest that came");

    // A large request while refilling counts as 100 ms: request + reserve stays below the latency limit
    reader.clear();
    writeChunks(fifo, reader, 0, 4800 + 1440, 960, true);
    reader.prefetch(20000);
    check(reader.remaining() == 4800 + 1440, "refilling: a 0.4 s request is served once 100 ms + reserve are there");
    check(reader.getTrimmedSamples() == 0, "refilling: nothing trimmed");
}

static void testRateAndClear()
{
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    std::vector<AudioSample> v(2000);

    for (unsigned int i = 0; i < v.size(); i++) {
        v[i] = label(i);
    }

    writeChunks(fifo, reader, 0, 1000, 100, true);
    fifo.write(reinterpret_cast<const quint8*>(v.data() + 1000), 500);
    reader.prefetch(100); // a chunk of 500: reserve 980
    check(!reader.setInputSampleRate(48000), "rate: unchanged rate returns false");
    check((reader.remaining() == 100) && (fifo.fill() == 0), "rate: unchanged rate keeps the block");
    reader.prefetch(1500);
    check(reader.remaining() == 1500, "rate: unchanged rate keeps the read buffer");
    check(!reader.setInputSampleRate(0) && !reader.setInputSampleRate(-1), "rate: invalid rates refused");
    fifo.write(reinterpret_cast<const quint8*>(v.data() + 1500), 500);
    check(reader.setInputSampleRate(44100), "rate: changed rate returns true");
    check((fifo.size() == 11025) && (fifo.fill() == 0), "rate: FIFO 250 ms at 44.1 kHz, emptied");
    check(reader.remaining() == 0, "rate: block emptied");
    reader.prefetch(100);
    check(reader.remaining() == 0, "rate: read buffer emptied");
    check(reader.getInputSampleRate() == 44100, "rate: new rate kept");

    fifo.write(reinterpret_cast<const quint8*>(v.data()), 1000);
    reader.readFifo();
    fifo.write(reinterpret_cast<const quint8*>(v.data()), 300);
    reader.prefetch(200);
    reader.clear();
    check((fifo.fill() == 0) && (reader.remaining() == 0), "clear: FIFO and block emptied");
    reader.prefetch(1000);
    check(reader.remaining() == 0, "clear: read buffer emptied");
}

static void testSteady(unsigned int chunk, unsigned int blockChannel, const char *name)
{
    char what[200];
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    SimConfig c;
    c.producerChunk = chunk;
    c.blockChannel = blockChannel;
    c.seconds = 60.0;
    SimResult r = simulate(reader, fifo, c);
    std::snprintf(what, sizeof(what), "%s: no replay (%llu)", name, (unsigned long long) r.replays);
    check(r.replays == 0, what);
    std::snprintf(what, sizeof(what), "%s: nothing skipped (%llu)", name, (unsigned long long) r.skipped);
    check(r.skipped == 0, what);
    std::printf("%s: start-up zero fill %llu samples, the last at %.3f s\n", name, (unsigned long long) r.zeros, r.lastZeroTime);
    std::snprintf(what, sizeof(what), "%s: no zero after start-up (%llu)", name, (unsigned long long) r.zerosLate);
    check(r.zerosLate == 0, what);
    std::snprintf(what, sizeof(what), "%s: start-up zero fill <= 150 ms + chunk (%llu)", name, (unsigned long long) r.zeros);
    check(r.zeros <= 7200 + chunk, what);
    std::snprintf(what, sizeof(what), "%s: zeros = underrun counter (%llu, %llu)", name, (unsigned long long) r.zeros,
        (unsigned long long) reader.getUnderrunSamples());
    check(r.zeros == reader.getUnderrunSamples(), what);
    std::snprintf(what, sizeof(what), "%s: latency <= chunk + block + reserve + 2 ms (%llu)", name, (unsigned long long) r.maxLatency);
    check(r.maxLatency <= chunk + (uint64_t) std::ceil(blockChannel * 48000.0 / 62500.0) + std::min(chunk + 480, 4800U) + 96, what);
    check((reader.getTrimmedSamples() == 0) && (reader.getOverflowSamples() == 0), "steady: nothing trimmed or dropped");
}

static void testDrift(double ppm)
{
    char what[200];
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    SimConfig c;
    c.producerPpm = ppm;
    c.seconds = 600.0;
    SimResult r = simulate(reader, fifo, c);
    std::snprintf(what, sizeof(what), "drift %+.0f ppm: no replay (%llu)", ppm, (unsigned long long) r.replays);
    check(r.replays == 0, what);
    std::snprintf(what, sizeof(what), "drift %+.0f ppm: skipped = trimmed (%llu, %llu)", ppm, (unsigned long long) r.skipped,
        (unsigned long long) reader.getTrimmedSamples());
    check(r.skipped == reader.getTrimmedSamples(), what);
    std::snprintf(what, sizeof(what), "drift %+.0f ppm: zeros = underrun counter (%llu, %llu)", ppm, (unsigned long long) r.zeros,
        (unsigned long long) reader.getUnderrunSamples());
    check(r.zeros == reader.getUnderrunSamples(), what);
    std::snprintf(what, sizeof(what), "drift %+.0f ppm: latency bounded <= 200 ms + block + chunk (%llu)", ppm,
        (unsigned long long) r.maxLatency);
    check(r.maxLatency <= 9600 + 2400 + 1024 + 96, what);

    if (ppm > 0)
    {
        // 600 s x 48 samples/s: trims of 150 ms each, about every 150 s
        std::snprintf(what, sizeof(what), "drift %+.0f ppm: trimmed about the excess (%llu)", ppm,
            (unsigned long long) reader.getTrimmedSamples());
        check((reader.getTrimmedSamples() > 14400) && (reader.getTrimmedSamples() <= 28800), what);
        check(r.zerosLate == 0, "drift +: no zero fill");
    }
    else
    {
        std::snprintf(what, sizeof(what), "drift %+.0f ppm: zero fill about the shortfall (%llu)", ppm,
            (unsigned long long) r.zerosLate);
        check((r.zerosLate > 24000) && (r.zerosLate < 33000), what);
        check(reader.getTrimmedSamples() == 0, "drift -: nothing trimmed");
    }
}

static void testPause()
{
    char what[200];
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    SimConfig c;
    c.seconds = 14.0;
    c.pauseAt = 8.0;
    c.pauseFor = 1.0;
    SimResult r = simulate(reader, fifo, c);
    check((r.replays == 0) && (r.skipped == 0), "pause: no replay, nothing skipped");
    std::snprintf(what, sizeof(what), "pause: 1 s of zeros (%llu), counted (%llu)", (unsigned long long) r.zerosLate,
        (unsigned long long) reader.getUnderrunSamples());
    check((r.zerosLate > 47000) && (r.zerosLate < 49100) && (r.zeros == reader.getUnderrunSamples()), what);
}

static void testSlotStall()
{
    char what[200];
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    SimConfig c;
    c.seconds = 14.0;
    c.stallAt = 8.0;
    c.stallFor = 0.4; // longer than the FIFO (250 ms)
    SimResult r = simulate(reader, fifo, c);
    std::snprintf(what, sizeof(what), "slot stall 400 ms: the consumer reads the FIFO: no zero (%llu), no loss (%llu)",
        (unsigned long long) r.zerosLate, (unsigned long long) r.skipped);
    check((r.replays == 0) && (r.skipped == 0) && (r.zerosLate == 0), what);
    check(fifo.getRefused() == 0, "slot stall 400 ms: FIFO never full");
}

static void testStopped()
{
    char what[200];
    AudioFifo fifo;
    AudioInputReader reader(&fifo);
    SimConfig c;
    c.seconds = 16.0;
    c.stopAt = 8.0;
    c.stopFor = 5.0;
    SimResult r = simulate(reader, fifo, c);
    check(r.replays == 0, "stopped 5 s: no replay");
    // the target (50 ms) is the backlog beyond the block: the block's first sample is target + block old
    std::snprintf(what, sizeof(what), "stopped 5 s: first sample after the restart at most 50 ms + block + chunk old (%ld)",
        r.firstAgeAfterRestart);
    check((r.firstAgeAfterRestart >= 0) && (r.firstAgeAfterRestart <= 2400 + 2402 + 1024), what);
    std::snprintf(what, sizeof(what), "stopped 5 s: skipped = dropped while full + trimmed (%llu, %llu + %llu)",
        (unsigned long long) r.skipped, (unsigned long long) reader.getOverflowSamples(),
        (unsigned long long) reader.getTrimmedSamples());
    check(r.skipped == reader.getOverflowSamples() + reader.getTrimmedSamples(), what);
    check(reader.getOverflowSamples() > 4 * 48000, "stopped 5 s: the read buffer kept only the newest audio");
    check(r.zerosLate == 0, "stopped 5 s: no zero after the restart");
}

// The capture as measured: 50 ms fragments (2400 samples), each up to `jitter` late, against 50 ms blocks, every phase
// of the blocks against the fragments. A fragment that comes just after a block instead of just before it must not
// leave a hole once the start is over
static void testFragments(double jitter, double ppm, double consumerJitter = 0.0)
{
    char what[200];
    int phasesWithZeros = 0;
    uint64_t worstZeros = 0, worstLatency = 0;

    for (int p = 0; p < 50; p++)
    {
        AudioFifo fifo;
        AudioInputReader reader(&fifo);
        SimConfig c;
        c.producerChunk = 2400;
        c.blockChannel = 3125;
        c.jitter = jitter;
        c.producerPpm = ppm;
        c.consumerJitter = consumerJitter;
        c.startPhase = p * 0.001;
        c.seed = 1000 + p;
        c.seconds = 30.0;
        c.countFrom = 1.0;
        SimResult r = simulate(reader, fifo, c);

        if (r.zerosLate > 0) {
            phasesWithZeros++;
        }

        worstZeros = std::max(worstZeros, r.zerosLate);
        worstLatency = std::max(worstLatency, r.maxLatency);

        if ((r.replays != 0) || (r.zeros != reader.getUnderrunSamples()))
        {
            std::snprintf(what, sizeof(what), "fragments, phase %d ms: no replay, zeros counted (%llu, %llu/%llu)", p,
                (unsigned long long) r.replays, (unsigned long long) r.zeros, (unsigned long long) reader.getUnderrunSamples());
            check(false, what);
        }
    }

    std::printf("fragments 50 ms, jitter %.0f ms, %+.0f ppm, blocks up to %.0f ms late: %d of 50 phases zero filled after 1 s (worst %llu samples), worst latency %llu\n",
        jitter * 1000.0, ppm, consumerJitter * 1000.0, phasesWithZeros, (unsigned long long) worstZeros, (unsigned long long) worstLatency);
    std::snprintf(what, sizeof(what), "fragments 50 ms, jitter %.0f ms, %+.0f ppm, blocks up to %.0f ms late: no zero after 1 s (%d)",
        jitter * 1000.0, ppm, consumerJitter * 1000.0, phasesWithZeros);
    check(phasesWithZeros == 0, what);
}

// Frame consumers (codec modulators): a whole frame is read at once, one frame per frame period, against 50 ms
// device chunks with 10 ms jitter, in every phase. modRate: the rate the frame is counted at (the microphone's on
// the integer path, exactly the frame asked; 48 kHz through a stage, one more than the ratio asked)
static void testFrames(const char *name, int micRate, int modRate, unsigned int frame, double ppm, uint64_t maxLateZeros,
    bool pairs = false)
{
    char what[240];
    int phasesWithZeros = 0;
    uint64_t worstZeros = 0, worstLatency = 0, worstStart = 0;

    for (int p = 0; p < 50; p++)
    {
        AudioFifo fifo;
        AudioInputReader reader(&fifo, 0.2, 0.05, micRate);
        SimConfig c;
        c.micRate = micRate;
        c.producerChunk = static_cast<unsigned int>(micRate / 20); // 50 ms
        c.channelRate = modRate;
        c.blockChannel = frame;
        c.framePrefetch = (micRate == modRate);
        c.jitter = 0.010;

        if (pairs) // two frames asked back to back in one channel block, every two frame periods, blocks late up to 10 ms
        {
            c.blockChannel = 2 * frame;
            c.splitEvery = 1;
            c.splitPiece = frame;
            c.consumerJitter = 0.010;
        }
        c.producerPpm = ppm;
        c.startPhase = p * 0.001; // every phase of the 50 ms chunks
        c.seed = 2000 + p;
        c.seconds = 30.0;
        c.countFrom = 1.0;
        SimResult r = simulate(reader, fifo, c);

        if (r.zerosLate > 0)
        {
            phasesWithZeros++;
            std::printf("  %s, phase %d ms: %llu zeros after 1 s, the last at %.3f s, %llu trimmed\n", name, p,
                (unsigned long long) r.zerosLate, r.lastZeroTime, (unsigned long long) reader.getTrimmedSamples());
        }

        worstZeros = std::max(worstZeros, r.zerosLate);
        worstStart = std::max(worstStart, r.zeros - r.zerosLate);
        worstLatency = std::max(worstLatency, r.maxLatency);

        if ((r.replays != 0) || (r.zeros != reader.getUnderrunSamples()))
        {
            std::snprintf(what, sizeof(what), "%s, phase %d: no replay, zeros counted (%llu, %llu/%llu)", name, p,
                (unsigned long long) r.replays, (unsigned long long) r.zeros, (unsigned long long) reader.getUnderrunSamples());
            check(false, what);
        }
    }

    std::printf("%s: %d of 50 phases zero filled after 1 s (worst %llu samples), start-up zeros up to %llu, worst latency %llu (%.1f ms)\n",
        name, phasesWithZeros, (unsigned long long) worstZeros, (unsigned long long) worstStart,
        (unsigned long long) worstLatency, worstLatency * 1000.0 / micRate);

    if (maxLateZeros == 0) {
        std::snprintf(what, sizeof(what), "%s: no zero after 1 s (%d phases)", name, phasesWithZeros);
    } else {
        std::snprintf(what, sizeof(what), "%s: zeros after 1 s at most %llu in any phase (worst %llu)", name,
            (unsigned long long) maxLateZeros, (unsigned long long) worstZeros);
    }

    check(worstZeros <= maxLateZeros, what);
}

// Disturbances with the measured capture (50 ms fragments, 10 ms jitter, -100 ppm) against 50 ms blocks with up to
// 10 ms jitter, every phase: after the disturbance and one second, no zero, and the zero fill of the disturbance
// itself bounded
static void testProvoke(const char *name, double stopAt, double stopFor, double pauseAt, double pauseFor, uint64_t maxZeros)
{
    char what[200];
    int phasesWithZeros = 0;
    uint64_t worstLate = 0, worstZeros = 0, worstLatency = 0;

    for (int p = 0; p < 50; p++)
    {
        AudioFifo fifo;
        AudioInputReader reader(&fifo);
        SimConfig c;
        c.producerChunk = 2400;
        c.blockChannel = 3125;
        c.jitter = 0.010;
        c.producerPpm = -100.0;
        c.consumerJitter = 0.010;
        c.startPhase = p * 0.001;
        c.seed = 2000 + p;
        c.seconds = 20.0;
        c.stopAt = stopAt;
        c.stopFor = stopFor;
        c.pauseAt = pauseAt;
        c.pauseFor = pauseFor;
        c.countFrom = std::max(stopAt + stopFor, pauseAt + pauseFor) + 1.0;
        SimResult r = simulate(reader, fifo, c);

        if (r.zerosLate > 0) {
            phasesWithZeros++;
        }

        worstLate = std::max(worstLate, r.zerosLate);
        worstZeros = std::max(worstZeros, r.zeros);
        worstLatency = std::max(worstLatency, r.maxLatency);

        if (r.replays != 0)
        {
            std::snprintf(what, sizeof(what), "%s, phase %d ms: no replay (%llu)", name, p, (unsigned long long) r.replays);
            check(false, what);
        }
    }

    std::printf("%s: %d of 50 phases zero filled 1 s after (worst %llu), zero fill in all %llu at most, worst latency %llu\n",
        name, phasesWithZeros, (unsigned long long) worstLate, (unsigned long long) worstZeros, (unsigned long long) worstLatency);
    std::snprintf(what, sizeof(what), "%s: no zero 1 s after (%d phases)", name, phasesWithZeros);
    check(phasesWithZeros == 0, what);
    std::snprintf(what, sizeof(what), "%s: zero fill <= %llu (%llu)", name, (unsigned long long) maxZeros, (unsigned long long) worstZeros);
    check(worstZeros <= maxZeros, what);
    std::snprintf(what, sizeof(what), "%s: latency <= 200 ms (%llu)", name, (unsigned long long) worstLatency);
    check(worstLatency <= 9600, what);
}

// As traced in the app: the slot reads only every 300 ms (arrivals of two chunks: the reserve grows to 100 ms) and
// some blocks are prefetched in two pieces, a tiny one first. The backlog beyond a tiny piece is not latency: no
// trim, no zero
static void testSplitBlocks(unsigned int splitEvery)
{
    char what[200];
    int phasesWithZeros = 0, phasesTrimmed = 0;
    uint64_t worstLate = 0, worstLatency = 0;

    for (int p = 0; p < 50; p++)
    {
        AudioFifo fifo;
        AudioInputReader reader(&fifo);
        SimConfig c;
        c.producerChunk = 2400;
        c.blockChannel = 3125;
        c.jitter = 0.010;
        c.producerPpm = -100.0;
        c.consumerJitter = 0.010;
        c.slotPeriod = 0.3;
        c.splitEvery = splitEvery;
        c.splitPiece = 7;
        c.startPhase = p * 0.001;
        c.seed = 3000 + p;
        c.seconds = 30.0;
        c.countFrom = 1.0;
        SimResult r = simulate(reader, fifo, c);
        phasesWithZeros += r.zerosLate > 0 ? 1 : 0;
        phasesTrimmed += reader.getTrimmedSamples() > 0 ? 1 : 0;
        worstLate = std::max(worstLate, r.zerosLate);
        worstLatency = std::max(worstLatency, r.maxLatency);
    }

    std::printf("split blocks (every %u), slot every 300 ms: %d of 50 phases zero filled after 1 s (worst %llu), %d trimmed, worst latency %llu\n",
        splitEvery, phasesWithZeros, (unsigned long long) worstLate, phasesTrimmed, (unsigned long long) worstLatency);
    std::snprintf(what, sizeof(what), "split blocks (every %u): no zero after 1 s (%d phases)", splitEvery, phasesWithZeros);
    check(phasesWithZeros == 0, what);
    std::snprintf(what, sizeof(what), "split blocks (every %u): nothing trimmed (%d phases)", splitEvery, phasesTrimmed);
    check(phasesTrimmed == 0, what);
}

static void testLegacyFails()
{
    // The legacy read path in the 85 ms chunk case and in a producer pause: the checker must see replays
    {
        AudioFifo fifo(12000);
        LegacyReader reader(&fifo);
        SimConfig c;
        c.producerChunk = 4096;
        c.blockChannel = 1250; // 20 ms
        c.seconds = 20.0;
        c.legacyPrefetch = true;
        SimResult r = simulate(reader, fifo, c);
        char what[200];
        std::snprintf(what, sizeof(what), "negative control, legacy path, 85 ms chunks: replays found (%llu)",
            (unsigned long long) r.replays);
        check(r.replays > 0, what);
    }
    {
        AudioFifo fifo(12000);
        LegacyReader reader(&fifo);
        SimConfig c;
        c.seconds = 10.0;
        c.pauseAt = 4.0;
        c.pauseFor = 1.0;
        c.legacyPrefetch = true;
        SimResult r = simulate(reader, fifo, c);
        char what[200];
        std::snprintf(what, sizeof(what), "negative control, legacy path, pause: replays found (%llu)",
            (unsigned long long) r.replays);
        check(r.replays > 0, what);
    }
}

int main()
{
    testConstruction();
    testBlock();
    testDrainsFifoInPrefetch();
    testRateAndClear();
    testSteady(1024, 3125, "steady, 1024 chunks, 50 ms blocks");
    testSteady(4096, 1250, "steady, 85 ms chunks, 20 ms blocks");
    testSteady(85, 3125, "steady, 85 sample chunks, 50 ms blocks");
    testDrift(1000.0);
    testDrift(-1000.0);
    testPause();
    testSlotStall();
    testStopped();
    testFragments(0.005, 0.0);
    testFragments(0.010, 0.0);
    testFragments(0.010, 1000.0);
    testFragments(0.010, -1000.0);
    testFragments(0.010, -100.0, 0.010);
    testFragments(0.010, -100.0, 0.040);
    // start (up to 300 ms) + a consumer stall: what the stall leaves behind is played late or trimmed, no zero after
    testProvoke("consumer stalled 250 ms at 5 s", 5.0, 0.25, -1.0, 0.0, 16000);
    testProvoke("consumer stalled 500 ms at 5 s", 5.0, 0.50, -1.0, 0.0, 16000);
    testProvoke("consumer stalled 250 ms at 0.1 s", 0.1, 0.25, -1.0, 0.0, 16000);
    // a late first chunk: zeros until it comes + the reserve
    testProvoke("first chunk 1 s late", -1.0, 0.0, 0.0, 1.0, 48000 + 16000);
    // the device pauses 400 ms: starved, refilled
    testProvoke("device paused 400 ms at 5 s", -1.0, 0.0, 5.0, 0.4, 16000 + 19200 + 9600);
    testSplitBlocks(7);
    testSplitBlocks(1);
    // codec frames read whole: M17 (40 ms at 48 kHz); 40, 80 and 160 ms frames as a consumer that reads them whole
    // (the FreeDV modulator reads once per channel block, its frames are filled from that). A frame longer than the
    // 100 ms the refill counts leaves no room for a late chunk at the start: one hole of up to the reserve's 10 ms
    // margin, in a few phases, once
    testFrames("frames 40 ms, 48 kHz", 48000, 48000, 1920, -100.0, 0);
    testFrames("frames 40 ms, 48 kHz, +1000 ppm", 48000, 48000, 1920, 1000.0, 0);
    testFrames("frames 40 ms, 8 kHz", 8000, 8000, 320, -100.0, 0);
    testFrames("frames 40 ms, 44.1 kHz through a stage", 44100, 48000, 1920, -100.0, 0);
    testFrames("frames 80 ms, 48 kHz", 48000, 48000, 3840, -100.0, 0);
    testFrames("frames 160 ms, 48 kHz", 48000, 48000, 7680, -100.0, 480);
    testFrames("frames 160 ms, 48 kHz, 0 ppm", 48000, 48000, 7680, 0.0, 480);
    testFrames("frames 160 ms, 48 kHz, +1000 ppm", 48000, 48000, 7680, 1000.0, 480);
    testFrames("frames 160 ms, 44.1 kHz through a stage", 44100, 48000, 7680, -100.0, 441);
    testFrames("frames 40 ms in pairs, 48 kHz", 48000, 48000, 1920, -100.0, 0, true);
    testFrames("frames 40 ms in pairs, 44.1 kHz through a stage", 44100, 48000, 1920, -100.0, 0, true);
    testLegacyFails();
    std::printf("audioinputreadertest: %d passed, %d failed\n", s_passed, s_failed);
    return s_failed == 0 ? 0 : 1;
}
