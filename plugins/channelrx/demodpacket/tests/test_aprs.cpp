// Copyright (C) 2026 SDRangel contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>
#include <iostream>

#include <QByteArray>
#include <QString>

#include "util/aprs.h"

namespace {

struct MicECase
{
    const char *m_name;
    const char *m_destination;  // Latitude, hemispheres and longitude offset
    QByteArray m_data;          // Longitude, speed, course and symbol
    double m_latitude;
    double m_longitude;
    int m_course;
    int m_speed;
};

double degrees(int deg, double minutes)
{
    return deg + minutes / 60.0;
}

bool check(const MicECase& test)
{
    AX25Packet frame;
    frame.m_from = "N0CALL";
    frame.m_to = test.m_destination;
    frame.m_type = "UI";
    frame.m_pid = "f0";
    frame.m_data = test.m_data;

    APRSPacket packet;
    const bool ok = packet.decode(frame)
        && packet.m_hasPosition
        && (std::fabs(packet.m_latitude - test.m_latitude) < 5e-5)
        && (std::fabs(packet.m_longitude - test.m_longitude) < 5e-5)
        && packet.m_hasCourseAndSpeed
        && (packet.m_course == test.m_course)
        && (packet.m_speed == test.m_speed);

    std::cout << (ok ? "PASS: " : "FAIL: ") << test.m_name
        << " latitude " << packet.m_latitude << " (" << test.m_latitude << ")"
        << " longitude " << packet.m_longitude << " (" << test.m_longitude << ")"
        << " course " << packet.m_course << " (" << test.m_course << ")"
        << " speed " << packet.m_speed << " (" << test.m_speed << ")\n";
    return ok;
}

}

int main()
{
    std::cout.precision(8);

    const MicECase tests[] = {
        // The example of chapter 10 of the APRS 1.01 specification: west, with a longitude offset of 100 degrees
        {"specification", "S32UVT", QByteArray("`(_fn\"Oj/"), degrees(33, 25.64), -degrees(112, 7.74), 251, 20},
        // The same data without the longitude offset
        {"no longitude offset", "S32U6T", QByteArray("`(_fn\"Oj/"), degrees(33, 25.64), -degrees(12, 7.74), 251, 20},
        // First and last code for the hundredths of a minute, in the south east
        {"hundredths 00", "S32564", QByteArray("`(_\x1cn\"Oj/"), -degrees(33, 25.64), degrees(12, 7.00), 251, 20},
        {"hundredths 99", "S32564", QByteArray("`(_\x7fn\"Oj/"), -degrees(33, 25.64), degrees(12, 7.99), 251, 20}
    };

    bool ok = true;

    for (const auto& test : tests) {
        ok = check(test) && ok;
    }

    return ok ? 0 : 1;
}
