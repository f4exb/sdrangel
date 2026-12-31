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

#include <QByteArray>
#include <QMap>
#include <QtEndian>

#include "meshtasticpacket.h"

using namespace modemmeshtastic;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

// Protobuf encoding

static void appendVarint(QByteArray& bytes, quint32 value)
{
    while (value > 0x7f)
    {
        bytes.append((char) ((value & 0x7f) | 0x80));
        value >>= 7;
    }
    bytes.append((char) value);
}

static void appendFixed32(QByteArray& bytes, quint32 value)
{
    const quint32 le = qToLittleEndian(value);
    bytes.append(reinterpret_cast<const char *>(&le), sizeof(le));
}

static void addVarintField(QByteArray& bytes, int field, quint32 value)
{
    appendVarint(bytes, field << 3);
    appendVarint(bytes, value);
}

static void addFixed32Field(QByteArray& bytes, int field, quint32 value)
{
    appendVarint(bytes, (field << 3) | 5);
    appendFixed32(bytes, value);
}

static void addBytesField(QByteArray& bytes, int field, const QByteArray& value)
{
    appendVarint(bytes, (field << 3) | 2);
    appendVarint(bytes, value.size());
    bytes.append(value);
}

// Frame with an unencrypted POSITION_APP (port 3) message
static QMap<QString, QString> decodePosition(const QByteArray& position)
{
    QByteArray frame;
    appendFixed32(frame, 0xffffffff);   // To
    appendFixed32(frame, 0x11223344);   // From
    appendFixed32(frame, 0x1234);       // Packet Id
    frame.append((char) 0x63);          // Flags
    frame.append((char) 0x08);          // Channel hash
    frame.append(2, (char) 0);          // Next hop and relay node

    addVarintField(frame, 1, 3);
    addBytesField(frame, 2, position);

    DecodeResult result;
    CHECK(Packet::decodeFrame(frame, result));

    QMap<QString, QString> fields;
    for (const auto& field : result.fields) {
        fields.insert(field.path, field.value);
    }
    return fields;
}

// Field numbers of message Position in
// https://github.com/meshtastic/protobufs/blob/master/meshtastic/mesh.proto
static void testAllFields()
{
    QByteArray position;
    addFixed32Field(position, 1, 485000000);    // latitude_i
    addFixed32Field(position, 2, 23000000);     // longitude_i
    addVarintField(position, 3, 100);           // altitude
    addFixed32Field(position, 4, 1700000000);   // time
    addFixed32Field(position, 7, 1700000001);   // timestamp
    addVarintField(position, 8, 500);           // timestamp_millis_adjust
    addVarintField(position, 11, 150);          // PDOP
    addVarintField(position, 12, 90);           // HDOP
    addVarintField(position, 13, 120);          // VDOP
    addVarintField(position, 15, 7);            // ground_speed
    addVarintField(position, 16, 18000);        // ground_track
    addVarintField(position, 19, 11);           // sats_in_view
    const QMap<QString, QString> fields = decodePosition(position);

    CHECK(fields.value("position.latitude") == "48.5000000");
    CHECK(fields.value("position.longitude") == "2.3000000");
    CHECK(fields.value("position.altitude_m") == "100");
    CHECK(fields.value("position.timestamp") == "1700000001");
    CHECK(fields.value("position.pdop") == "150");
    CHECK(fields.value("position.ground_speed_kmh") == "7");
    CHECK(fields.value("position.ground_track_deg") == "180.00");
    CHECK(fields.value("position.sats_in_view") == "11");
}

// HDOP and VDOP were taken for ground speed and track
static void testDilutionOfPrecisionOnly()
{
    QByteArray position;
    addFixed32Field(position, 1, 485000000);
    addFixed32Field(position, 2, 23000000);
    addFixed32Field(position, 4, 1700000000);
    addVarintField(position, 12, 90);
    addVarintField(position, 13, 120);
    const QMap<QString, QString> fields = decodePosition(position);

    CHECK(fields.value("position.timestamp") == "1700000000");
    CHECK(!fields.contains("position.pdop"));
    CHECK(!fields.contains("position.ground_speed_kmh"));
    CHECK(!fields.contains("position.ground_track_deg"));
    CHECK(!fields.contains("position.sats_in_view"));
}

int main()
{
    testAllFields();
    testDilutionOfPrecisionOnly();

    if (g_failures == 0) {
        std::printf("All Meshtastic position tests passed\n");
    }

    return g_failures == 0 ? 0 : 1;
}
