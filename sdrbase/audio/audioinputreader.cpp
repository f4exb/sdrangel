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

#include <QDebug>

#include "audio/audiofifo.h"
#include "audioinputreader.h"

AudioInputReader::AudioInputReader(AudioFifo *fifo, double backlogLimitSeconds, double backlogTargetSeconds,
        int initialSampleRate) :
    m_fifo(fifo),
    m_backlogLimitSeconds(backlogLimitSeconds),
    m_backlogTargetSeconds(std::min(backlogTargetSeconds, backlogLimitSeconds)),
    m_sampleRate(0),
    m_backlogLimit(0),
    m_backlogTarget(0),
    m_bufferFill(0),
    m_blockFill(0),
    m_blockIndex(0),
    m_blockUnderrun(0),
    m_underrunSamples(0),
    m_trimmedSamples(0),
    m_overflowSamples(0),
    m_underrunAtRunStart(0),
    m_overflowAtRunStart(0),
    m_underrunning(false),
    m_overflowing(false),
    m_refilling(true),
    m_chunkMax(0),
    m_chunkMaxLast(0),
    m_windowArrived(0),
    m_requestMax(0),
    m_requestMaxLast(0)
{
    setInputSampleRate(initialSampleRate > 0 ? initialSampleRate : 48000);
}

bool AudioInputReader::setInputSampleRate(int sampleRate)
{
    if ((sampleRate <= 0) || (sampleRate == m_sampleRate)) {
        return false;
    }

    QMutexLocker mlock(&m_mutex);
    // Audio at the old rate is not played at the new one: FIFO, read buffer and block are emptied
    m_fifo->setSize(static_cast<uint32_t>(std::max(1, sampleRate / 4))); // 250 ms
    m_buffer.resize(std::max(24000, sampleRate / 2)); // 500 ms, at least as before
    m_bufferFill = 0;
    m_blockFill = 0;
    m_blockIndex = 0;
    m_backlogLimit = static_cast<unsigned int>(std::round(m_backlogLimitSeconds * sampleRate));
    m_backlogTarget = static_cast<unsigned int>(std::round(m_backlogTargetSeconds * sampleRate));
    m_sampleRate = sampleRate;
    m_refilling = true;
    m_chunkMax = 0; // chunks of the old rate
    m_chunkMaxLast = 0;
    m_windowArrived = 0;
    m_requestMax = 0;
    m_requestMaxLast = 0;
    return true;
}

void AudioInputReader::clear()
{
    QMutexLocker mlock(&m_mutex);
    m_fifo->clear();
    m_bufferFill = 0;
    m_blockFill = 0;
    m_blockIndex = 0;
    m_refilling = true;
}

void AudioInputReader::readFifo()
{
    QMutexLocker mlock(&m_mutex);
    readFifoLocked();
}

void AudioInputReader::readFifoLocked()
{
    const unsigned int capacity = static_cast<unsigned int>(m_buffer.size());
    bool dropped = false;
    unsigned int arrived = 0;

    while (!m_fifo->isEmpty())
    {
        // When the read buffer is full, such as while the transmission is stopped,
        // drop the oldest audio, so that the newest is sent when it starts
        const unsigned int chunk = std::min<unsigned int>(m_fifo->fill(), 4096U);

        if (m_bufferFill + chunk > capacity)
        {
            const unsigned int nbDrop = m_bufferFill + chunk - capacity;
            discardOldest(nbDrop);
            m_overflowSamples += nbDrop;
            dropped = true;
        }

        const unsigned int nbRead = m_fifo->read(reinterpret_cast<quint8*>(m_buffer.data() + m_bufferFill), chunk);

        if (nbRead == 0) {
            break;
        }

        m_bufferFill += nbRead;
        arrived += nbRead;
    }

    if (arrived > 0)
    {
        m_chunkMax = std::max(m_chunkMax, arrived);
        m_windowArrived += arrived;

        if (m_windowArrived >= static_cast<unsigned int>(m_sampleRate))
        {
            m_chunkMaxLast = m_chunkMax;
            m_chunkMax = 0;
            m_windowArrived = 0;
            m_requestMaxLast = m_requestMax;
            m_requestMax = 0;
        }
    }

    if (dropped && !m_overflowing)
    {
        m_overflowing = true;
        m_overflowAtRunStart = m_overflowSamples;
        qInfo("AudioInputReader::readFifo: (%s) read buffer full: oldest audio dropped", qPrintable(m_fifo->getLabel()));
    }
}

void AudioInputReader::prefetch(unsigned int nbSamples)
{
    QMutexLocker mlock(&m_mutex);
    readFifoLocked(); // the slot's thread may be late
    countUnderrunLocked();

    // Keep what the last block did not use, then top up to nbSamples with what is there
    unsigned int unconsumed = m_blockFill - m_blockIndex;
    unsigned int wanted = nbSamples > unconsumed ? nbSamples - unconsumed : 0;
    const unsigned int reserve = reserveLocked();

    // Starved: zero filled for longer than the reserve, more than a late chunk explains (the device stopped
    // delivering). A shorter underrun (a late chunk) only zero fills: the latency grows by what was missing
    if (m_underrunning && (m_underrunSamples - m_underrunAtRunStart > reserve)) {
        m_refilling = true;
    }

    const unsigned int target = std::min(std::max(m_backlogTarget, reserve), m_backlogLimit);
    m_requestMax = std::max(m_requestMax, nbSamples);
    const unsigned int request = std::max({wanted, m_requestMax, m_requestMaxLast}); // a whole block, not a piece

    // Audio queued beyond a block is latency. It builds up while the transmission is stopped, or slowly when
    // the audio device's clock is faster than the SDR's: beyond the limit, drop the oldest down to the target
    // (the last block's rest first: it is older than anything in the read buffer)
    if ((m_bufferFill > request) && (m_bufferFill - request > m_backlogLimit))
    {
        wanted = nbSamples;
        const unsigned int keep = std::max(wanted, request) + target;
        const unsigned int nbTrim = m_bufferFill > keep ? m_bufferFill - keep : 0;
        discardOldest(nbTrim);
        m_trimmedSamples += unconsumed + nbTrim;
        qInfo("AudioInputReader::prefetch: (%s) %u samples of latency dropped", qPrintable(m_fifo->getLabel()), unconsumed + nbTrim);
        unconsumed = 0;
    }

    if ((m_blockIndex > 0) && (unconsumed > 0)) {
        std::copy(m_block.begin() + m_blockIndex, m_block.begin() + m_blockIndex + unconsumed, m_block.begin());
    }

    m_blockIndex = 0;
    m_blockFill = unconsumed;

    if (m_overflowing)
    {
        m_overflowing = false;
        qInfo("AudioInputReader::prefetch: (%s) read again: %llu samples were dropped while the read buffer was full",
            qPrintable(m_fifo->getLabel()), static_cast<unsigned long long>(m_overflowSamples - m_overflowAtRunStart));
    }

    // Empty: audio is handed out again only when the request plus the reserve is there (zeros until then). The
    // request counts up to 100 ms: a consumer catching up with a large block must not hold it off for long, and
    // request + reserve stays below the latency limit (no trim while refilling)
    if (m_refilling)
    {
        if (m_bufferFill < std::min(wanted, static_cast<unsigned int>(m_sampleRate / 10)) + reserve) {
            return;
        }

        m_refilling = false;
        qInfo("AudioInputReader::prefetch: (%s) audio input starts: %u samples there, request %u, reserve %u",
            qPrintable(m_fifo->getLabel()), m_bufferFill, wanted, reserve);
    }

    const unsigned int available = std::min(wanted, m_bufferFill);

    if (m_block.size() < unconsumed + available) {
        m_block.resize(unconsumed + available);
    }

    std::copy_n(m_buffer.begin(), available, m_block.begin() + unconsumed);
    m_blockFill = unconsumed + available;
    discardOldest(available);
}

void AudioInputReader::countUnderrunLocked()
{
    if (m_blockUnderrun > 0)
    {
        if (!m_underrunning)
        {
            m_underrunning = true;
            m_underrunAtRunStart = m_underrunSamples;
            qInfo("AudioInputReader::prefetch: (%s) audio input behind: zero fill", qPrintable(m_fifo->getLabel()));
        }

        m_underrunSamples += m_blockUnderrun;
        m_blockUnderrun = 0;
    }
    else if (m_underrunning)
    {
        m_underrunning = false;
        qInfo("AudioInputReader::prefetch: (%s) audio input back: %llu samples were zero filled",
            qPrintable(m_fifo->getLabel()), static_cast<unsigned long long>(m_underrunSamples - m_underrunAtRunStart));
    }
}

unsigned int AudioInputReader::reserveLocked() const
{
    const unsigned int chunk = std::max(m_chunkMax, m_chunkMaxLast);
    const unsigned int margin = static_cast<unsigned int>(m_sampleRate / 100);     // 10 ms
    const unsigned int cap = static_cast<unsigned int>(m_sampleRate / 10);         // 100 ms
    return std::min(chunk + margin, cap);
}

void AudioInputReader::discardOldest(unsigned int nbSamples)
{
    nbSamples = std::min(nbSamples, m_bufferFill);
    std::copy(m_buffer.begin() + nbSamples, m_buffer.begin() + m_bufferFill, m_buffer.begin());
    m_bufferFill -= nbSamples;
}

uint64_t AudioInputReader::getUnderrunSamples() const
{
    QMutexLocker mlock(&m_mutex);
    return m_underrunSamples;
}

uint64_t AudioInputReader::getTrimmedSamples() const
{
    QMutexLocker mlock(&m_mutex);
    return m_trimmedSamples;
}

uint64_t AudioInputReader::getOverflowSamples() const
{
    QMutexLocker mlock(&m_mutex);
    return m_overflowSamples;
}
