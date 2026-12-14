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

#include "ampsvariant.h"

namespace modemamps
{

namespace
{

// TIA/EIA-553-A: 10 kbit/s, 8 kHz FSK, 2 kHz SAT, 10 kHz signalling tone (3.7.1, 3.4.1, 2.4.1); the
// voice limited to 12 kHz, the SAT not counted (3.1.3.1.3). The speech level, the gain and the
// compressor's shaping are tuned on the air with a phone.
const AmpsAir kAmps = {
    10000.0,    // bitRate
    8000.0,     // fskDeviation
    2000.0,     // satDeviation
    10000.0,    // signallingToneHz
    2900.0,     // speechDeviation
    12000.0,    // voiceMaxDeviation
    3.0,        // txGainDb
    true,       // txCompressorShaping
    17,         // overheadRepeat
    15000.0,    // passband: half the 30 kHz channel
    30000.0     // channelSpacing
};

// TACS (no standard text at hand): 8 kbit/s, 6.4 kHz FSK, 1.7 kHz SAT, 8 kHz
// signalling tone, speech 2.3 kHz; the voice limited to the 9.5 kHz of the channel less the SAT;
// a plain compandor; the overhead train every 14 frames. The carrier's band as AMPS's scaled to the
// 25 kHz channel (JTACS: its control channels 25 kHz apart, on the 12.5 kHz numbering)
const AmpsAir kTacs = {
    8000.0,
    6400.0,
    1700.0,
    8000.0,
    2300.0,
    9500.0 - 1700.0,
    0.0,
    false,
    14,
    12500.0,
    25000.0
};

} // namespace

const AmpsAir& ampsAir(AmpsVariant variant)
{
    return variant == AmpsVariant::Amps ? kAmps : kTacs;
}

} // namespace modemamps
