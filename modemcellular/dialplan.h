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

#ifndef MODEMCELLULAR_DIALPLAN_H_
#define MODEMCELLULAR_DIALPLAN_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "audioendpoint.h"
#include "calltypes.h"
#include "export.h"

namespace modemcellular
{

// One rule of a network's dialplan: which dialled numbers it takes, how it rewrites the dialled
// and the calling number, and where the call goes.
struct MODEMCELLULAR_API DialRule
{
    enum class Match
    {
        Exact,          // the dialled number is pattern
        Prefix,         // it starts with pattern
        Any,            // any number
        Console,        // the console's number
        Phone,          // a phone of this network: registered, or a number of its form (paged)
        SmsCentre       // the caller's SMS centre: its own (the book), else the network's
    };
    enum class Target
    {
        Phone,          // the phone of the (rewritten) number on this network, paged if not registered
        Console,        // the console
        SmsCentre,      // the network's SMS centre (NMT: its SMS call)
        Endpoint,       // a far end: echo, music (endpoint makes it)
        Refuse,         // refused with cause
        Sip             // out by SIP (the number as rewritten); a call that came by SIP is refused
    };
    using EndpointFactory = std::function<std::unique_ptr<AudioEndpoint>()>;

    Match match = Match::Any;
    std::string pattern;            // Exact, Prefix
    int minLength = 0;              // digits of the dialled number, 0: no limit
    int maxLength = 0;
    int dialStrip = 0;              // the dialled number: strip so many first digits, then add dialAdd in front
    std::string dialAdd;
    int callerStrip = 0;            // the calling number the same way, or callerSet in its place
    std::string callerAdd;
    std::string callerSet;
    Target target = Target::Refuse;
    Cause cause = Cause::InvalidNumber;     // Refuse
    EndpointFactory endpoint;               // Endpoint
    std::string name;                       // Endpoint: what it is, for the log ("echo, 1.0 s, 0 dB")

    // "prefix 0, 11 digits": the match as text
    std::string matchText() const;
    // "echo, 1.0 s, 0 dB", "the phone", "refused (unknown number)": the target as text
    std::string targetText() const;
};

// The dialplan of one network: its rules in order, the first that matches takes the call. A
// number no rule takes is refused as unknown.
class MODEMCELLULAR_API Dialplan
{
public:
    // what the network knows, asked while matching
    struct Context
    {
        std::string console;                                            // the console's number, empty: none
        std::function<bool(const std::string& number)> isPhone;          // a phone of this network
        std::function<bool(const std::string& caller, const std::string& dialled)> isSmsCentre;
    };

    struct Result
    {
        int rule = 0;                   // 1.. the rule that took the call, 0: none
        DialRule::Target target = DialRule::Target::Refuse;    // of that rule (none: refused)
        const DialRule* matched = nullptr;  // into the plan route() ran on (CellularSystem::route: null)
        std::string dialled;            // after the rule's rewrite
        std::string caller;
        std::string trace;              // "rule 3 prefix 0, 11 digits: 02162177526 -> 2162177526, to the phone"
    };

    void setRules(std::vector<DialRule> rules) { m_rules = std::move(rules); }
    const std::vector<DialRule>& rules() const { return m_rules; }

    Result route(const std::string& caller, const std::string& dialled, const Context& context) const;

    // the rewrite of a rule: strip, then add in front (or set, if not empty)
    static std::string rewrite(const std::string& number, int strip, const std::string& add, const std::string& set = std::string());
    static const char* causeText(Cause cause);

private:
    static bool matches(const DialRule& rule, const std::string& caller, const std::string& dialled, const Context& context);

    std::vector<DialRule> m_rules;
};

} // namespace modemcellular

#endif // MODEMCELLULAR_DIALPLAN_H_
