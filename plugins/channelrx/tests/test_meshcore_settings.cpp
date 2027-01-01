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

#include "meshcoredemodsettings.h"
#include "meshcoremodsettings.h"

#include <climits>
#include <cstdio>
#include <cstdlib>

namespace
{

#define REQUIRE(cond, msg) do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d): %s\n", msg, __LINE__, #cond); \
            std::abort(); \
        } \
        std::printf("  ok: %s\n", msg); \
    } while (0)

void testDemodValidate()
{
    MeshcoreDemodSettings settings;

    settings.m_bandwidthIndex = -1;
    settings.validate();
    REQUIRE(settings.m_bandwidthIndex == 0, "demod bandwidth index -1 clamped to 0");

    settings.m_bandwidthIndex = MeshcoreDemodSettings::nbBandwidths;
    settings.validate();
    REQUIRE(settings.m_bandwidthIndex == 0, "demod bandwidth index nbBandwidths clamped to 0");

    settings.m_spreadFactor = 4;
    settings.validate();
    REQUIRE(settings.m_spreadFactor == 7, "demod spread factor 4 clamped to 7");

    settings.m_spreadFactor = 13;
    settings.validate();
    REQUIRE(settings.m_spreadFactor == 7, "demod spread factor 13 clamped to 7");

    settings.m_preambleChirps = 3;
    settings.validate();
    REQUIRE(settings.m_preambleChirps == 8, "demod preamble 3 clamped to 8");

    settings.m_preambleChirps = 33;
    settings.validate();
    REQUIRE(settings.m_preambleChirps == 8, "demod preamble 33 clamped to 8");

    settings.m_bandwidthIndex = 1;
    settings.m_spreadFactor = 8;
    settings.m_preambleChirps = 16;
    settings.validate();
    REQUIRE(settings.m_bandwidthIndex == 1, "demod valid bandwidth index preserved");
    REQUIRE(settings.m_spreadFactor == 8, "demod valid spread factor preserved");
    REQUIRE(settings.m_preambleChirps == 16, "demod valid preamble preserved");
}

void testModValidate()
{
    MeshcoreModSettings settings;

    settings.m_bandwidthIndex = -1;
    settings.validate();
    REQUIRE(settings.m_bandwidthIndex == 0, "mod bandwidth index -1 clamped to 0");

    settings.m_bandwidthIndex = MeshcoreModSettings::nbBandwidths;
    settings.validate();
    REQUIRE(settings.m_bandwidthIndex == 0, "mod bandwidth index nbBandwidths clamped to 0");

    settings.m_spreadFactor = 4;
    settings.validate();
    REQUIRE(settings.m_spreadFactor == 7, "mod spread factor 4 clamped to 7");

    settings.m_spreadFactor = 13;
    settings.validate();
    REQUIRE(settings.m_spreadFactor == 7, "mod spread factor 13 clamped to 7");

    settings.m_bandwidthIndex = 1;
    settings.m_spreadFactor = 8;
    settings.validate();
    REQUIRE(settings.m_bandwidthIndex == 1, "mod valid bandwidth index preserved");
    REQUIRE(settings.m_spreadFactor == 8, "mod valid spread factor preserved");

    settings.m_spreadFactor = 7;
    settings.m_deBits = -1;
    settings.validate();
    REQUIRE(settings.m_deBits == 2, "mod deBits -1 clamped to spreadFactor - 5");

    settings.m_spreadFactor = 7;
    settings.m_deBits = 3;
    settings.validate();
    REQUIRE(settings.m_deBits == 2, "mod deBits 3 clamped to spreadFactor - 5");

    settings.m_spreadFactor = 7;
    settings.m_deBits = INT_MIN;
    settings.validate();
    REQUIRE(settings.m_deBits == 2, "mod deBits INT_MIN clamped to spreadFactor - 5");

    settings.m_spreadFactor = 7;
    settings.m_deBits = 2;
    settings.validate();
    REQUIRE(settings.m_deBits == 2, "mod valid deBits 2 with SF 7 preserved");

    settings.m_spreadFactor = 5;
    settings.m_deBits = 0;
    settings.validate();
    REQUIRE(settings.m_deBits == 0, "mod valid deBits 0 with SF 5 preserved");
}

} // namespace

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;

    std::printf("meshcore settings validation test\n");
    std::printf("[1] testDemodValidate\n");
    testDemodValidate();
    std::printf("[2] testModValidate\n");
    testModValidate();
    std::printf("\nALL OK\n");
    return 0;
}
