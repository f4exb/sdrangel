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

#include <cstdio>

#include "ampsesn.h"

namespace modemamps
{

namespace
{

// the assignees of the codes 129 to 231, in order (nullptr: unassigned in the list)
const int kFirstCode = 129;
const char *const kManufacturers[] = {
    "Oki",                                                  // 129
    "Motorola, Inc.",
    "E.F. Johnson",
    "Hitachi",
    "Fujitsu",
    "Mitsubishi",
    "NEC America, Inc.",
    "Matsushita (Panasonic)",
    "Harris",
    "Toshiba",
    "Kokusai",                                              // 139
    "Clarion Company, Ltd.",
    "GoldStar Products Co., Ltd.",
    "International Systcom (Novatel)",
    "Ericsson, Inc.",
    "Murata Machinery, Ltd.",
    "DI-BAR Electronics, Inc.",
    "Ericsson Inc. (formerly assigned to General Electric)",
    "Gateway Telephone, Inc.",
    "Robert Bosch Corporation (Blaupunkt)",
    "Universal Cellular, Inc.",                             // 149
    "Alpine Electronics of America, Inc.",
    "Verma Laboratories",
    "Japan Radio Co., Ltd.",
    "CM Communications Incorporated",
    "Sony Corporation (Japan)",
    "Tama Denki Company, Ltd.",
    "Mobira (Nokia-Kinex)",
    "Ericsson GE Mobile Communications, Inc.",
    "AT&T Technologies, Inc.",
    "QUALCOMM, Incorporated",                               // 159
    "Hyundai",
    "Satellite Technology Services, Inc.",
    "Technophone Limited",
    "Yupiteru Industries Company Ltd.",
    "Hughes Network Systems",
    "TMC Company Limited (Nokia)",
    "Clarion Manufacturing Corporation of America",
    "Mansoor Electronics Limited",
    "Motorola International",
    "Otron Corporation",                                    // 169
    "Philips Telecom Equipment Corporation",
    "Philips Circuit Assemblies",
    "Uniden Corporation of America",
    "Uniden Corporation - Japan",
    "Shintom West Corporation of America",
    "Tottori Sanyo Electric Co. Ltd.",
    "Samsung Communications",
    "INFA Telecom Canada, Inc.",
    "Emptel Electronics Company Ltd.",
    nullptr,                                                // 179
    "ASCNet",
    "Yaesu USA",
    "Tecom Co. Ltd.",
    "Omni Telecommunications, Inc. (formerly assigned to Valor Electronics, Inc.)",
    "Royal Information Electronics Co. Ltd.",
    "Tele Digital Development, Inc. (formerly assigned to Cumulus Corporation)",
    "DNC",
    nullptr,
    "Myday Technology, Ltd.",
    "NEC America, Inc.",                                    // 189
    "Kyocera Corporation",
    "Digital Security Controls",
    "CTCELL Digital, Inc.",
    "Matsushita Communication Industrial Corporation of America",
    "HS Electronics Corporation",
    "Motorola, Inc.",
    "Pacific Communication Sciences, Inc.",
    "Maxon Systems, Inc., (London) Ltd.",
    "Hongsheng Electronics Co., Ltd.",
    "M/ACOM",                                               // 199
    "CHANNLE LINK Incorporation",
    "L.G. Information & Communications (formerly assigned to Goldstar Information & Communications, Ltd.)",
    "Intel Corporation",
    "Air Communications, Inc.",
    "Ericsson GE Mobile Communications Inc.",
    "Goldtron RF PTE Ltd.",
    "Sierra Wireless Inc.",
    "Mitsubishi International Corp.",
    "JRC International, Inc.",
    "Sapura Holdings SDN. BHD.",                            // 209
    "Inex Technologies, Inc.",
    "Sony Electronics (U.S.A.)",
    "Motorola, Inc.",
    "Motorola, Inc.",
    "Philips Semiconductors",
    "Carillon Corp.",
    "Nippondenso America, Inc.",
    "International Business Machines Corporation",
    "Nokia (Hong Kong)",
    "Nokia (TMC Co. Ltd.)",                                 // 219
    "TEMIC",
    "Northern Telecom",
    "Telrad Telecommunications Ltd.",
    "Motorola, Inc.",
    "Motorola, Inc.",
    "Telital s.r.l.",
    "Nokia (Manau, Brazil)",
    "Stanilite Pacific",
    "Philips Consumer Communications",
    "NEC America, Inc.",                                    // 229
    "TELLULAR Corporation",
    "Ericsson Inc.",                                        // 231
};
const int kCodes = static_cast<int>(sizeof(kManufacturers) / sizeof(kManufacturers[0]));

} // namespace

const char *ampsManufacturer(uint8_t code)
{
    const int index = static_cast<int>(code) - kFirstCode;
    return (index >= 0 && index < kCodes) ? kManufacturers[index] : nullptr;
}

std::string ampsEsnText(uint32_t esn)
{
    const uint8_t code = static_cast<uint8_t>(esn >> 24);
    const uint32_t serial = esn & 0xffffff;
    const char *maker = ampsManufacturer(code);
    char text[256];

    if (maker) {
        std::snprintf(text, sizeof(text), "0x%08x (%d-%06u, %s)", esn, code, serial, maker);
    } else {
        std::snprintf(text, sizeof(text), "0x%08x (%d-%06u)", esn, code, serial);
    }
    return text;
}

} // namespace modemamps
