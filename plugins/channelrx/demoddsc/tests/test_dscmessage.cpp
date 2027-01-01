///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 SDRangel contributors                                      //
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

#include <cstdio>
#include <initializer_list>

#include <QByteArray>
#include <QDateTime>

#include "util/dsc.h"

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

// Appends the ECC, which is the XOR of all symbols except one of the two format specifiers
static DSCMessage decode(std::initializer_list<int> symbols)
{
    QByteArray data;
    char ecc = 0;

    for (int symbol : symbols) {
        data.append((char) symbol);
    }
    for (int i = 1; i < data.size(); i++) {
        ecc ^= data[i];
    }

    data.append(ecc);
    return DSCMessage(data, QDateTime());
}

static QString position(const char *latitude, const char *longitude)
{
    return QString::fromUtf8(latitude) + " " + QString::fromUtf8(longitude);
}

static void testDistressAlert()
{
    const DSCMessage message = decode({
        112, 112,               // Format specifier: distress alert
        21, 12, 34, 56, 70,     // Self Id
        101,                    // Nature: flooding
        5, 12, 30, 12, 34,      // 0 51 23 012 34
        12, 45,                 // Time
        100,                    // Subsequent communications
        127                     // EOS
    });

    CHECK(message.m_valid);
    CHECK(message.m_hasCategory);
    CHECK(message.m_category == DSCMessage::DISTRESS);
    CHECK(message.m_selfId == "211234567");
    CHECK(!message.m_hasDistressId);
    CHECK(message.m_hasDistressNature);
    CHECK(message.m_distressNature == DSCMessage::FLOODING);
    CHECK(message.m_hasPosition);
    CHECK(message.m_position == position("51°23'N", "012°34'E"));
    CHECK(message.m_hasTime);
    CHECK(message.m_time == QTime(12, 45));
    CHECK(message.m_hasSubsequenceComms);
    CHECK(message.m_subsequenceComms == DSCMessage::F3E_G3E_ALL_MODES_TP);
    CHECK(message.m_eos == DSCMessage::EOS);
}

static void testDistressAlertWithoutPositionAndTime()
{
    const DSCMessage message = decode({
        112, 112, 21, 12, 34, 56, 70, 107, 99, 99, 99, 99, 99, 88, 88, 100, 127
    });

    CHECK(message.m_valid);
    CHECK(message.m_position == "Not available");
    CHECK(!message.m_hasTime);
    CHECK(message.m_eos == DSCMessage::EOS);
}

static void testQuadrants()
{
    const struct {
        int m_symbols[5];
        QString m_position;
    } cases[] = {
        {{ 5, 12, 30, 12, 34}, position("51°23'N", "012°34'E")},
        {{13, 35, 91, 51, 42}, position("33°59'N", "151°42'W")},
        {{23, 35, 91, 51, 42}, position("33°59'S", "151°42'E")},
        {{33, 35, 91, 51, 42}, position("33°59'S", "151°42'W")},
    };

    for (const auto& c : cases)
    {
        const int *p = c.m_symbols;
        const DSCMessage message = decode({
            112, 112, 21, 12, 34, 56, 70, 101, p[0], p[1], p[2], p[3], p[4], 12, 45, 100, 127
        });
        CHECK(message.m_position == c.m_position);
    }
}

// Relays and acks give the Id of the station in distress, then the same fields as the alert
static void testDistressAcknowledgement()
{
    const DSCMessage message = decode({
        116, 116,               // Format specifier: all ships
        112,                    // Category: distress
        0, 23, 20, 1, 0,        // Self Id
        110,                    // Telecommand: distress acknowledgement
        21, 12, 34, 56, 70,     // Distress Id
        101,                    // Nature: flooding
        5, 12, 30, 12, 34,      // 0 51 23 012 34
        12, 45,                 // Time
        100,                    // Subsequent communications
        127                     // EOS
    });

    CHECK(message.m_valid);
    CHECK(message.m_category == DSCMessage::DISTRESS);
    CHECK(message.m_telecommand1 == DSCMessage::DISTRESS_ACKNOWLEDGEMENT);
    CHECK(!message.m_hasTelecommand2);
    CHECK(message.m_hasDistressId);
    CHECK(message.m_distressId == "211234567");
    CHECK(message.m_distressNature == DSCMessage::FLOODING);
    CHECK(message.m_position == position("51°23'N", "012°34'E"));
    CHECK(message.m_time == QTime(12, 45));
    CHECK(message.m_eos == DSCMessage::EOS);
}

static void testSelectiveCallWithPosition()
{
    const DSCMessage message = decode({
        120, 120,               // Format specifier: selective call
        0, 23, 20, 1, 0,        // Address
        108,                    // Category: safety
        21, 12, 34, 56, 70,     // Self Id
        121, 126,               // Telecommands: position update, no information
        55, 5, 12, 30, 12, 34,  // 55 then 0 51 23 012 34
        117                     // EOS: acknowledge required
    });

    CHECK(message.m_valid);
    CHECK(!message.m_hasDistressNature);
    CHECK(!message.m_hasDistressId);
    CHECK(message.m_hasPosition);
    CHECK(message.m_position == position("51°23'N", "012°34'E"));
    CHECK(!message.m_hasTime);
    CHECK(message.m_eos == DSCMessage::REQ);
}

static void testSelectiveCallWithFrequency()
{
    const DSCMessage message = decode({
        120, 120,
        0, 23, 20, 1, 0,
        100,                    // Category: routine
        21, 12, 34, 56, 70,
        109, 126,
        2, 17, 40,              // 2174.0 kHz
        12, 34, 50,             // 12345.0 kHz
        117
    });

    CHECK(message.m_valid);
    CHECK(!message.m_hasPosition);
    CHECK(message.m_hasFrequency1);
    CHECK(message.m_frequency1 == 2174000);
    CHECK(message.m_hasFrequency2);
    CHECK(message.m_frequency2 == 12345000);
}

int main()
{
    testDistressAlert();
    testDistressAlertWithoutPositionAndTime();
    testQuadrants();
    testDistressAcknowledgement();
    testSelectiveCallWithPosition();
    testSelectiveCallWithFrequency();

    if (g_failures == 0) {
        std::printf("All DSC message tests passed\n");
    }

    return g_failures == 0 ? 0 : 1;
}
