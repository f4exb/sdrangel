///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// CayenneLPP TLV parser implementation. Type sizes and multipliers follow       //
// ElectronicCats/CayenneLPP 1.6.1 (MIT, based on Johan Stokking's Cayenne LPP). //
///////////////////////////////////////////////////////////////////////////////////

#include "cayennelpp.h"

namespace modemmeshcore
{
namespace cayennelpp
{

namespace
{

struct ScalarInfo
{
    const char* name;
    int size;
    bool isSigned;
    int mult;
    int decimals;
};

// Scalar entry types (electroniccats/CayenneLPP 1.6.1 sizes and multipliers).
bool scalarInfo(uint8_t type, ScalarInfo& info)
{
    switch (type)
    {
    case 0:   info = { "digital_input",  1, false,    1, 0 }; return true;
    case 1:   info = { "digital_output", 1, false,    1, 0 }; return true;
    case 2:   info = { "analog_input",   2, true,   100, 2 }; return true;
    case 3:   info = { "analog_output",  2, true,   100, 2 }; return true;
    case 100: info = { "generic_sensor", 4, false,    1, 0 }; return true;
    case 101: info = { "luminosity",     2, false,    1, 0 }; return true;
    case 102: info = { "presence",       1, false,    1, 0 }; return true;
    case 103: info = { "temperature",    2, true,    10, 1 }; return true;
    case 104: info = { "humidity",       1, false,    2, 1 }; return true;
    case 115: info = { "pressure",       2, false,   10, 1 }; return true;
    case 116: info = { "voltage",        2, true,   100, 2 }; return true;
    case 117: info = { "current",        2, true,  1000, 3 }; return true;
    case 118: info = { "frequency",      4, false,    1, 0 }; return true;
    case 120: info = { "percentage",     1, false,    1, 0 }; return true;
    case 121: info = { "altitude",       2, true,     1, 0 }; return true;
    case 125: info = { "concentration",  2, false,    1, 0 }; return true;
    case 128: info = { "power",          2, false,    1, 0 }; return true;
    case 130: info = { "distance",       4, false, 1000, 3 }; return true;
    case 131: info = { "energy",         4, false, 1000, 3 }; return true;
    case 132: info = { "direction",      2, false,    1, 0 }; return true;
    case 133: info = { "unixtime",       4, false,    1, 0 }; return true;
    case 142: info = { "switch",         1, false,    1, 0 }; return true;
    default:  return false;
    }
}

// Returns the entry data size, 0 for variable-length (polyline), -1 unknown.
int dataSize(uint8_t type)
{
    ScalarInfo info;
    if (scalarInfo(type, info)) {
        return info.size;
    }
    switch (type)
    {
    case 113: return 6;   // accelerometer: 3 x i16
    case 134: return 6;   // gyrometer: 3 x i16
    case 135: return 3;   // colour: r, g, b
    case 136: return 9;   // gps: lat3, lon3, alt3
    case 240: return 0;   // polyline: variable
    default:  return -1;
    }
}

qint64 readRaw(const QByteArray& data, int off, int size, bool isSigned)
{
    qint64 v = 0;
    for (int i = 0; i < size; ++i) {
        v = (v << 8) | static_cast<uint8_t>(data[off + i]);
    }
    if (isSigned) {
        const qint64 signBit = qint64(1) << (size * 8 - 1);
        if (v & signBit) {
            v -= qint64(1) << (size * 8);
        }
    }
    return v;
}

QString scaled(qint64 raw, int mult, int decimals)
{
    return QString::number(static_cast<double>(raw) / mult, 'f', decimals);
}

QString typeName(uint8_t type)
{
    ScalarInfo info;
    if (scalarInfo(type, info)) {
        return QString::fromLatin1(info.name);
    }
    switch (type)
    {
    case 113: return QStringLiteral("accelerometer");
    case 134: return QStringLiteral("gyrometer");
    case 135: return QStringLiteral("colour");
    case 136: return QStringLiteral("gps");
    case 240: return QStringLiteral("polyline");
    default:  return QString();
    }
}

QString formatValue(uint8_t type, const QByteArray& raw)
{
    ScalarInfo info;
    if (scalarInfo(type, info)) {
        return scaled(readRaw(raw, 0, info.size, info.isSigned), info.mult, info.decimals);
    }
    switch (type)
    {
    case 113: // accelerometer 0.001 g per axis
        return scaled(readRaw(raw, 0, 2, true), 1000, 3) + QLatin1Char(',')
             + scaled(readRaw(raw, 2, 2, true), 1000, 3) + QLatin1Char(',')
             + scaled(readRaw(raw, 4, 2, true), 1000, 3);
    case 134: // gyrometer 0.01 deg/s per axis
        return scaled(readRaw(raw, 0, 2, true), 100, 2) + QLatin1Char(',')
             + scaled(readRaw(raw, 2, 2, true), 100, 2) + QLatin1Char(',')
             + scaled(readRaw(raw, 4, 2, true), 100, 2);
    case 135: // colour
        return QStringLiteral("#%1").arg(QString::fromLatin1(raw.toHex()));
    case 136: // gps: lat, lon in 1e-4 deg, altitude in 0.01 m
        return scaled(readRaw(raw, 0, 3, true), 10000, 4) + QLatin1Char(',')
             + scaled(readRaw(raw, 3, 3, true), 10000, 4) + QLatin1Char(',')
             + scaled(readRaw(raw, 6, 3, true), 100, 2);
    case 240: // polyline: keep opaque
        return QString::fromLatin1(raw.toHex());
    default:
        return QString();
    }
}

} // namespace

bool parse(const QByteArray& blob, QVector<LppValue>& out, QString& error)
{
    out.clear();
    error.clear();

    const int n = blob.size();
    int pos = 0;
    while (pos < n)
    {
        const uint8_t channel = static_cast<uint8_t>(blob[pos]);
        if (channel == 0) {
            break; // MeshCore end-of-data marker (also ciphertext zero padding)
        }
        if (pos + 2 > n) {
            LppValue v;
            v.channel = channel;
            v.type = -1;
            v.raw = blob.mid(pos);
            out.append(v);
            error = QStringLiteral("truncated CayenneLPP header");
            break;
        }

        const uint8_t type = static_cast<uint8_t>(blob[pos + 1]);
        int size = dataSize(type);
        if (size < 0) {
            LppValue v;
            v.channel = channel;
            v.type = type;
            v.raw = blob.mid(pos + 2);
            out.append(v);
            error = QStringLiteral("unknown CayenneLPP type %1").arg(type);
            break;
        }
        if (size == 0) {
            // Polyline: first data byte carries the entry length (min 7 bytes).
            if (pos + 3 > n) {
                LppValue v;
                v.channel = channel;
                v.type = type;
                v.raw = blob.mid(pos + 2);
                out.append(v);
                error = QStringLiteral("truncated CayenneLPP polyline");
                break;
            }
            size = static_cast<uint8_t>(blob[pos + 2]);
            if (size < 7) {
                size = 7;
            }
        }
        if (pos + 2 + size > n) {
            LppValue v;
            v.channel = channel;
            v.type = type;
            v.raw = blob.mid(pos + 2);
            out.append(v);
            error = QStringLiteral("truncated CayenneLPP value for type %1").arg(type);
            break;
        }

        LppValue v;
        v.channel = channel;
        v.type = type;
        v.raw = blob.mid(pos + 2, size);
        v.name = typeName(type);
        v.value = formatValue(type, v.raw);
        out.append(v);
        pos += 2 + size;
    }

    return !out.isEmpty();
}

} // namespace cayennelpp
} // namespace modemmeshcore
