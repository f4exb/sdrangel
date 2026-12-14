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

#ifndef MODEMAMPS_AMPSSTATIONS_H_
#define MODEMAMPS_AMPSSTATIONS_H_

#include <cstddef>
#include <string>
#include <vector>

#include "export.h"

namespace modemamps
{

struct AmpsStation
{
    int sid;
    const char *city;
    const char *state;
};

// The places the system identifications (SID) of AMPS were assigned to: a city of the area and
// its state or province, as the roaming lists of the networks had them.
MODEMAMPS_API const std::vector<AmpsStation>& ampsStations();

// the places of a SID in table order, "Seattle, WA; Tacoma, WA"; past the first `most` places
// " and N more" follows; empty for a SID the table does not have
MODEMAMPS_API std::string ampsSidPlaces(int sid, size_t most = 3);

// odd: system A, even: system B (0 for a SID that is not positive)
MODEMAMPS_API char ampsSidSystem(int sid);

} // namespace modemamps

#endif // MODEMAMPS_AMPSSTATIONS_H_
