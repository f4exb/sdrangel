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

#include "sipaudio.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

#include "calltypes.h"

namespace modemcellular
{
namespace sipaudio
{

const char *codecName(Codec codec)
{
    switch (codec)
    {
    case Codec::Pcmu: return "PCMU";
    case Codec::Pcma: return "PCMA";
    case Codec::L16: break;
    }
    return "L16";
}

bool codecFromName(const std::string& name, Codec& codec)
{
    std::string upper = name;
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    for (Codec c : {Codec::L16, Codec::Pcmu, Codec::Pcma})
    {
        if (upper == codecName(c))
        {
            codec = c;
            return true;
        }
    }
    return false;
}

int staticPayloadType(Codec codec)
{
    switch (codec)
    {
    case Codec::Pcmu: return 0;
    case Codec::Pcma: return 8;
    case Codec::L16: break;
    }
    return -1;
}

int bytesPerSample(Codec codec)
{
    return codec == Codec::L16 ? 2 : 1;
}

// G.711 (ITU-T G.711): mu-law with the bias 0x84 on the 14 bit magnitude, A-law in 8 segments
// of the 13 bit value; the inverted bits as the standard sends them.

uint8_t linearToUlaw(int16_t sample)
{
    const int kBias = 0x84;
    const int kClip = 32635;
    int value = sample;
    const int sign = value < 0 ? 0x80 : 0x00;
    if (value < 0) {
        value = -value;
    }
    value = std::min(value, kClip) + kBias;
    int exponent = 7;
    for (int mask = 0x4000; (value & mask) == 0 && exponent > 0; exponent--, mask >>= 1) {
    }
    const int mantissa = (value >> (exponent + 3)) & 0x0f;
    return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
}

int16_t ulawToLinear(uint8_t code)
{
    const int kBias = 0x84;
    const int c = static_cast<uint8_t>(~code);
    const int exponent = (c >> 4) & 0x07;
    const int mantissa = c & 0x0f;
    const int magnitude = (((mantissa << 3) + kBias) << exponent) - kBias;
    return static_cast<int16_t>((c & 0x80) ? -magnitude : magnitude);
}

uint8_t linearToAlaw(int16_t sample)
{
    static const int segmentEnd[8] = {0x1f, 0x3f, 0x7f, 0xff, 0x1ff, 0x3ff, 0x7ff, 0xfff};
    int value = sample >> 3;
    int mask;
    if (value >= 0)
    {
        mask = 0xd5;
    }
    else
    {
        mask = 0x55;
        value = -value - 1;
    }
    int segment = 0;
    while (segment < 8 && value > segmentEnd[segment]) {
        segment++;
    }
    if (segment >= 8) {
        return static_cast<uint8_t>(0x7f ^ mask);
    }
    int code = segment << 4;
    code |= segment < 2 ? (value >> 1) & 0x0f : (value >> segment) & 0x0f;
    return static_cast<uint8_t>(code ^ mask);
}

int16_t alawToLinear(uint8_t code)
{
    const int c = code ^ 0x55;
    int value = (c & 0x0f) << 4;
    const int segment = (c & 0x70) >> 4;
    switch (segment)
    {
    case 0:
        value += 8;
        break;
    case 1:
        value += 0x108;
        break;
    default:
        value += 0x108;
        value <<= segment - 1;
        break;
    }
    return static_cast<int16_t>((c & 0x80) ? value : -value);
}

static int16_t toLinear(float sample)
{
    const double v = std::round(static_cast<double>(sample) * kReferenceAmplitude);
    return static_cast<int16_t>(std::max(-32768.0, std::min(32767.0, v)));
}

void encode(Codec codec, const float *samples, int count, std::vector<uint8_t>& payload)
{
    payload.resize(static_cast<size_t>(count * bytesPerSample(codec)));
    for (int i = 0; i < count; i++)
    {
        const int16_t s = toLinear(samples[i]);
        switch (codec)
        {
        case Codec::L16:
            payload[static_cast<size_t>(2 * i)] = static_cast<uint8_t>((static_cast<uint16_t>(s) >> 8) & 0xff);
            payload[static_cast<size_t>(2 * i + 1)] = static_cast<uint8_t>(static_cast<uint16_t>(s) & 0xff);
            break;
        case Codec::Pcmu:
            payload[static_cast<size_t>(i)] = linearToUlaw(s);
            break;
        case Codec::Pcma:
            payload[static_cast<size_t>(i)] = linearToAlaw(s);
            break;
        }
    }
}

int decode(Codec codec, const uint8_t *payload, size_t size, float *samples, int maxCount)
{
    const int count = std::min(maxCount, static_cast<int>(size / static_cast<size_t>(bytesPerSample(codec))));
    for (int i = 0; i < count; i++)
    {
        int16_t s = 0;
        switch (codec)
        {
        case Codec::L16:
            s = static_cast<int16_t>((payload[2 * i] << 8) | payload[2 * i + 1]);
            break;
        case Codec::Pcmu:
            s = ulawToLinear(payload[i]);
            break;
        case Codec::Pcma:
            s = alawToLinear(payload[i]);
            break;
        }
        samples[i] = static_cast<float>(s / kReferenceAmplitude);
    }
    return count;
}

// ---- jitter buffer ----

// a stream's first timestamp on the 64 bit clock: the 32 bit one above 2^32, so the clock stays
// positive when the stream goes back from there
static constexpr int64_t kStreamBase = static_cast<int64_t>(1) << 32;

JitterBuffer::JitterBuffer(int depth, int limit) :
    m_depth(depth),
    m_limit(std::max(limit, depth + kAudioFrameSamples)),
    m_started(false),
    m_playing(false),
    m_ssrc(0),
    m_last(0),
    m_play(0),
    m_lost(0),
    m_late(0),
    m_dropped(0)
{
}

void JitterBuffer::reset()
{
    m_packets.clear();
    m_started = false;
    m_playing = false;
}

int JitterBuffer::waiting() const
{
    if (m_packets.empty()) {
        return 0;
    }
    const auto last = std::prev(m_packets.end());
    const int64_t end = last->first + static_cast<int64_t>(last->second.size());
    const int64_t from = m_playing ? m_play : m_packets.begin()->first;
    return static_cast<int>(std::max<int64_t>(0, end - from));
}

void JitterBuffer::put(uint32_t timestamp, uint32_t ssrc, const float *samples, int count)
{
    if (count <= 0) {
        return;
    }
    // the timestamp on the 64 bit clock: the nearest to the last one of the stream
    const bool sameStream = m_started && ssrc == m_ssrc;
    int64_t ts = sameStream ? m_last + static_cast<int32_t>(timestamp - static_cast<uint32_t>(m_last)) : kStreamBase + timestamp;
    // a new stream, or a jump of more than 2 s: start again
    const int64_t reference = m_playing ? m_play : (m_packets.empty() ? ts : m_packets.begin()->first);
    if (!sameStream || std::llabs(ts - reference) > 2 * kAudioSampleRate)
    {
        reset();
        m_started = true;
        m_ssrc = ssrc;
        ts = kStreamBase + timestamp;
    }
    m_last = ts;
    if (m_playing && ts + count <= m_play)
    {
        m_late++;
        return;
    }
    m_packets[ts].assign(samples, samples + count);
    // too much waiting (the far end sends faster, or a burst): the oldest goes
    const int waiting = this->waiting();
    if (waiting > m_limit)
    {
        const auto last = std::prev(m_packets.end());
        const int64_t end = last->first + static_cast<int64_t>(last->second.size());
        const int64_t from = end - m_depth;
        m_dropped += static_cast<uint64_t>(waiting - m_depth);
        m_play = from;
        m_playing = true;
        while (!m_packets.empty() && m_packets.begin()->first + static_cast<int64_t>(m_packets.begin()->second.size()) <= from) {
            m_packets.erase(m_packets.begin());
        }
    }
}

void JitterBuffer::get(float *samples, int count)
{
    std::fill(samples, samples + count, 0.0f);
    if (!m_playing)
    {
        if (m_packets.empty() || waiting() < m_depth) {
            return;
        }
        m_playing = true;
        m_play = m_packets.begin()->first;
    }
    for (int i = 0; i < count; i++)
    {
        // the packets that ended before the play position are done
        while (!m_packets.empty() && m_packets.begin()->first + static_cast<int64_t>(m_packets.begin()->second.size()) <= m_play) {
            m_packets.erase(m_packets.begin());
        }
        if (m_packets.empty())
        {
            // run dry: fill again before playing on
            m_playing = false;
            m_underruns++;
            return;
        }
        const auto& first = *m_packets.begin();
        const int64_t offset = m_play - first.first;
        if (offset >= 0) {
            samples[i] = first.second[static_cast<size_t>(offset)];
        } else {
            m_lost++;       // the packet of this time did not come
        }
        m_play++;
    }
}

// ---- touch tones ----

bool dtmfFrequencies(char key, double& low, double& high)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double lows[4] = {697.0, 770.0, 852.0, 941.0};
    static const double highs[4] = {1209.0, 1336.0, 1477.0, 1633.0};
    const char k = static_cast<char>(std::toupper(static_cast<unsigned char>(key)));
    for (int i = 0; i < 16; i++)
    {
        if (keys[i] == k)
        {
            low = lows[i / 4];
            high = highs[i % 4];
            return true;
        }
    }
    return false;
}

int dtmfEvent(char key)
{
    const char k = static_cast<char>(std::toupper(static_cast<unsigned char>(key)));
    if (k >= '0' && k <= '9') {
        return k - '0';
    }
    switch (k)
    {
    case '*': return 10;
    case '#': return 11;
    case 'A': return 12;
    case 'B': return 13;
    case 'C': return 14;
    case 'D': return 15;
    default: return -1;
    }
}

char dtmfKey(int event)
{
    static const char keys[] = "0123456789*#ABCD";
    return event >= 0 && event < 16 ? keys[event] : 0;
}

void ToneInserter::key(char key)
{
    double low, high;
    if (dtmfFrequencies(key, low, high)) {
        m_keys.push_back(key);
    }
}

void ToneInserter::add(float *samples, int count)
{
    const int toneSamples = kAudioSampleRate / 10;          // 100 ms
    const int pauseSamples = kAudioSampleRate * 6 / 100;    // 60 ms
    const double level = 0.5;                               // each tone 6 dB below the reference
    for (int i = 0; i < count && !m_keys.empty(); i++)
    {
        double low, high;
        if (m_position < toneSamples && dtmfFrequencies(m_keys.front(), low, high))
        {
            const double t = static_cast<double>(m_position) / kAudioSampleRate;
            samples[i] += static_cast<float>(level * (std::sin(2.0 * M_PI * low * t) + std::sin(2.0 * M_PI * high * t)));
        }
        if (++m_position >= toneSamples + pauseSamples)
        {
            m_position = 0;
            m_keys.pop_front();
        }
    }
}

} // namespace sipaudio
} // namespace modemcellular
