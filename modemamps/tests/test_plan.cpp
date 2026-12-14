///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Vasyl Samoilov <vasyl.samoilov@gmail.com>                  //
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

#include <cmath>
#include <cstdio>

#include "ampsplan.h"

using namespace modemamps;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static const AmpsVariant kAmps = AmpsVariant::Amps;
static const AmpsVariant kTacs = AmpsVariant::Tacs;
static const AmpsVariant kJtacs = AmpsVariant::Jtacs;

static bool near(double a, double b)
{
    return std::fabs(a - b) < 1.0;
}

// The frequencies of the test network (the reference log of 2026-11-24)
static void testFrequencies()
{
    AmpsChannelFrequency f;

    CHECK(ampsChannelFrequency(kAmps, 353, f) && near(f.downlink, 880.590e6) && near(f.uplink, 835.590e6));
    CHECK(ampsChannelFrequency(kAmps, 356, f) && near(f.downlink, 880.680e6));
    CHECK(ampsChannelFrequency(kAmps, 362, f) && near(f.downlink, 880.860e6) && near(f.uplink, 835.860e6));
    CHECK(ampsChannelFrequency(kAmps, 1, f) && near(f.downlink, 870.030e6));
    CHECK(ampsChannelFrequency(kAmps, 799, f) && near(f.downlink, 893.970e6));
    // 991..1023 below channel 1
    CHECK(ampsChannelFrequency(kAmps, 1023, f) && near(f.downlink, 870.000e6));
    CHECK(ampsChannelFrequency(kAmps, 991, f) && near(f.downlink, 869.040e6));
    CHECK(!ampsChannelFrequency(kAmps, 0, f) && !ampsChannelFrequency(kAmps, 800, f) && !ampsChannelFrequency(kAmps, 990, f));
    CHECK(!ampsChannelFrequency(kAmps, 1024, f));
}

// TACS and JTACS
static void testFrequenciesTacs()
{
    AmpsChannelFrequency f;

    CHECK(ampsChannelFrequency(kTacs, 1, f) && near(f.downlink, 935.0125e6) && near(f.uplink, 890.0125e6));
    CHECK(ampsChannelFrequency(kTacs, 323, f) && near(f.downlink, 943.0625e6) && near(f.uplink, 898.0625e6));
    CHECK(ampsChannelFrequency(kTacs, 600, f) && near(f.downlink, 949.9875e6));
    CHECK(!ampsChannelFrequency(kTacs, 0, f) && !ampsChannelFrequency(kTacs, 601, f));

    // the phone 55 MHz above the base station
    CHECK(ampsChannelFrequency(kJtacs, 1, f) && near(f.downlink, 860.0125e6) && near(f.uplink, 915.0125e6));
    CHECK(ampsChannelFrequency(kJtacs, 418, f) && near(f.downlink, 865.225e6) && near(f.uplink, 920.225e6));
    CHECK(ampsChannelFrequency(kJtacs, 799, f) && near(f.downlink, 869.9875e6));
    CHECK(ampsChannelFrequency(kJtacs, 801, f) && near(f.downlink, 843.0125e6) && near(f.uplink, 898.0125e6));
    CHECK(ampsChannelFrequency(kJtacs, 1039, f) && near(f.downlink, 845.9875e6));
    CHECK(ampsChannelFrequency(kJtacs, 1041, f) && near(f.downlink, 832.0125e6));
    CHECK(ampsChannelFrequency(kJtacs, 1199, f) && near(f.downlink, 833.9875e6));
    CHECK(ampsChannelFrequency(kJtacs, 1201, f) && near(f.downlink, 838.0125e6));
    CHECK(ampsChannelFrequency(kJtacs, 1600, f) && near(f.downlink, 843.0e6));
    CHECK(!ampsChannelFrequency(kJtacs, 0, f) && !ampsChannelFrequency(kJtacs, 800, f) && !ampsChannelFrequency(kJtacs, 1040, f));
    CHECK(!ampsChannelFrequency(kJtacs, 1200, f) && !ampsChannelFrequency(kJtacs, 1601, f));
}

static void testBands()
{
    CHECK(ampsBand(kAmps, 1) == "A" && ampsBand(kAmps, 333) == "A" && ampsBand(kAmps, 334) == "B" && ampsBand(kAmps, 666) == "B");
    CHECK(ampsBand(kAmps, 667) == "A'" && ampsBand(kAmps, 716) == "A'" && ampsBand(kAmps, 717) == "B'" && ampsBand(kAmps, 799) == "B'");
    CHECK(ampsBand(kAmps, 991) == "A''" && ampsBand(kAmps, 800).empty());
    CHECK(ampsControlChannel(kAmps, 313) && ampsControlChannel(kAmps, 354) && !ampsControlChannel(kAmps, 312) && !ampsControlChannel(kAmps, 355));

    CHECK(ampsBand(kTacs, 1) == "A" && ampsBand(kTacs, 300) == "A" && ampsBand(kTacs, 301) == "B" && ampsBand(kTacs, 600) == "B");
    CHECK(ampsBand(kTacs, 0).empty() && ampsBand(kTacs, 601).empty());
    CHECK(ampsControlChannel(kTacs, 23) && ampsControlChannel(kTacs, 43) && ampsControlChannel(kTacs, 323) && ampsControlChannel(kTacs, 343));
    CHECK(!ampsControlChannel(kTacs, 22) && !ampsControlChannel(kTacs, 44) && !ampsControlChannel(kTacs, 322) && !ampsControlChannel(kTacs, 344));
    CHECK(!ampsControlChannel(kTacs, 313));

    CHECK(ampsBand(kJtacs, 1) == "A" && ampsBand(kJtacs, 1600) == "A" && ampsBand(kJtacs, 800).empty());
    CHECK(ampsControlChannel(kJtacs, 418) && ampsControlChannel(kJtacs, 456) && !ampsControlChannel(kJtacs, 417) && !ampsControlChannel(kJtacs, 457));
}

// An invalid number and a control channel on a voice channel number are
// errors, a voice channel on a control channel number a notice; JTACS: a control channel on an odd
// number an error
static void testChecks()
{
    CHECK(ampsCheckCarrier(kAmps, 353, AmpsChannelType::ControlPaging).empty());
    CHECK(ampsCheckCarrier(kAmps, 356, AmpsChannelType::Voice).empty());
    CHECK(ampsCheckCarrier(kAmps, 353, AmpsChannelType::ControlPagingVoice).empty());

    auto i = ampsCheckCarrier(kAmps, 900, AmpsChannelType::Voice);
    CHECK(i.size() == 1 && i[0].error);
    i = ampsCheckCarrier(kAmps, 400, AmpsChannelType::ControlPaging);
    CHECK(i.size() == 1 && i[0].error && i[0].text.find("313 to 354") != std::string::npos);
    i = ampsCheckCarrier(kAmps, 340, AmpsChannelType::Voice);
    CHECK(i.size() == 1 && !i[0].error);
    // an odd control channel is fine for AMPS
    CHECK(ampsCheckCarrier(kAmps, 333, AmpsChannelType::ControlPaging).empty());

    CHECK(ampsCheckCarrier(kTacs, 23, AmpsChannelType::ControlPaging).empty());
    CHECK(ampsCheckCarrier(kTacs, 343, AmpsChannelType::ControlPagingVoice).empty());
    i = ampsCheckCarrier(kTacs, 353, AmpsChannelType::ControlPaging);
    CHECK(i.size() == 1 && i[0].error && i[0].text.find("23 to 43, 323 to 343") != std::string::npos);
    i = ampsCheckCarrier(kTacs, 601, AmpsChannelType::Voice);
    CHECK(i.size() == 1 && i[0].error);

    CHECK(ampsCheckCarrier(kJtacs, 418, AmpsChannelType::ControlPaging).empty());
    CHECK(ampsCheckCarrier(kJtacs, 419, AmpsChannelType::Voice).size() == 1);    // a notice: on a control channel number
    i = ampsCheckCarrier(kJtacs, 419, AmpsChannelType::ControlPaging);
    CHECK(i.size() == 1 && i[0].error && i[0].text.find("even") != std::string::npos);
    i = ampsCheckCarrier(kJtacs, 421, AmpsChannelType::ControlPagingVoice);
    CHECK(i.size() == 1 && i[0].error);
    i = ampsCheckCarrier(kJtacs, 800, AmpsChannelType::Voice);
    CHECK(i.size() == 1 && i[0].error);
}

int main()
{
    testFrequencies();
    testFrequenciesTacs();
    testBands();
    testChecks();

    if (g_failures == 0) {
        std::printf("all plan tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
