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

#ifndef INCLUDE_FEATURE_CELLULARFANOUT_H_
#define INCLUDE_FEATURE_CELLULARFANOUT_H_

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <vector>

// One live source read by several calls at once (an audio input as the music of the calls of a
// rule): the source is read once, each reader has its own place in what was read, so every call
// hears the same audio and the source is taken at its own rate, not once per call. A new reader
// starts at what comes now. At most kKeep samples are kept behind the newest: a reader further
// behind skips ahead.
class CellularFanOut
{
public:
    static constexpr std::int64_t kKeep = 8000;     // 1 s at 8 kHz

    explicit CellularFanOut(std::function<void(float*, int)> source) : m_source(std::move(source)) { }

    int addReader()
    {
        const int id = m_nextId++;
        m_positions[id] = m_base + static_cast<std::int64_t>(m_buffer.size());
        return id;
    }

    void removeReader(int id)
    {
        m_positions.erase(id);
        trim();
    }

    int readers() const { return static_cast<int>(m_positions.size()); }

    // the next count samples of the reader; what no reader read yet is taken from the source
    void pull(int id, float* samples, int count)
    {
        const auto it = m_positions.find(id);
        if (it == m_positions.end() || count <= 0)
        {
            std::fill(samples, samples + std::max(count, 0), 0.0f);
            return;
        }
        const std::int64_t end = m_base + static_cast<std::int64_t>(m_buffer.size());
        std::int64_t& position = it->second;
        position = std::max(position, m_base);
        const std::int64_t need = position + count - end;
        if (need > 0)
        {
            std::vector<float> fresh(static_cast<size_t>(need), 0.0f);
            m_source(fresh.data(), static_cast<int>(need));
            m_buffer.insert(m_buffer.end(), fresh.begin(), fresh.end());
        }
        const auto from = m_buffer.begin() + static_cast<std::ptrdiff_t>(position - m_base);
        std::copy(from, from + count, samples);
        position += count;
        trim();
    }

private:
    std::function<void(float*, int)> m_source;
    std::deque<float> m_buffer;                 // read from the source, not yet read by every reader
    std::int64_t m_base = 0;                    // the index of m_buffer's first sample
    std::map<int, std::int64_t> m_positions;    // each reader's next sample
    int m_nextId = 1;

    // drops what every reader has read, and what is more than kKeep behind the newest
    void trim()
    {
        const std::int64_t end = m_base + static_cast<std::int64_t>(m_buffer.size());
        std::int64_t keepFrom = end;
        for (const auto& p : m_positions) {
            keepFrom = std::min(keepFrom, p.second);
        }
        keepFrom = std::max(keepFrom, end - kKeep);
        if (keepFrom > m_base)
        {
            m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(keepFrom - m_base));
            m_base = keepFrom;
        }
    }
};

#endif // INCLUDE_FEATURE_CELLULARFANOUT_H_
