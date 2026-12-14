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

#ifndef MODEMCELLULAR_CARRIERQUEUE_H_
#define MODEMCELLULAR_CARRIERQUEUE_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>

#include "export.h"

namespace modemcellular
{

// The audio of one carrier on its way to the transmitter. The network writes what it rendered
// for a received block; the transmitter reads at the rate of its own device. Both sample clocks
// differ a little (two crystals), so the reader resamples by a ratio close to 1 that keeps the
// queue at its fill: the lead of the transmitter over the receiver. The lead is the part of the
// round trip that this queue adds. The fill the queue keeps is the one it has in its first second
// (the target, less where the reader stands within the writer's blocks): it corrects only the drift
// of the clocks from then on, never an offset by resampling, which would move the bit rate of the
// signalling off its tolerance (NMT: 1200 +-0.1 Baud, about 83 ppm). In that first second the ratio
// is 1. An empty queue gives silence until it holds its lead again (the delay comes back at once
// instead of over minutes of resampling), then measures its fill again; each time it runs empty is
// counted. Written by one thread, read by another.
class MODEMCELLULAR_API CarrierQueue
{
public:
    // target: samples of lead the queue keeps; the queue starts with as much silence
    explicit CarrierQueue(size_t target);

    // the network's audio of a received block
    void push(const float* samples, size_t count);
    // count samples for the transmitter, ratio input samples per output sample (from ratio())
    void pull(float* samples, size_t count, double ratio);
    // the ratio that brings the fill back to the target; at most +-maxPpm from 1
    double ratio(double maxPpm = 200.0);

    size_t fill() const;
    size_t target() const { return m_target; }
    uint64_t underruns() const;     // times the queue ran empty
    void reset();

private:
    void runEmpty();

    mutable std::mutex m_mutex;
    std::deque<float> m_queue;
    size_t m_target;
    double m_position;              // 0..1 between the first two samples
    double m_smoothed;              // fill error, smoothed
    size_t m_measured;              // samples read while measuring the fill to keep
    double m_fillSum;               // fill times samples read while measuring
    double m_reference;             // the fill to keep, once measured
    uint64_t m_underruns;
    bool m_priming;                 // ran empty: silence until the lead is there again
};

} // namespace modemcellular

#endif // MODEMCELLULAR_CARRIERQUEUE_H_
