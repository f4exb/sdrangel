///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016 Andreas Eversberg <jolly@eversberg.eu>                     //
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

#ifndef MODEMAMPS_AMPSVARIANT_H_
#define MODEMAMPS_AMPSVARIANT_H_

#include "export.h"

// The systems of the AMPS family, built from one source (AMPS, TACS, JTACS): the same messages and
// coding, other values on the air. JTACS has TACS's values on the air; it differs in its channel
// plan and numbers only.
namespace modemamps
{

enum class AmpsVariant
{
    Amps,
    Tacs,
    Jtacs
};

// The values on the air of a system; deviations in Hz
struct AmpsAir
{
    double bitRate;                 // the Manchester coded FSK of the data channels, bit/s
    double fskDeviation;
    double satDeviation;
    double signallingToneHz;
    double speechDeviation;         // the speech at 1 kHz, the level of 1.0 on the call side
    double voiceMaxDeviation;       // the limit of the voice, the SAT not counted
    double txGainDb;                // the speech gain before the compressor
    bool txCompressorShaping;       // the compressor's lookahead and knee
    int overheadRepeat;             // frames from one overhead train to the next
    double passband;                // the band of a carrier, Hz either side (its filters)
    double channelSpacing;          // Hz to the next carrier of the plan (where the filters reject)
};

MODEMAMPS_API const AmpsAir& ampsAir(AmpsVariant variant);

} // namespace modemamps

#endif // MODEMAMPS_AMPSVARIANT_H_
