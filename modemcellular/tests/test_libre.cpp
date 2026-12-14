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

// The library of the SIP calls as the build found it: its version, and its event loop with a
// datagram sent to itself on the loopback (what the SIP leg runs on), ended by the reply or a
// timeout.

#include <cstdio>
#include <cstdlib>
#include <string>

#include <re.h>
#include <rem.h>

#include "sipaudio.h"

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

struct Loop
{
    bool received = false;
    bool timedOut = false;
    std::string text;
};

static void onReceive(const struct sa *, struct mbuf *mb, void *arg)
{
    Loop *loop = static_cast<Loop *>(arg);
    loop->text.assign(reinterpret_cast<const char *>(mbuf_buf(mb)), mbuf_get_left(mb));
    loop->received = true;
    re_cancel();
}

static void onTimeout(void *arg)
{
    static_cast<Loop *>(arg)->timedOut = true;
    re_cancel();
}

// our G.711 against the library's: every code decodes alike (but the two mu-law zeros: G.711
// gives 0, the library +-2); each 16 bit value encodes alike or, at a boundary of two codes, to
// the neighbour code
static void testG711()
{
    using namespace modemcellular::sipaudio;
    int decodeDiffer = 0, encodeDiffer = 0, encodeFar = 0;
    for (int c = 0; c < 256; c++)
    {
        const bool zero = c == 0x7f || c == 0xff;
        decodeDiffer += !zero && ulawToLinear(static_cast<uint8_t>(c)) != g711_ulaw2pcm(static_cast<uint8_t>(c)) ? 1 : 0;
        decodeDiffer += alawToLinear(static_cast<uint8_t>(c)) != g711_alaw2pcm(static_cast<uint8_t>(c)) ? 1 : 0;
    }
    CHECK(ulawToLinear(0x7f) == 0 && ulawToLinear(0xff) == 0);
    for (int x = -32768; x <= 32767; x++)
    {
        const int16_t s = static_cast<int16_t>(x);
        const uint8_t ou = linearToUlaw(s), lu = g711_pcm2ulaw(s), oa = linearToAlaw(s), la = g711_pcm2alaw(s);
        encodeDiffer += (ou != lu ? 1 : 0) + (oa != la ? 1 : 0);
        // the two codes are neighbours: their values a step apart, never farther
        const int du = std::abs(ulawToLinear(ou) - ulawToLinear(lu)), da = std::abs(alawToLinear(oa) - alawToLinear(la));
        encodeFar += (du > std::abs(x) / 16 + 8 ? 1 : 0) + (da > std::abs(x) / 16 + 16 ? 1 : 0);
    }
    std::printf("G.711 against the library: %d codes decode differently, %d values encode differently, %d of them farther than a step\n",
        decodeDiffer, encodeDiffer, encodeFar);
    CHECK(decodeDiffer == 0 && encodeFar == 0);
}

int main()
{
    testG711();
    const char *version = sys_libre_version_get();
    std::printf("libre %s\n", version);
    CHECK(version && std::string(version).compare(0, 2, "4.") == 0);

    CHECK(libre_init() == 0);
    struct sa local;
    sa_set_str(&local, "127.0.0.1", 0);
    struct udp_sock *socket = nullptr;
    Loop loop;
    CHECK(udp_listen(&socket, &local, onReceive, &loop) == 0);
    CHECK(udp_local_get(socket, &local) == 0);

    struct mbuf *mb = mbuf_alloc(64);
    mbuf_write_str(mb, "OPTIONS sip:test SIP/2.0");
    mb->pos = 0;
    CHECK(udp_send(socket, &local, mb) == 0);
    mem_deref(mb);

    struct tmr timer;
    tmr_init(&timer);
    tmr_start(&timer, 2000, onTimeout, &loop);
    re_main(nullptr);
    tmr_cancel(&timer);

    CHECK(loop.received && !loop.timedOut);
    CHECK(loop.text == "OPTIONS sip:test SIP/2.0");
    std::printf("loopback datagram: %s\n", loop.received ? loop.text.c_str() : "(none)");

    mem_deref(socket);
    libre_close();

    if (g_failures == 0) {
        std::printf("all libre tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
