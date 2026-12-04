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

#ifndef INCLUDE_AUDIOBLOCKWRITER_H
#define INCLUDE_AUDIOBLOCKWRITER_H

#include <cstdint>
#include <vector>

#include "dsp/dsptypes.h"
#include "export.h"

class AudioFifo;

// Writes a channel's audio to its output FIFO in 20 ms blocks, the way the output device reads it:
// - the FIFO is sized at construction (fifoSeconds at initialSampleRate), so it is never left without a buffer,
//   and again only when the rate changes; setSize empties it, so an unchanged rate leaves it alone
// - a full block is written at once; what does not fit is dropped and counted, the FIFO is never cleared
//   (the FIFO itself counts what it refuses and logs each run of overflows once)
// - flush() writes a partial block, at the end of a transmission
// It does not own or register the FIFO. Used from the producer's thread only (the FIFO has its own lock).
class SDRBASE_API AudioBlockWriter
{
public:
    //! The FIFO must be constructed before the writer (declared before it in the owner)
    AudioBlockWriter(AudioFifo *fifo, double fifoSeconds, int initialSampleRate = 48000);

    //! Sizes the FIFO and the block for this audio rate. True when the rate changed:
    //! the FIFO was resized. False for an unchanged or invalid rate: nothing is touched
    bool setSampleRate(int sampleRate);
    int getSampleRate() const { return m_sampleRate; }

    void push(const AudioSample& sample)
    {
        m_block[m_fill++] = sample;

        if (m_fill >= m_block.size()) {
            writeBlock();
        }
    }

    void push(const AudioSample *samples, unsigned int nbSamples);
    void flush(); //!< writes the partial block
    void discard() { m_fill = 0; } //!< drops the partial block (audio of a stream that was reset)
    uint64_t getDroppedSamples() const { return m_droppedSamples; }

private:
    AudioFifo *m_fifo;
    double m_fifoSeconds;
    int m_sampleRate;
    AudioVector m_block;
    std::size_t m_fill;
    uint64_t m_droppedSamples;

    void writeBlock();
};

#endif // INCLUDE_AUDIOBLOCKWRITER_H
