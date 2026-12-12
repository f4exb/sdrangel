///////////////////////////////////////////////////////////////////////////////////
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

#include "dialplan.h"

namespace modemcellular
{

namespace
{

std::string lengthText(int minLength, int maxLength)
{
    if (minLength <= 0 && maxLength <= 0) {
        return std::string();
    }
    if (minLength == maxLength) {
        return ", " + std::to_string(minLength) + " digits";
    }
    if (maxLength <= 0) {
        return ", " + std::to_string(minLength) + " digits or more";
    }
    if (minLength <= 0) {
        return ", up to " + std::to_string(maxLength) + " digits";
    }
    return ", " + std::to_string(minLength) + "-" + std::to_string(maxLength) + " digits";
}

} // namespace

std::string DialRule::matchText() const
{
    std::string text;

    switch (match)
    {
    case Match::Exact: text = "exact " + pattern; break;
    case Match::Prefix: text = "prefix " + pattern; break;
    case Match::Any: text = "any"; break;
    case Match::Console: text = "the console's number"; break;
    case Match::Phone: text = "a phone"; break;
    case Match::SmsCentre: text = "the caller's SMS centre"; break;
    }

    return text + lengthText(minLength, maxLength);
}

std::string DialRule::targetText() const
{
    switch (target)
    {
    case Target::Phone: return "the phone";
    case Target::Console: return "the console";
    case Target::SmsCentre: return "the SMS centre";
    case Target::Endpoint: return name.empty() ? std::string("a far end") : name;
    case Target::Sip: return "SIP";
    case Target::Refuse: break;
    }

    return std::string("refused (") + Dialplan::causeText(cause) + ")";
}

const char* Dialplan::causeText(Cause cause)
{
    switch (cause)
    {
    case Cause::Normal: return "normal";
    case Cause::Busy: return "busy";
    case Cause::NoChannel: return "congestion";
    case Cause::OutOfOrder: return "out of order";
    case Cause::InvalidNumber: return "unknown number";
    case Cause::TempFail: return "temporary failure";
    }

    return "?";
}

std::string Dialplan::rewrite(const std::string& number, int strip, const std::string& add, const std::string& set)
{
    if (!set.empty()) {
        return set;
    }

    const size_t n = strip > 0 ? static_cast<size_t>(strip) : 0;
    return add + (n < number.size() ? number.substr(n) : std::string());
}

bool Dialplan::matches(const DialRule& rule, const std::string& caller, const std::string& dialled, const Context& context)
{
    const int length = static_cast<int>(dialled.size());

    if ((rule.minLength > 0 && length < rule.minLength) || (rule.maxLength > 0 && length > rule.maxLength)) {
        return false;
    }

    switch (rule.match)
    {
    case DialRule::Match::Exact:
        return dialled == rule.pattern;
    case DialRule::Match::Prefix:
        return dialled.compare(0, rule.pattern.size(), rule.pattern) == 0;
    case DialRule::Match::Any:
        return true;
    case DialRule::Match::Console:
        return !context.console.empty() && dialled == context.console;
    case DialRule::Match::Phone:
        return context.isPhone && context.isPhone(dialled);
    case DialRule::Match::SmsCentre:
        return context.isSmsCentre && context.isSmsCentre(caller, dialled);
    }

    return false;
}

Dialplan::Result Dialplan::route(const std::string& caller, const std::string& dialled, const Context& context) const
{
    Result result;

    for (size_t i = 0; i < m_rules.size(); i++)
    {
        const DialRule& rule = m_rules[i];

        if (!matches(rule, caller, dialled, context)) {
            continue;
        }

        result.rule = static_cast<int>(i) + 1;
        result.matched = &rule;
        result.target = rule.target;
        result.dialled = rewrite(dialled, rule.dialStrip, rule.dialAdd);
        result.caller = rewrite(caller, rule.callerStrip, rule.callerAdd, rule.callerSet);
        result.trace = "rule " + std::to_string(result.rule) + " " + rule.matchText() + ": " + dialled;
        if (result.dialled != dialled) {
            result.trace += " -> " + result.dialled;
        }
        if (result.caller != caller) {
            result.trace += ", caller " + (caller.empty() ? std::string("(none)") : caller) + " -> " + result.caller;
        }
        result.trace += ", to " + rule.targetText();
        return result;
    }

    result.dialled = dialled;
    result.caller = caller;
    result.trace = "no rule takes " + dialled + ": refused (unknown number)";
    return result;
}

} // namespace modemcellular
