///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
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

// Self test of the one-byte LoRa sync word symbol mapping and its inverse, not built by default:
//   cmake --build <build dir> --target lorasynctest

#include <cstdio>

#include "util/lora_sync.h"

static int s_passed = 0;
static int s_failed = 0;

static void check(bool ok, const char *what)
{
    if (ok) {
        s_passed++;
    } else {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

// Capture vectors quoted in gr-lora_sdr PR #167 (SX1262)
static void testCaptureVectors()
{
    check(loraSyncWordSymbol(0x2, 1024) == 16, "0x2B SF10: high nibble on bin 16");
    check(loraSyncWordSymbol(0xB, 1024) == 984, "0x2B SF10: low nibble on bin 984");
    check(loraSyncWordSymbol(0x2, 2048) == 16, "0x2B SF11: high nibble on bin 16");
    check(loraSyncWordSymbol(0xB, 2048) == 2008, "0x2B SF11: low nibble on bin 2008");
    check(loraSyncWordSymbol(0xA, 4096) == 4048, "0xAB SF12: high nibble on bin 4048");
    check(loraSyncWordSymbol(0xB, 4096) == 4056, "0xAB SF12: low nibble on bin 4056");
}

// At SF7 (16 - n) * 8 == n * 8 modulo 128, so the mapping equals the old nibble * 8
static void testSf7Unchanged()
{
    for (unsigned int nibble = 0; nibble < 16; nibble++) {
        check(loraSyncWordSymbol(nibble, 128) == static_cast<int>(nibble * 8), "SF7: symbol equals nibble * 8");
    }
}

// Every nibble survives the wrap for SF 7..12
static void testRoundTrip()
{
    for (unsigned int sf = 7; sf <= 12; sf++)
    {
        const unsigned int symbolCount = 1U << sf;

        for (unsigned int nibble = 0; nibble < 16; nibble++)
        {
            const int bin = loraSyncWordSymbol(nibble, symbolCount);
            check((bin >= 0) && (static_cast<unsigned int>(bin) < symbolCount), "round trip: symbol in range");
            check(loraSyncWordNibble(bin, symbolCount) == nibble, "round trip: nibble recovered");
            check((bin != 1) && (bin != static_cast<int>(symbolCount) - 1), "round trip: no bin 1 or N-1");
            check((nibble == 0) || (bin != 0), "round trip: only nibble 0 maps to bin 0");
        }
    }
}

static void testInverseGuards()
{
    check(loraSyncWordNibble(-1, 1024) == 0, "inverse: negative bin");
    check(loraSyncWordNibble(1024, 1024) == 0, "inverse: bin at the symbol count");
    check(loraSyncWordNibble(100, 64) == 0, "inverse: symbol count below SF7");
    check(loraSyncWordNibble(984, 1024) == 0xB, "inverse: bin 984 at SF10 is nibble 0xB");
    // three bins of timing error either side of the symbol still recover the nibble
    check(loraSyncWordNibble(981, 1024) == 0xB, "inverse: bin 981 at SF10 is nibble 0xB");
    check(loraSyncWordNibble(987, 1024) == 0xB, "inverse: bin 987 at SF10 is nibble 0xB");
}

int main()
{
    testCaptureVectors();
    testSf7Unchanged();
    testRoundTrip();
    testInverseGuards();
    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed == 0 ? 0 : 1;
}
