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

// The manufacturer of an ESN: the ends of the list, its gaps, the codes outside it, the text.

#include <cstdio>
#include <cstring>

#include "ampsesn.h"

using namespace modemamps;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static bool is(const char *got, const char *want)
{
    return got && std::strcmp(got, want) == 0;
}

int main()
{
    CHECK(is(ampsManufacturer(129), "Oki"));
    CHECK(is(ampsManufacturer(130), "Motorola, Inc."));
    CHECK(is(ampsManufacturer(159), "QUALCOMM, Incorporated"));
    CHECK(is(ampsManufacturer(176), "Samsung Communications"));
    CHECK(is(ampsManufacturer(190), "Kyocera Corporation"));
    CHECK(is(ampsManufacturer(219), "Nokia (TMC Co. Ltd.)"));
    CHECK(is(ampsManufacturer(231), "Ericsson Inc."));
    CHECK(!ampsManufacturer(179) && !ampsManufacturer(187));       // unassigned in the list
    CHECK(!ampsManufacturer(128) && !ampsManufacturer(0) && !ampsManufacturer(232) && !ampsManufacturer(255));

    const std::string text = ampsEsnText(0x82123456);
    std::printf("%s\n", text.c_str());
    CHECK(text == "0x82123456 (130-1193046, Motorola, Inc.)");
    CHECK(ampsEsnText(0x80000001) == "0x80000001 (128-000001)");

    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("ESN tests passed\n");
    return 0;
}
