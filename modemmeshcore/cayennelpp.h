///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// CayenneLPP TLV parser for MeshCore telemetry blobs. Wire layout and type      //
// sizes follow ElectronicCats/CayenneLPP 1.6.1 (MIT), the library MeshCore      //
// firmware links against (https://github.com/ElectronicCats/CayenneLPP),        //
// which is based on the Cayenne LPP work of Johan Stokking (The Things          //
// Network); the format is designed by myDevices. Channel 0 terminates           //
// parsing, matching the LPPReader end-of-data marker of MeshCore firmware       //
// (https://github.com/ripplebiz/MeshCore, MIT) and the zero padding of          //
// encrypted payloads.                                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef MODEMMESHCORE_CAYENNELPP_H_
#define MODEMMESHCORE_CAYENNELPP_H_

#include <QByteArray>
#include <QString>
#include <QVector>

#include "export.h"

namespace modemmeshcore
{
namespace cayennelpp
{

// One CayenneLPP TLV entry. name/value are empty for unknown or truncated
// entries; raw always holds the entry bytes that were available.
struct LppValue
{
    int channel = 0;
    int type = 0;
    QByteArray raw;
    QString name;    // e.g. "temperature"; empty when the type or length is unknown
    QString value;   // formatted decimal/CSV value; empty when unparsed
};

// Parse a CayenneLPP blob into TLV entries.
//
// Stops cleanly at a channel-0 byte (MeshCore end-of-data marker / ciphertext
// zero padding). An unknown type or truncated entry is appended as a raw-only
// entry and stops the walk (its length is unknown); error is set in that case.
// Returns true when at least one entry was produced.
MODEMMESHCORE_API bool parse(const QByteArray& blob,
                             QVector<LppValue>& out,
                             QString& error);

} // namespace cayennelpp
} // namespace modemmeshcore

#endif // MODEMMESHCORE_CAYENNELPP_H_
