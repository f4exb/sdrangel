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

#include "ampsplan.h"

namespace modemamps
{

const char *ampsTypeName(AmpsChannelType type)
{
    switch (type)
    {
    case AmpsChannelType::ControlPaging: return "CC/PC";
    case AmpsChannelType::ControlPagingVoice: return "CC/PC/VC";
    case AmpsChannelType::Voice: return "VC";
    }
    return "";
}

bool ampsChannelFrequency(AmpsVariant variant, int channel, AmpsChannelFrequency& out)
{
    if (variant == AmpsVariant::Tacs)
    {
        if (channel < 1 || channel > 600) {
            return false;
        }
        out.downlink = 935.0125e6 + (channel - 1) * 25000.0;
        out.uplink = out.downlink - 45.0e6;
        return true;
    }
    if (variant == AmpsVariant::Jtacs)
    {
        // four ranges (ARIB STD-T64-C.S0057)
        if (channel >= 1 && channel <= 799) {
            out.downlink = 860.0125e6 + (channel - 1) * 12500.0;
        } else if (channel >= 801 && channel <= 1039) {
            out.downlink = 843.0125e6 + (channel - 801) * 12500.0;
        } else if (channel >= 1041 && channel <= 1199) {
            out.downlink = 832.0125e6 + (channel - 1041) * 12500.0;
        } else if (channel >= 1201 && channel <= 1600) {
            out.downlink = 838.0125e6 + (channel - 1201) * 12500.0;
        } else {
            return false;
        }
        out.uplink = out.downlink + 55.0e6;
        return true;
    }

    // 832 channels, 990 is not used (TIA/EIA-136-110)
    if (channel < 1 || channel > 1023 || (channel > 799 && channel < 991)) {
        return false;
    }
    const int n = (channel >= 990) ? channel - 1023 : channel;

    out.downlink = 870.030e6 + (n - 1) * kAmpsChannelSpacing;
    out.uplink = out.downlink - 45.0e6;
    return true;
}

bool ampsControlChannel(AmpsVariant variant, int channel)
{
    switch (variant)
    {
    case AmpsVariant::Tacs: return (channel >= 23 && channel <= 43) || (channel >= 323 && channel <= 343);
    case AmpsVariant::Jtacs: return channel >= 418 && channel <= 456;
    case AmpsVariant::Amps: break;
    }
    return channel >= 313 && channel <= 354;
}

std::string ampsControlChannels(AmpsVariant variant)
{
    switch (variant)
    {
    case AmpsVariant::Tacs: return "23 to 43, 323 to 343";
    case AmpsVariant::Jtacs: return "418 to 456, even";
    case AmpsVariant::Amps: break;
    }
    return "313 to 354";
}

std::string ampsBand(AmpsVariant variant, int channel)
{
    if (variant == AmpsVariant::Tacs) {
        return (channel >= 1 && channel <= 300) ? "A" : (channel >= 301 && channel <= 600) ? "B" : "";
    }
    if (variant == AmpsVariant::Jtacs)
    {
        AmpsChannelFrequency f;
        return ampsChannelFrequency(variant, channel, f) ? "A" : "";
    }
    if (channel >= 991 && channel <= 1023) {
        return "A''";
    }
    if (channel >= 1 && channel <= 333) {
        return "A";
    }
    if (channel >= 334 && channel <= 666) {
        return "B";
    }
    if (channel >= 667 && channel <= 716) {
        return "A'";
    }
    if (channel >= 717 && channel <= 799) {
        return "B'";
    }
    return "";
}

std::vector<AmpsPlanIssue> ampsCheckCarrier(AmpsVariant variant, int channel, AmpsChannelType type)
{
    std::vector<AmpsPlanIssue> issues;
    AmpsChannelFrequency f;

    if (!ampsChannelFrequency(variant, channel, f))
    {
        issues.push_back({true, "Channel number " + std::to_string(channel) + " invalid"});
        return issues;
    }
    if (ampsControlChannel(variant, channel) && type == AmpsChannelType::Voice)
    {
        issues.push_back({false, "Channel number " + std::to_string(channel)
            + " belongs to a control channel, but the channel type VC requires it to be on a voice channel number."
            " Some phones may reject this"});
    }
    if (!ampsControlChannel(variant, channel) && type != AmpsChannelType::Voice)
    {
        issues.push_back({true, "Channel number " + std::to_string(channel) + " belongs to a voice channel, but the channel type "
            + ampsTypeName(type) + " requires it to be on a control channel number (" + ampsControlChannels(variant) + ")"});
    }
    else if (variant == AmpsVariant::Jtacs && type != AmpsChannelType::Voice && (channel & 1))
    {
        // a JTACS control channel on an odd number did not work with the phone
        issues.push_back({true, "Channel number " + std::to_string(channel) + " is odd: a JTACS control channel needs an even number"});
    }
    return issues;
}

} // namespace modemamps
