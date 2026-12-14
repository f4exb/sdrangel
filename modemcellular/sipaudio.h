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

#ifndef MODEMCELLULAR_SIPAUDIO_H_
#define MODEMCELLULAR_SIPAUDIO_H_

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "export.h"

namespace modemcellular
{

// The speech of a SIP call: the codecs of its RTP packets, the jitter buffer that orders them,
// and the touch tones that come as events. 8 kHz mono, 20 ms packets (kAudioFrameSamples), the
// samples as the router has them (1.0 = the network's speech reference).
namespace sipaudio
{
    enum class Codec
    {
        L16,        // linear 16 bit, network byte order (RFC 3551), dynamic payload type
        Pcmu,       // G.711 mu-law, payload type 0
        Pcma        // G.711 A-law, payload type 8
    };

    // the reference (1.0) is a sine of 0 dBm0: G.711's full scale is 3.14 dB above it (A-law;
    // mu-law 3.17 dB), so speech up to +3 dB of the reference passes unclipped
    constexpr double kReferenceAmplitude = 22706.0;

    // exported: the plugins use them (a Windows DLL exports only what is marked)
    MODEMCELLULAR_API const char *codecName(Codec codec);             // "L16", "PCMU", "PCMA" (the SDP encoding name)
    MODEMCELLULAR_API bool codecFromName(const std::string& name, Codec& codec);     // any case
    MODEMCELLULAR_API int staticPayloadType(Codec codec);             // 0, 8; L16: -1 (dynamic)
    MODEMCELLULAR_API int bytesPerSample(Codec codec);

    MODEMCELLULAR_API uint8_t linearToUlaw(int16_t sample);
    MODEMCELLULAR_API int16_t ulawToLinear(uint8_t code);
    MODEMCELLULAR_API uint8_t linearToAlaw(int16_t sample);
    MODEMCELLULAR_API int16_t alawToLinear(uint8_t code);

    // samples (1.0 = the reference) to the payload of one packet, and back
    MODEMCELLULAR_API void encode(Codec codec, const float *samples, int count, std::vector<uint8_t>& payload);
    MODEMCELLULAR_API int decode(Codec codec, const uint8_t *payload, size_t size, float *samples, int maxCount);

    // The packets as they arrive, out in the order of their timestamps: playing starts when
    // `depth` samples wait; a packet missing at its time is silence (and late packets are
    // dropped); more than `limit` waiting drops the oldest down to `depth`. A jump of the
    // timestamps or the synchronisation source (a new stream) starts again.
    class MODEMCELLULAR_API JitterBuffer
    {
    public:
        explicit JitterBuffer(int depth = 2 * 160, int limit = 10 * 160);

        void put(uint32_t timestamp, uint32_t ssrc, const float *samples, int count);
        // always count samples: speech, or silence while it fills or lacks a packet
        void get(float *samples, int count);
        void reset();

        int waiting() const;            // samples from the play position to the newest
        uint64_t lost() const { return m_lost; }        // samples played as silence for a missing packet
        uint64_t late() const { return m_late; }        // packets that came after their time
        uint64_t dropped() const { return m_dropped; }  // samples dropped above the limit
        uint64_t underruns() const { return m_underruns; }  // times it ran dry while playing

    private:
        int m_depth;
        int m_limit;
        bool m_started;
        bool m_playing;
        uint32_t m_ssrc;
        // the timestamps on a 64 bit clock (unwrapped around the last one that came): the 32 bit
        // timestamp wraps within a stream
        int64_t m_last;                         // the last timestamp that came
        int64_t m_play;                         // the timestamp of the next sample out
        std::map<int64_t, std::vector<float>> m_packets;    // by timestamp
        uint64_t m_lost;
        uint64_t m_late;
        uint64_t m_dropped;
        uint64_t m_underruns = 0;
    };

    // Touch tones into speech: a key is a 100 ms tone (the two frequencies of DTMF) and a 60 ms
    // pause, the keys in turn.
    class MODEMCELLULAR_API ToneInserter
    {
    public:
        void key(char key);             // 0-9, *, #, A-D; others are ignored
        void add(float *samples, int count);
        bool busy() const { return !m_keys.empty(); }

    private:
        std::deque<char> m_keys;
        int m_position = 0;
    };

    // the two DTMF frequencies of a key; false for a key that has none
    MODEMCELLULAR_API bool dtmfFrequencies(char key, double& low, double& high);
    // the event code of RFC 4733 (0-9, 10 *, 11 #, 12-15 A-D) and back; -1 / 0 for none
    MODEMCELLULAR_API int dtmfEvent(char key);
    MODEMCELLULAR_API char dtmfKey(int event);
}

} // namespace modemcellular

#endif // MODEMCELLULAR_SIPAUDIO_H_
