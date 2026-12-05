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

#ifndef INCLUDE_AUDIOINPUTREADER_H
#define INCLUDE_AUDIOINPUTREADER_H

#include <cstdint>

#include <QMutex>

#include "dsp/dsptypes.h"
#include "export.h"

class AudioFifo;

// Reads a channel's audio input (microphone) FIFO for a modulator that consumes it in blocks:
// - readFifo() moves what the FIFO holds into a read buffer; it is the body of the FIFO's dataReady slot, and
//   prefetch() calls it too, so a busy slot thread does not starve the consumer
// - prefetch(n) prepares the consumer's next block: the samples the last block did not use, then up to n in all
//   from the read buffer; next() returns them one by one, and zero (counted) when the block is used up:
//   a sample is never returned twice and never from past what was read
// - the device delivers in chunks (a capture period, 50 ms is common), not sample by sample: when the reader starts
//   empty (construction, clear, rate change, or starved: zero filled for longer than the reserve), it hands out
//   nothing until the request (up to 100 ms of it) plus a reserve is there: the largest chunk seen lately plus
//   10 ms, at most 100 ms. Without it the backlog may sit just under one chunk, and a chunk that comes just after
//   a block instead of just before it leaves a hole of a whole chunk
// - audio queued beyond a whole block (the largest request lately: a block may come in pieces) is latency: when it
//   exceeds the backlog limit (default 200 ms), the oldest is dropped down to the target (default 50 ms, at least
//   the reserve), counted; while nothing consumes (transmission stopped), the read buffer keeps the newest 0.5 s
// - setInputSampleRate() sizes the FIFO and the buffers for the device's rate, only when the rate changes, and
//   then drops the audio of the old rate; an unchanged rate leaves everything alone
// It does not own or register the FIFO. readFifo() may run on any thread (the reader's own mutex);
// prefetch(), next(), clear() and setInputSampleRate() on the consumer's thread, or under the consumer's lock.
class SDRBASE_API AudioInputReader
{
public:
    //! The FIFO must be constructed before the reader (declared before it in the owner)
    explicit AudioInputReader(AudioFifo *fifo, double backlogLimitSeconds = 0.2, double backlogTargetSeconds = 0.05,
        int initialSampleRate = 48000);

    //! True when the rate changed: FIFO and buffers sized for it and emptied. False for an unchanged or invalid
    //! rate: nothing is touched
    bool setInputSampleRate(int sampleRate);
    int getInputSampleRate() const { return m_sampleRate; }

    void readFifo(); //!< FIFO to the read buffer (dataReady slot)
    void prefetch(unsigned int nbSamples); //!< the consumer's next block: at most nbSamples, the unused rest first
    void clear(); //!< drops all audio: FIFO, read buffer and block (device or input changed)

    AudioSample next()
    {
        if (m_blockIndex < m_blockFill) {
            return m_block[m_blockIndex++];
        }

        m_blockUnderrun++;
        return AudioSample{0, 0};
    }

    unsigned int remaining() const { return m_blockFill - m_blockIndex; } //!< samples left in the block

    // Counters since construction, never reset. Underruns are counted at the next prefetch
    uint64_t getUnderrunSamples() const; //!< zeros returned by next()
    uint64_t getTrimmedSamples() const;  //!< dropped to bound the latency
    uint64_t getOverflowSamples() const; //!< dropped while the read buffer was full (nothing consumed)

private:
    AudioFifo *m_fifo;
    double m_backlogLimitSeconds;
    double m_backlogTargetSeconds;
    int m_sampleRate;
    unsigned int m_backlogLimit;  //!< samples
    unsigned int m_backlogTarget; //!< samples
    mutable QMutex m_mutex;       //!< read buffer and counters

    AudioVector m_buffer;         //!< read buffer, oldest first
    unsigned int m_bufferFill;
    AudioVector m_block;          //!< the consumer's block (consumer's thread only)
    unsigned int m_blockFill;
    unsigned int m_blockIndex;
    unsigned int m_blockUnderrun; //!< zeros returned since the last prefetch (consumer's thread only)

    uint64_t m_underrunSamples;
    uint64_t m_trimmedSamples;
    uint64_t m_overflowSamples;
    uint64_t m_underrunAtRunStart;
    uint64_t m_overflowAtRunStart;
    bool m_underrunning; //!< in a run of underruns: logged once when it starts and once when it ends
    bool m_overflowing;  //!< likewise for read buffer overflows
    bool m_refilling;    //!< empty: nothing handed out until the request plus the reserve is there

    // The device's delivery chunk: the largest arrival per FIFO read, in this and the last window of one second
    unsigned int m_chunkMax;
    unsigned int m_chunkMaxLast;
    unsigned int m_windowArrived;
    // The consumer's largest request, likewise: the trim counts the backlog beyond it, not beyond a request that
    // happens to be small (a block split in pieces)
    unsigned int m_requestMax;
    unsigned int m_requestMaxLast;

    void readFifoLocked();
    unsigned int reserveLocked() const; //!< samples: largest chunk lately + 10 ms, at most 100 ms
    void discardOldest(unsigned int nbSamples);
    void countUnderrunLocked();
};

#endif // INCLUDE_AUDIOINPUTREADER_H
