///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016 Andreas Eversberg <jolly@eversberg.eu>                     //
// Copyright (C) 2026 Vasyl Samoilov                                             //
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

#ifndef MODEMAMPS_AMPSESN_H_
#define MODEMAMPS_AMPSESN_H_

#include <cstdint>
#include <string>

#include "export.h"

// The electronic serial number of a phone: the manufacturer code in the top 8 bits, the serial
// number in the other 24. The codes are the ones the ESN administrator assigned (the TIA list of
// manufacturer codes).
namespace modemamps
{

// the manufacturer the code was assigned to, nullptr if the list has none (unassigned, reserved)
MODEMAMPS_API const char *ampsManufacturer(uint8_t code);

// "0x82123456 (130-1193046, the manufacturer)", without the manufacturer when the list has none
MODEMAMPS_API std::string ampsEsnText(uint32_t esn);

} // namespace modemamps

#endif // MODEMAMPS_AMPSESN_H_
