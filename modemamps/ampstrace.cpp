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

#include "ampstrace.h"

#include "ampsmessages.h"
#include "ampsword.h"

namespace modemamps
{

namespace
{

std::string number(AmpsVariant variant, uint32_t min1, uint16_t min2)
{
    return ReccAssembler::min2Digits(min2) + ReccAssembler::min1Digits(variant, min1);
}

std::string decimal(unsigned value)
{
    return std::to_string(value);
}

// "0x" and exactly digits lower case hex digits
std::string hex(uint32_t value, int digits)
{
    static const char kDigits[] = "0123456789abcdef";
    std::string text(static_cast<size_t>(digits), '0');

    for (int i = digits - 1; i >= 0; i--)
    {
        text[static_cast<size_t>(i)] = kDigits[value & 15u];
        value >>= 4;
    }
    return "0x" + text;
}

std::string toneHz(unsigned scc)
{
    return " (" + decimal(5970 + 30 * scc) + " Hz)";
}

const char *presentationName(unsigned pi)
{
    switch (pi)
    {
    case 0: return "presentation allowed";
    case 1: return "presentation restricted";
    case 2: return "number not available";
    default: return "reserved";
    }
}

const char *screeningName(unsigned si)
{
    switch (si)
    {
    case 0: return "user provided, not screened";
    case 1: return "user provided, verified and passed";
    case 2: return "user provided, verified and failed";
    default: return "network provided";
    }
}

} // namespace

std::string ampsOrderName(uint8_t order, uint8_t ordq, uint8_t msgType)
{
    // the names of the orders, the analog ones
    switch (order)
    {
    case kOrderPage:
        if (ordq == 0 && msgType == 0) {
            return "Page";
        }
        break;
    case kOrderAlert:
        if (ordq == 0) {
            return "Alert";
        }
        if (ordq == 1) {
            return "Abbreviated Alert";
        }
        break;
    case kOrderRelease:
        if (ordq == 0) {
            return "Release";
        }
        break;
    case kOrderReorder:
        return "Reorder";
    case kOrderMessageWaiting:
        if (ordq == 0) {
            return "Message Waiting (" + decimal(msgType) + ")";       // the count; other ORDQ reserved (Table 3.7.1-1)
        }
        break;
    case kOrderStopAlert:
        return "Stop Alert";
    case kOrderAudit:
        return "Audit";
    case kOrderSendCalledAddress:
        return "Send Called-address";
    case kOrderIntercept:
        return "Intercept";
    case kOrderMaintenance:
        return "Maintenance";
    case kOrderChangePower:
        return "Change Power to Power Level " + decimal(ordq);
    case kOrderDirectedRetry:
        return ordq == 1 ? "Directed Retry - last try" : "Directed Retry - not last try";
    case kOrderRegistration:
        if (msgType == 0 && ordq <= 3)
        {
            static const char *names[] = {
                "Non-autonomous Registration - Do not make whereabouts known",
                "Non-autonomous Registration - Make whereabouts known",
                "Autonomous Registration - Do not make whereabouts known",
                "Autonomous Registration - Make whereabouts known"};
            return names[ordq];
        }
        if (msgType == 1 && ordq == 3) {
            return "Autonomous Registration - Power Down";
        }
        break;
    case kOrderParameterUpdate:
        if (ordq == 0) {
            return "Parameter Update Order/Confirmation";
        }
        if (ordq == 1) {
            return "Serial Number Request/Response";
        }
        break;
    case kOrderAlertWithInfo:
        return "Alert With Info";
    case kOrderFlashWithInfo:
        return "Flash With Info";
    case kOrderDisableDtmf:
        return "Disable DTMF";
    case kOrderProtocolCapability:      // 553-A Table 3.7.1-1
        if (ordq == 4 && msgType == 0) {
            return "Protocol Capability Indicator";
        }
        if (ordq == 4 && msgType == 1) {
            return "Protocol Capability Registration - Authentication Word C included";
        }
        break;
    case kOrderLocalControl:
        return "Local Control (" + decimal(msgType) + ")";
    default:
        break;
    }
    return "ORDER " + decimal(order) + " ORDQ " + decimal(ordq) + " MSG_TYPE " + decimal(msgType);
}

std::string describeFocc(AmpsVariant variant, const FoccMessage& m)
{
    const uint32_t min1 = static_cast<uint32_t>(wordField(words::kAbbreviatedAddress, m.word1, "MIN1"));
    const uint16_t min2 = static_cast<uint16_t>(wordField(words::kExtendedAddressOrder, m.word2, "MIN2"));
    const std::string min = ": MIN " + number(variant, min1, min2);

    if (wordField(words::kExtendedAddressOrder, m.word2, "SCC") == 3)
    {
        return ampsOrderName(static_cast<uint8_t>(wordField(words::kExtendedAddressOrder, m.word2, "ORDER")),
            static_cast<uint8_t>(wordField(words::kExtendedAddressOrder, m.word2, "ORDQ")),
            static_cast<uint8_t>(wordField(words::kExtendedAddressOrder, m.word2, "LOCAL/MSG_TYPE"))) + min;
    }
    const unsigned scc = static_cast<unsigned>(wordField(words::kExtendedAddressChannel, m.word2, "SCC"));
    return "Initial voice channel designation" + min
        + ", CHAN " + decimal(static_cast<unsigned>(wordField(words::kExtendedAddressChannel, m.word2, "CHAN")))
        + ", SCC " + decimal(scc) + toneHz(scc)
        + ", VMAC " + decimal(static_cast<unsigned>(wordField(words::kExtendedAddressChannel, m.word2, "VMAC")));
}

std::string ampsScmName(uint8_t scm)
{
    static const char *const classes[] = {"Class I", "Class II", "Class III", "class reserved"};
    return std::string(classes[scm & 3]) + ((scm & 4) ? ", discontinuous" : ", continuous") + ((scm & 8) ? ", 25 MHz" : ", 20 MHz");
}

std::string describeRecc(AmpsVariant variant, const ReccMessage& m)
{
    const std::string min = "MIN " + number(variant, m.min1, m.min2);
    std::string text;

    if (m.order == kOrderPage && m.ordq == 0 && m.msgType == 0) {
        text = m.t == 1 ? "Origination: " + min + ", dialled " + m.dialled : "Page Response: " + min;
    } else if (m.t == 0) {
        text = "Order Confirmation: " + ampsOrderName(m.order, m.ordq, m.msgType) + ", " + min;     // T 0: the response to an order
    } else {
        text = ampsOrderName(m.order, m.ordq, m.msgType) + ": " + min;
    }
    if (m.hasEsn) {
        text += ", ESN " + hex(m.esn, 8);
    }
    text += ", SCM " + hex(m.scm, 2) + " (" + ampsScmName(m.scm) + ")";
    if (m.hasPci) {
        text += ", MSPC " + decimal(m.mspc) + ", MSCAP " + decimal(m.mscap);
    }
    return text;
}

std::string describeRvc(uint64_t word)
{
    if (wordField(words::kRvcOrderConfirmation, word, "T") == 1)
    {
        return "Order Confirmation: " + ampsOrderName(static_cast<uint8_t>(wordField(words::kRvcOrderConfirmation, word, "ORDER")),
            static_cast<uint8_t>(wordField(words::kRvcOrderConfirmation, word, "ORDQ")),
            static_cast<uint8_t>(wordField(words::kRvcOrderConfirmation, word, "LOCAL/MSG_TYPE")));
    }
    std::string digits;
    for (int i = 1; i <= 8; i++)
    {
        const char d = codeDigit(static_cast<int>(wordField(words::kRvcDigits, word, "DIGIT " + std::to_string(i))));
        if (d != 0) {
            digits += d;
        }
    }
    return "Called-Address: " + digits;
}

bool FvcTrace::complete() const
{
    if (m_words.empty()) {
        return false;
    }
    const uint64_t w1 = m_words[0];
    if (wordField(words::kFvcOrder, w1, "SCC") != 3) {
        return true;                            // handoff: one word
    }
    const uint64_t order = wordField(words::kFvcOrder, w1, "ORDER");
    if (order != kOrderAlertWithInfo && order != kOrderFlashWithInfo) {
        return true;
    }
    if (m_words.size() < 2) {
        return false;
    }
    return m_words.size() >= 2 + wordField(order == kOrderFlashWithInfo ? words::kFvcFlashInfo : words::kFvcAlertInfo,
        m_words[1], "RL_W");
}

std::string FvcTrace::describe(bool cut) const
{
    const uint64_t w1 = m_words[0];
    std::string text;

    if (wordField(words::kFvcOrder, w1, "SCC") != 3)
    {
        const unsigned scc = static_cast<unsigned>(wordField(words::kFvcHandoff, w1, "SCC"));
        text = "Handoff: CHAN " + decimal(static_cast<unsigned>(wordField(words::kFvcHandoff, w1, "CHAN")))
            + ", SCC " + decimal(scc) + toneHz(scc)
            + ", VMAC " + decimal(static_cast<unsigned>(wordField(words::kFvcHandoff, w1, "VMAC")));
    }
    else
    {
        text = ampsOrderName(static_cast<uint8_t>(wordField(words::kFvcOrder, w1, "ORDER")),
            static_cast<uint8_t>(wordField(words::kFvcOrder, w1, "ORDQ")),
            static_cast<uint8_t>(wordField(words::kFvcOrder, w1, "LOCAL/MSG_TYPE")));
        if (m_words.size() >= 2)
        {
            const uint64_t info = m_words[1];
            // the flash's word 2 has no SIGNAL: its fields sit elsewhere
            const bool flash = wordField(words::kFvcOrder, w1, "ORDER") == kOrderFlashWithInfo;
            const WordDef& def = flash ? words::kFvcFlashInfo : words::kFvcAlertInfo;
            const size_t length = static_cast<size_t>(wordField(def, info, "CPN_RL"));
            std::string characters;
            for (size_t i = 2; i < m_words.size(); i++)
            {
                for (int k = 1; k <= 3; k++)
                {
                    const char c = static_cast<char>(wordField(words::kFvcInfoCharacters, m_words[i], "CHARACTER " + std::to_string(k)));
                    if (c != 0 && characters.size() < length) {
                        characters += c;
                    }
                }
            }
            text += ": " + (characters.empty() ? std::string("no number") : characters)
                + " (PI " + presentationName(static_cast<unsigned>(wordField(def, info, "PI")))
                + ", SI " + screeningName(static_cast<unsigned>(wordField(def, info, "SI")))
                + (flash ? std::string(")") : ", SIGNAL " + decimal(static_cast<unsigned>(wordField(def, info, "SIGNAL"))) + ")");
        }
    }
    if (cut) {
        text += " (cut short after " + decimal(static_cast<unsigned>(m_words.size())) + " words)";
    }
    return text;
}

std::vector<std::string> FvcTrace::add(uint64_t word)
{
    std::vector<std::string> lines;

    // a first word (T1T2 10) while a message is not complete: that one was cut short
    if (wordField(words::kFvcOrder, word, "T1T2") == kT1T2Next && !m_words.empty())
    {
        lines.push_back(describe(true));
        m_words.clear();
    }
    if (m_words.empty() && wordField(words::kFvcOrder, word, "T1T2") != kT1T2Next) {
        return lines;                           // a next word without its first: nothing to show
    }
    m_words.push_back(word);
    if (complete())
    {
        lines.push_back(describe(false));
        m_words.clear();
    }
    return lines;
}

} // namespace modemamps
