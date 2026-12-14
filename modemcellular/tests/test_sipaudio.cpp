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

// The speech of a SIP call: G.711 against its fixed points and its quantisation, L16 exact, the
// level of the reference, the jitter buffer (order, loss, lateness, limit, a new stream) and the
// touch tones.

#include <cmath>
#include <cstdio>
#include <vector>

#include "calltypes.h"
#include "sipaudio.h"

using namespace modemcellular;
using namespace modemcellular::sipaudio;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static double rmsDb(const std::vector<float>& s)
{
    double sum = 0.0;
    for (float v : s) {
        sum += static_cast<double>(v) * v;
    }
    return 10.0 * std::log10(sum / static_cast<double>(s.size()) + 1e-30);
}

// the G.711 fixed points, and every 16 bit value back within its quantisation step
static void testG711()
{
    CHECK(linearToUlaw(0) == 0xff);
    CHECK(ulawToLinear(0x80) == 32124 && ulawToLinear(0x00) == -32124);
    CHECK(linearToAlaw(0) == 0xd5);
    CHECK(alawToLinear(0xaa) == 32256 && alawToLinear(0x2a) == -32256);
    int worstU = 0, worstA = 0;
    bool monotonic = true;
    int lastU = -40000, lastA = -40000;
    for (int x = -32768; x <= 32767; x++)
    {
        const int u = ulawToLinear(linearToUlaw(static_cast<int16_t>(x)));
        const int a = alawToLinear(linearToAlaw(static_cast<int16_t>(x)));
        // the step grows with the level: at most 1/16 of it plus the smallest step
        const int allowedU = std::abs(x) / 16 + 8;
        const int allowedA = std::abs(x) / 16 + 16;
        if (std::abs(x) <= 32124) {
            worstU = std::max(worstU, std::abs(u - x) - allowedU);
        }
        worstA = std::max(worstA, std::abs(a - x) - allowedA);
        monotonic = monotonic && u >= lastU && a >= lastA;
        lastU = u;
        lastA = a;
    }
    std::printf("G.711 round trip: beyond the step mu-law %d, A-law %d, monotonic %s\n", worstU, worstA, monotonic ? "yes" : "NO");
    CHECK(worstU <= 0 && worstA <= 0 && monotonic);
}

// L16 exact; a sine of the reference keeps its level through each codec
static void testCodecs()
{
    std::vector<float> in(160), out(160);
    for (int i = 0; i < 160; i++) {
        in[static_cast<size_t>(i)] = static_cast<float>(std::round((i - 80) * 300.0) / kReferenceAmplitude);
    }
    std::vector<uint8_t> payload;
    encode(Codec::L16, in.data(), 160, payload);
    CHECK(payload.size() == 320);
    CHECK(decode(Codec::L16, payload.data(), payload.size(), out.data(), 160) == 160);
    bool exact = true;
    for (int i = 0; i < 160; i++) {
        exact = exact && std::fabs(out[static_cast<size_t>(i)] - in[static_cast<size_t>(i)]) < 1e-6f;
    }
    CHECK(exact);
    // the first sample, -24000, in network byte order
    CHECK(payload[0] == 0xa2 && payload[1] == 0x40);

    for (int i = 0; i < 160; i++) {
        in[static_cast<size_t>(i)] = static_cast<float>(std::sin(2.0 * M_PI * 1000.0 * i / 8000.0));
    }
    const double reference = rmsDb(in);
    for (Codec c : {Codec::L16, Codec::Pcmu, Codec::Pcma})
    {
        encode(c, in.data(), 160, payload);
        CHECK(payload.size() == static_cast<size_t>(160 * bytesPerSample(c)));
        decode(c, payload.data(), payload.size(), out.data(), 160);
        const double level = rmsDb(out) - reference;
        std::printf("%s: the reference comes back at %+.3f dB\n", codecName(c), level);
        CHECK(std::fabs(level) < 0.1);
    }
    Codec c;
    CHECK(codecFromName("pcmu", c) && c == Codec::Pcmu && codecFromName("L16", c) && c == Codec::L16 && !codecFromName("G729", c));
    CHECK(staticPayloadType(Codec::Pcmu) == 0 && staticPayloadType(Codec::Pcma) == 8 && staticPayloadType(Codec::L16) == -1);
}

static std::vector<float> packet(int index)
{
    std::vector<float> p(160);
    for (int i = 0; i < 160; i++) {
        p[static_cast<size_t>(i)] = static_cast<float>(index * 1000 + i) / 100000.0f;
    }
    return p;
}

// in order, reordered, a packet lost, one late, too many at once, a new stream
static void testJitter()
{
    const uint32_t ssrc = 0x1234, t0 = 4000000000u;     // near the wrap of the timestamps
    std::vector<float> out(160);

    // fills to two packets, then plays them in order; a swapped pair comes out in order
    {
        JitterBuffer jb;
        jb.put(t0, ssrc, packet(0).data(), 160);
        jb.get(out.data(), 160);
        CHECK(out[0] == 0.0f && out[159] == 0.0f);      // filling
        jb.put(t0 + 320, ssrc, packet(2).data(), 160);  // 2 before 1
        jb.put(t0 + 160, ssrc, packet(1).data(), 160);
        bool right = true;
        for (int k = 0; k < 3; k++)
        {
            jb.get(out.data(), 160);
            right = right && out[0] == packet(k)[0] && out[159] == packet(k)[159];
            jb.put(t0 + static_cast<uint32_t>(160 * (k + 3)), ssrc, packet(k + 3).data(), 160);
        }
        CHECK(right);
        CHECK(jb.lost() == 0 && jb.late() == 0);
        // across the wrap of the 32 bit timestamp
        for (int k = 3; k < 30; k++)
        {
            jb.get(out.data(), 160);
            right = right && out[0] == packet(k)[0];
            jb.put(t0 + static_cast<uint32_t>(160 * (k + 3)), ssrc, packet(k + 3).data(), 160);
        }
        CHECK(right && jb.lost() == 0);
    }
    // a packet that never comes is silence; when it comes late it is dropped
    {
        JitterBuffer jb;
        for (int k : {0, 1, 3, 4}) {
            jb.put(t0 + static_cast<uint32_t>(160 * k), ssrc, packet(k).data(), 160);
        }
        jb.get(out.data(), 160);
        jb.get(out.data(), 160);
        jb.get(out.data(), 160);
        CHECK(out[0] == 0.0f && out[159] == 0.0f && jb.lost() == 160);
        jb.put(t0 + 320, ssrc, packet(2).data(), 160);
        CHECK(jb.late() == 1);
        jb.get(out.data(), 160);
        CHECK(out[0] == packet(3)[0]);
    }
    // a burst above the limit: the oldest goes, the depth stays
    {
        JitterBuffer jb(320, 1600);
        for (int k = 0; k < 20; k++) {
            jb.put(t0 + static_cast<uint32_t>(160 * k), ssrc, packet(k).data(), 160);
        }
        std::printf("burst of 20 packets: %d samples wait, %llu dropped\n", jb.waiting(), static_cast<unsigned long long>(jb.dropped()));
        CHECK(jb.waiting() <= 1600 && jb.dropped() > 0);
        jb.get(out.data(), 160);
        CHECK(out[0] == packet(20 - (jb.waiting() + 160) / 160)[0]);
    }
    // a new source starts again (its timestamps are its own)
    {
        JitterBuffer jb;
        jb.put(t0, ssrc, packet(0).data(), 160);
        jb.put(t0 + 160, ssrc, packet(1).data(), 160);
        jb.get(out.data(), 160);
        jb.put(77, ssrc + 1, packet(5).data(), 160);
        jb.put(77 + 160, ssrc + 1, packet(6).data(), 160);
        jb.get(out.data(), 160);
        CHECK(out[0] == packet(5)[0]);
    }
    // run dry: silence, then it fills again
    {
        JitterBuffer jb;
        jb.put(t0, ssrc, packet(0).data(), 160);
        jb.put(t0 + 160, ssrc, packet(1).data(), 160);
        jb.get(out.data(), 160);
        jb.get(out.data(), 160);
        jb.get(out.data(), 160);
        CHECK(out[0] == 0.0f);
        jb.put(t0 + 320, ssrc, packet(2).data(), 160);
        jb.get(out.data(), 160);
        CHECK(out[0] == 0.0f);      // one packet: still filling
        jb.put(t0 + 480, ssrc, packet(3).data(), 160);
        jb.get(out.data(), 160);
        CHECK(out[0] == packet(2)[0]);
    }
    // across the wrap of the 32 bit timestamp (a packet spans it): every sample in order, none
    // lost; a burst across it is trimmed to the depth like any other
    {
        const uint32_t tw = 0xFFFFFFFFu - 400u;
        JitterBuffer jb;
        jb.put(tw, ssrc, packet(0).data(), 160);
        jb.put(tw + 160, ssrc, packet(1).data(), 160);
        bool right = true;
        for (int k = 0; k < 10; k++)
        {
            jb.get(out.data(), 160);
            right = right && out[0] == packet(k)[0] && out[159] == packet(k)[159];
            jb.put(tw + static_cast<uint32_t>(160 * (k + 2)), ssrc, packet(k + 2).data(), 160);
        }
        std::printf("across the wrap: %llu samples lost, %d waiting\n", static_cast<unsigned long long>(jb.lost()), jb.waiting());
        CHECK(right);
        CHECK(jb.lost() == 0 && jb.late() == 0 && jb.underruns() == 0);
        CHECK(jb.waiting() == 320);

        JitterBuffer burst(320, 1600);
        for (int k = 0; k < 20; k++) {
            burst.put(tw - 1600u + static_cast<uint32_t>(160 * k), ssrc, packet(k).data(), 160);
        }
        std::printf("burst across the wrap: %d samples wait, %llu dropped\n", burst.waiting(),
            static_cast<unsigned long long>(burst.dropped()));
        CHECK(burst.waiting() <= 1600 && burst.dropped() > 0);
        burst.get(out.data(), 160);
        CHECK(out[0] == packet(20 - (burst.waiting() + 160) / 160)[0]);
    }
}

static double goertzel(const std::vector<float>& s, int from, int count, double f)
{
    const double w = 2.0 * M_PI * f / 8000.0, c = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (int i = from; i < from + count; i++)
    {
        const double s0 = s[static_cast<size_t>(i)] + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return std::sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / (count / 2.0);
}

// a key is its two tones for 100 ms, then 60 ms of nothing
static void testTones()
{
    ToneInserter tones;
    tones.key('5');
    tones.key('#');
    tones.key('x');                 // no such key
    std::vector<float> s(8000, 0.0f);
    tones.add(s.data(), 8000);
    CHECK(!tones.busy());
    const double a770 = goertzel(s, 0, 800, 770.0), a1336 = goertzel(s, 0, 800, 1336.0), a697 = goertzel(s, 0, 800, 697.0);
    const double hash941 = goertzel(s, 1280, 800, 941.0), hash1477 = goertzel(s, 1280, 800, 1477.0);
    std::printf("key 5: 770 Hz %.2f, 1336 Hz %.2f, 697 Hz %.2f; key #: 941 Hz %.2f, 1477 Hz %.2f\n", a770, a1336, a697, hash941, hash1477);
    CHECK(a770 > 0.45 && a1336 > 0.45 && a697 < 0.1 && hash941 > 0.45 && hash1477 > 0.45);
    double pause = 0.0, after = 0.0;
    for (int i = 800; i < 1280; i++) {
        pause = std::max(pause, static_cast<double>(std::fabs(s[static_cast<size_t>(i)])));
    }
    for (int i = 2560; i < 8000; i++) {
        after = std::max(after, static_cast<double>(std::fabs(s[static_cast<size_t>(i)])));
    }
    CHECK(pause == 0.0 && after == 0.0);
    CHECK(dtmfEvent('*') == 10 && dtmfEvent('#') == 11 && dtmfEvent('d') == 15 && dtmfEvent('x') == -1);
    CHECK(dtmfKey(0) == '0' && dtmfKey(11) == '#' && dtmfKey(16) == 0);
}

int main()
{
    testG711();
    testCodecs();
    testJitter();
    testTones();

    if (g_failures == 0) {
        std::printf("all sip audio tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
