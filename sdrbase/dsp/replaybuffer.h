///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2023 Jon Beniston, M7RCE								         //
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

#ifndef INCLUDE_REPLAYBUFFER_H
#define INCLUDE_REPLAYBUFFER_H

#include <QDebug>
#include <QMutex>
#include <QFileInfo>
#include <QStringList>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

#include "dsp/wavfilerecord.h"
#include "export.h"

// Replay settings of a device brought within what the device settings dialog allows, so values from the web API
// can't upset the buffer or the GUI: length 0 (off) to 100000 s, offset 0 to replayMaxOffset (0 when replay is off),
// step 0.1 to 1000 s in tenths. Not a number: 0 for length and offset, the default 5 s for the step.
// Returns the setting keys ("replayLength", "replayOffset", "replayStep") whose value it changed
SDRBASE_API QStringList replayNormalizeSettings(float& length, float& offset, float& step);

// Largest replay offset for a length, as the settings dialog allows it: a tenth of a second below the length, so the
// oldest samples are read before they are overwritten (at the length itself the newest ones would be read)
inline float replayMaxOffset(float length) {
    return std::max(0.0f, length - 0.1f);
}

// Physical memory of the machine in bytes, 0 if unknown
SDRBASE_API quint64 replayBufferPhysicalMemory();
// size values of valueSize bytes, limited to half of the physical memory (whole I/Q pairs)
SDRBASE_API std::size_t replayBufferLimitSize(std::size_t size, std::size_t valueSize);

// Circular buffer for storing and replaying IQ samples
// lock/unlock should be called manually before write/read/getSize
// (so it only needs to be locked once for write then multiple reads).
// setSize() and clear() return at once: a new buffer is allocated and filled on a worker thread,
// which takes the lock only for short copies, so neither the caller nor the thread writing
// samples waits for memory work. Until the new buffer is ready the current one stays in use.
template <typename T>
class ReplayBuffer {

public:
    ReplayBuffer() :
        m_size(0),
        m_write(0),
        m_recEnd(0),
        m_read(0),
        m_readOffset(0),
        m_count(0),
        m_total(0),
        m_loop(false),
        m_forgottenZeroed(true),
        m_zeroAfterResize(false),
        m_clearCount(0),
        m_targetSize(0),
        m_cancel(false),
        m_resizing(false),
        m_zeros(m_zeroChunk, 0)
    {
    }

    ~ReplayBuffer()
    {
        stopWorker();
    }

    bool useReplay() const
    {
        return (m_readOffset > 0) || m_loop;
    }

    // A length of 0 disables replay and frees the buffer.
    // The most recent samples are kept, as many as fit in the new size
    void setSize(float lengthInSeconds, int sampleRate)
    {
        std::size_t newSize = valuesForSeconds(lengthInSeconds, sampleRate);

        // At most half of the physical memory, as the length can be set from the web API too and a resize holds
        // both buffers for a while: much more would make the machine swap before the allocation fails
        newSize = replayBufferLimitSize(newSize, sizeof(T));

        std::lock_guard<std::mutex> ownerLock(m_ownerMutex);

        if (newSize == m_targetSize) {
            return;
        }

        // Join the previous worker before publishing the new target: if its allocation fails it resets the
        // target it was started for, which must not be this one
        stopWorker();
        m_targetSize = newSize;
        startWorker(&ReplayBuffer::resize, newSize);
    }

    // lock()/unlock() should be called before/after calling this function
    std::size_t getSize() const {
        return m_size;
    }

    // Memory held by the buffer now, in bytes
    qint64 getMemoryBytes() const
    {
        QMutexLocker locker(&m_mutex);
        return (qint64) (m_size * sizeof(T));
    }

    // Under the lock, so that it doesn't change in the middle of a write()
    void setLoop(bool loop)
    {
        QMutexLocker locker(&m_mutex);
        m_loop = loop;
    }

    bool getLoop() const {
        return m_loop;
    }

    // Copy count samples into circular buffer (1 I and Q pair should have count = 2)
    // When loop is set, samples aren't copied (nor counted as recorded), but write pointer is still updated
    // lock()/unlock() should be called before/after calling this function
    void write(const T* data, unsigned int count)
    {
        if (m_size == 0) {
            return;
        }

        const bool loop = m_loop;

        // Recording again after looping: the positions passed while looping count as recorded, as before, but only
        // when they can't hold samples forgotten by clear() any more (zeroed since). Otherwise only what is recorded
        // from now on is valid. In m_total too, which a resize uses to find the samples to keep
        if (!loop && (m_write != m_recEnd))
        {
            const std::size_t gap = (m_write + m_size - m_recEnd) % m_size;
            m_count = m_forgottenZeroed ? std::min(m_count + gap, m_size) : 0;
            m_total += gap;
            m_recEnd = m_write;
        }

        std::size_t totalLen = count;

        while (totalLen > 0)
        {
            std::size_t len = std::min(m_size - m_write, totalLen);
            if (!loop)
            {
                std::copy(data, data + len, &m_data[m_write]); // len <= m_size - m_write
                m_count = std::min(m_count + len, m_size);
            }
            m_write += len;
            if (m_write >= m_size) {
                m_write = 0;
            }
            data += len;
            totalLen -= len;
        }

        if (!loop)
        {
            m_recEnd = m_write;
            m_total += count;
        }
    }

    // Get pointer to count samples - actual number available is returned
    // Samples not written since the buffer was made or cleared read as zeros. When looping the buffer
    // is played as it is: it holds zeros where nothing was recorded
    // lock()/unlock() should be called before/after calling this function
    unsigned int read(unsigned int count, const T*& ptr)
    {
        if (m_size == 0)
        {
            ptr = m_zeros.data();
            return std::min(count, (unsigned int) m_zeros.size());
        }

        std::size_t len = std::min((std::size_t) count, m_size - m_read);

        if (m_count < m_size)
        {
            // Valid samples are the m_count ones before the end of the recording. Also when looping, so that
            // samples forgotten by clear() (or copied by a resize before a clear) are never played back
            const std::size_t validStart = (m_recEnd + m_size - m_count) % m_size;
            const std::size_t intoValid = (m_read + m_size - validStart) % m_size;

            if (intoValid < m_count)
            {
                len = std::min(len, m_count - intoValid);
            }
            else
            {
                std::size_t gap = (validStart + m_size - m_read) % m_size;
                if (gap == 0) { // nothing valid at all
                    gap = m_size;
                }
                len = std::min({len, gap, m_zeros.size()});
                ptr = m_zeros.data();
                advanceRead(len);
                return (unsigned int) len;
            }
        }

        ptr = &m_data[m_read];
        advanceRead(len);
        return (unsigned int) len;
    }

    // Offset in values (two per I/Q pair) behind the newest sample
    void setReadOffset(std::size_t offset)
    {
        QMutexLocker locker(&m_mutex);
        m_readOffset = offset;
        updateReadPointer();
    }

    // Offset in seconds at the given sample rate: whole I/Q pairs, in 64 bits (32 bits wrapped above 2^31 values),
    // negative taken as 0
    void setReadOffsetSeconds(float seconds, double sampleRate)
    {
        setReadOffset(valuesForSeconds(seconds, sampleRate));
    }

    // Values (two per I/Q pair) for a duration at a sample rate: whole pairs, 0 if negative or not a number, and
    // bounded before the conversion (a float to integer conversion out of range is undefined) and the doubling
    static std::size_t valuesForSeconds(double seconds, double sampleRate)
    {
        const double pairs = seconds * sampleRate;

        if (!(pairs >= 1.0)) { // Also NaN
            return 0;
        }

        // As a double, the bound may round up: compare with it, convert only what is below it
        const std::size_t maxPairs = std::numeric_limits<std::size_t>::max() / 4;

        if (pairs >= (double) maxPairs) {
            return maxPairs * 2;
        }

        return ((std::size_t) pairs) * 2;
    }

    std::size_t getReadOffset()
    {
        return m_readOffset;
    }

    // Save buffer to .wav file
    void save(const QString& filename, quint32 sampleRate, quint64 centerFrequency)
    {
        QMutexLocker locker(&m_mutex);

        WavFileRecord wavFile(sampleRate, centerFrequency);
        QString baseName = filename;
        QFileInfo fileInfo(baseName);
        QString suffix = fileInfo.suffix();
        if (!suffix.isEmpty()) {
            baseName.chop(suffix.length() + 1);
        }
        wavFile.setFileName(baseName);

        wavFile.startRecording();
        std::size_t offset = m_recEnd + m_size - m_count;
        for (std::size_t i = 0; i < m_count; i += 2)
        {
            std::size_t idx = (i + offset) % m_size;
            qint16 l = conv(m_data[idx]);
            qint16 r = conv(m_data[idx+1]);
            wavFile.write(l, r);
        }
        wavFile.stopRecording();
    }

    // Forget the recorded samples: they read as zeros until overwritten by new ones
    void clear()
    {
        std::lock_guard<std::mutex> ownerLock(m_ownerMutex);

        // A zeroing worker of an earlier clear() must not mark the buffer zeroed after this one.
        // m_resizing only becomes true under m_ownerMutex (startWorker), so it can't become true below
        if (!m_resizing) {
            stopWorker();
        }

        bool resizing;

        {
            QMutexLocker locker(&m_mutex);
            m_count = 0;
            m_forgottenZeroed = false;
            m_clearCount++;
            // A resize in progress keeps only the samples recorded from now on, but may already have copied older
            // ones into the new buffer: it zeroes the forgotten samples once the new buffer is in use
            resizing = m_resizing;
            m_zeroAfterResize = m_zeroAfterResize || resizing;
        }

        // Otherwise zero the forgotten samples on the worker
        if (!resizing) {
            startWorker(&ReplayBuffer::zeroForgotten, 0);
        }
    }

    void lock()
    {
        m_mutex.lock();
    }

    void unlock()
    {
        m_mutex.unlock();
    }

private:
    static constexpr std::size_t m_zeroChunk = 16384;  // Samples returned as zeros per read
    static constexpr std::size_t m_copyChunk = 1 << 20; // Samples copied or zeroed per lock at least
    static constexpr int m_pauseUs = 100;               // Pause between two locks of the worker

    // Read pointer from m_readOffset, behind the write pointer. m_mutex must be held
    void updateReadPointer()
    {
        if (m_size == 0)
        {
            m_read = 0;
            return;
        }

        // At the size itself the read position would be the write position, and a read after a write would get the
        // samples just written: an offset the buffer can't hold (E.g. limited by the memory) reads a tenth less.
        // Whole I/Q pairs: an odd offset would start on Q and swap I and Q (m_size is even)
        const std::size_t offset = ((m_readOffset < m_size) ? m_readOffset : m_size - m_size / 10) & ~((std::size_t) 1);
        m_read = (m_write + m_size - offset) % m_size;
    }

    void advanceRead(std::size_t len)
    {
        m_read += len;
        if (m_read >= m_size) {
            m_read = 0;
        }
    }

    void stopWorker()
    {
        if (m_worker.joinable())
        {
            m_cancel = true;
            m_worker.join();
        }
    }

    // m_ownerMutex must be held
    void startWorker(void (ReplayBuffer::*job)(std::size_t), std::size_t arg)
    {
        stopWorker();
        m_cancel = false;
        m_resizing = (job == &ReplayBuffer::resize);
        m_worker = std::thread(job, this, arg);
    }

    // The lock is not fair: give a waiting writer the chance to take it between two locks of the worker
    static void pause()
    {
        std::this_thread::sleep_for(std::chrono::microseconds(m_pauseUs));
    }

    // Zero the part of [from, to) that is in [start, end). m_mutex must be held
    void zeroRange(std::size_t from, std::size_t to, std::size_t start, std::size_t end)
    {
        const std::size_t lo = std::max(from, start);
        const std::size_t hi = std::min(to, end);

        if (lo < hi) {
            std::fill(m_data.get() + lo, m_data.get() + hi, T(0));
        }
    }

    // Worker thread after clear(): zero the samples not recorded since, a few chunks per lock
    void zeroForgotten(std::size_t)
    {
        quint64 clearCount = 0;

        for (std::size_t start = 0; ; start += 4 * m_copyChunk)
        {
            if (m_cancel) {
                return;
            }

            if (start > 0) {
                pause();
            }

            QMutexLocker locker(&m_mutex);

            if (start == 0) {
                clearCount = m_clearCount;
            }

            if (start >= m_size)
            {
                // Only if no clear() came since this started: the chunks done before it may hold samples it forgot
                if (m_clearCount == clearCount) {
                    m_forgottenZeroed = true;
                }

                return;
            }

            // Not recorded: from the end of the recording up to its oldest sample, circularly
            const std::size_t end = std::min(start + 4 * m_copyChunk, m_size);
            const std::size_t forgotten = m_size - m_count;
            const std::size_t firstPart = std::min(forgotten, m_size - m_recEnd);
            zeroRange(m_recEnd, m_recEnd + firstPart, start, end);
            zeroRange(0, forgotten - firstPart, start, end);
        }
    }

    // Copy samples with absolute indexes [from, to) from the current buffer into data, where absolute
    // index origin is at position 0. The samples must still be in the current buffer. m_mutex must be held
    void copyToNew(quint64 from, quint64 to, T *data, std::size_t newSize, quint64 origin) const
    {
        while (from < to)
        {
            const std::size_t src = (m_recEnd + m_size - (std::size_t) (m_total - from)) % m_size;
            const std::size_t dst = (std::size_t) ((from - origin) % newSize);
            const std::size_t len = std::min({(std::size_t) (to - from), m_size - src, newSize - dst});
            std::copy(&m_data[src], &m_data[src] + len, &data[dst]); // both ranges within their buffers (len computed above)
            from += len;
        }
    }

    // Worker thread: make a buffer of newSize samples holding the most recent samples and swap it in
    void resize(std::size_t newSize)
    {
        struct Done { std::atomic<bool>& resizing; ~Done() { resizing = false; } } done{m_resizing};
        std::unique_ptr<T[]> data;
        bool zeroForgottenAfter = false;

        if (newSize > 0)
        {
            try
            {
                data.reset(new T[newSize]);
            }
            catch (const std::bad_alloc&)
            {
                qWarning() << "ReplayBuffer::resize: cannot allocate" << newSize << "samples: replay disabled";
                // So that the same size can be tried again, unless a newer size was asked for since
                std::size_t requested = newSize;
                m_targetSize.compare_exchange_strong(requested, 0);
                newSize = 0;
            }

            // Zeros so that looping over a buffer not yet full plays silence, as before
            for (std::size_t i = 0; i < newSize; i += m_copyChunk)
            {
                if (m_cancel) {
                    return;
                }
                std::fill(data.get() + i, data.get() + std::min(i + m_copyChunk, newSize), T(0));
            }
        }

        // Copy the most recent samples oldest first, one chunk per lock: the samples keep coming in between.
        // first is the oldest sample kept, origin the absolute index at position 0 of the new buffer.
        // A chunk is at least four times what came in since the last one, so the copy catches up whatever the pause
        quint64 first = 0;
        quint64 next = 0;
        quint64 origin = 0;
        quint64 lastTotal = 0;
        bool started = false;
        std::unique_ptr<T[]> old;

        while (true)
        {
            if (m_cancel) {
                return;
            }

            if (started)
            {
                pause();
                if (m_cancel) {
                    return;
                }
            }

            QMutexLocker locker(&m_mutex);
            const quint64 oldest = m_total - std::min((quint64) m_count, (quint64) newSize);

            if (!started)
            {
                first = next = origin = oldest;
                lastTotal = m_total;
                started = true;
            }
            else if (next < oldest) // Overwritten before copied, or no longer fits: keep only newer ones
            {
                first = next = oldest;
            }

            const quint64 chunk = std::max((quint64) m_copyChunk, 4 * (m_total - lastTotal));
            const quint64 to = std::min(m_total, next + chunk);
            lastTotal = m_total;

            if (newSize > 0) {
                copyToNew(next, to, data.get(), newSize, origin);
            }

            next = to;

            if (next == m_total)
            {
                const quint64 lowest = m_total - std::min(m_total, (quint64) newSize);
                old = std::move(m_data);
                m_data = std::move(data);
                m_size = newSize;
                m_write = (newSize > 0) ? (std::size_t) ((m_total - origin) % newSize) : 0;
                m_recEnd = m_write;
                m_count = (newSize > 0) ? (std::size_t) (m_total - std::max(first, lowest)) : 0;
                updateReadPointer();
                // Outside the kept samples the new buffer holds zeros, unless clear() was called during the
                // resize, after older samples were copied: then they are zeroed below. Under m_mutex, as
                // clear() checks m_resizing under it to decide who zeroes
                zeroForgottenAfter = m_zeroAfterResize;
                m_zeroAfterResize = false;
                m_forgottenZeroed = !zeroForgottenAfter;
                m_resizing = false;
                break;
            }
        }

        old.reset(); // The old buffer is freed here, on this thread, after the lock is released

        if (zeroForgottenAfter) {
            zeroForgotten(0);
        }
    }

    std::unique_ptr<T[]> m_data;
    std::size_t m_size;         // Buffer size in samples (1 I and Q pair = 2)
    std::size_t m_write;        // Write index (moves when looping too)
    std::size_t m_recEnd;       // Index after the last recorded sample
    std::size_t m_read;         // Read index
    std::size_t m_readOffset;
    std::size_t m_count;        // Count of number of valid samples in the buffer, ending at m_recEnd
    quint64 m_total;            // Samples recorded since construction: absolute index of the next one
    std::atomic<bool> m_loop;   // Changed under m_mutex, read without it by useReplay() and getLoop()
    bool m_forgottenZeroed;     // Samples outside the recorded ones are zeros (not old ones forgotten by clear()). Under m_mutex
    bool m_zeroAfterResize;     // clear() was called during a resize: zero the forgotten samples after it. Under m_mutex
    quint64 m_clearCount;       // clear() calls, so that a zeroing pass started before the last one doesn't count. Under m_mutex
    mutable QMutex m_mutex;     // Data and indexes, shared with the thread writing samples
    std::mutex m_ownerMutex;    // setSize() and clear()
    std::atomic<std::size_t> m_targetSize; // Size of the last setSize() call
    std::thread m_worker;
    std::atomic<bool> m_cancel;
    std::atomic<bool> m_resizing;
    std::vector<T> m_zeros;

    qint16 conv(quint8 data) const
    {
        return (data - 128) << 8;
    }

    qint16 conv(qint16 data) const
    {
        return data;
    }

    qint16 conv(qint32 data) const
    {
        return data >> 16;
    }

    qint16 conv(float data) const
    {
        return (qint16)(data * SDR_RX_SCALEF);
    }
};

#endif // INCLUDE_REPLAYBUFFER_H
