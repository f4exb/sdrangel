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

#include "meshcoredemodsink.h"

#include <cmath>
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

void testUpBinResidual()
{
    const unsigned int n = 32U;

    // The fractional part returned alongside the residual: kres folded into (-0.5, 0.5]
    auto fracOf = [](double peak) {
        const double kres = std::fmod(peak, 1.0);
        return kres - (kres > 0.5 ? 1.0 : 0.0);
    };

    REQUIRE(MeshcoreDemodSink::loRaUpBinResidual(10.2, fracOf(10.2), n) == 10,
            "peak 10.2 yields integer bin 10");
    REQUIRE(std::fabs(fracOf(10.2) - 0.2) < 1e-12, "peak 10.2 keeps fractional STO +0.2");

    REQUIRE(MeshcoreDemodSink::loRaUpBinResidual(10.8, fracOf(10.8), n) == 11,
            "peak 10.8 folds to integer bin 11");
    REQUIRE(std::fabs(fracOf(10.8) + 0.2) < 1e-12, "peak 10.8 keeps fractional STO -0.2");

    REQUIRE(MeshcoreDemodSink::loRaUpBinResidual(0.75, fracOf(0.75), n) == 1,
            "peak 0.75 yields bin residual 1 (one-shot shift applies)");

    REQUIRE(MeshcoreDemodSink::loRaUpBinResidual(31.75, fracOf(31.75), n) == 0,
            "peak 31.75 wraps across the N boundary to bin residual 0");

    REQUIRE(MeshcoreDemodSink::loRaUpBinResidual(3.5, fracOf(3.5), n) == 3,
            "half-bin tie 3.5 resolves to bin 3");

    REQUIRE(MeshcoreDemodSink::loRaUpBinResidual(-0.25, fracOf(-0.25), n) == 0,
            "negative peak -0.25 resolves to bin 0");
}

} // namespace

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;

    std::printf("meshcore upchirp FFT bin residual test\n");
    std::printf("[1] testUpBinResidual\n");
    testUpBinResidual();
    std::printf("\nALL OK\n");
    return 0;
}
