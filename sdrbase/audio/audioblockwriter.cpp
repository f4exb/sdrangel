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

#include <algorithm>
#include <cmath>

#include "audio/audiofifo.h"
#include "audioblockwriter.h"

AudioBlockWriter::AudioBlockWriter(AudioFifo *fifo, double fifoSeconds, int initialSampleRate) :
    m_fifo(fifo),
    m_fifoSeconds(fifoSeconds),
    m_sampleRate(0),
    m_block(1),
    m_fill(0),
    m_droppedSamples(0)
{
    setSampleRate(initialSampleRate > 0 ? initialSampleRate : 48000);
}

bool AudioBlockWriter::setSampleRate(int sampleRate)
{
    if ((sampleRate <= 0) || (sampleRate == m_sampleRate)) {
        return false;
    }

    // Audio at the old rate is not played at the new one: the partial block goes with the FIFO content
    m_fifo->setSize(static_cast<uint32_t>(std::max(1.0, std::round(m_fifoSeconds * sampleRate))));
    m_block.resize(std::max(1, sampleRate / 50)); // 20 ms
    m_fill = 0;
    m_sampleRate = sampleRate;
    return true;
}

void AudioBlockWriter::push(const AudioSample *samples, unsigned int nbSamples)
{
    while (nbSamples > 0)
    {
        std::size_t n = std::min(static_cast<std::size_t>(nbSamples), m_block.size() - m_fill);
        std::copy(samples, samples + n, m_block.begin() + m_fill);
        m_fill += n;
        samples += n;
        nbSamples -= static_cast<unsigned int>(n);

        if (m_fill >= m_block.size()) {
            writeBlock();
        }
    }
}

void AudioBlockWriter::flush()
{
    if (m_fill > 0) {
        writeBlock();
    }
}

void AudioBlockWriter::writeBlock()
{
    uint32_t written = m_fifo->write(reinterpret_cast<const quint8*>(m_block.data()), static_cast<uint32_t>(m_fill));

    if (written < m_fill) { // the FIFO kept what fits: the rest is dropped, not the FIFO (the FIFO logs it)
        m_droppedSamples += m_fill - written;
    }

    m_fill = 0;
}
