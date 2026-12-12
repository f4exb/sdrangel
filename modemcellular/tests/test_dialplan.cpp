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

// The dialplan of a network: the rules in order, matching, rewriting, and where the network's
// exchange sends the call.

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "cellularsystem.h"
#include "echoendpoint.h"

using namespace modemcellular;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static DialRule rule(DialRule::Match match, const std::string& pattern, DialRule::Target target)
{
    DialRule r;
    r.match = match;
    r.pattern = pattern;
    r.target = target;
    return r;
}

// A mobile: it answers when called and keeps what it was given.
struct Mobile : public MobileLeg
{
    CellularSystem* system = nullptr;
    CallRef ref = 0;
    std::string callerId;
    std::string dialled;
    int setups = 0;
    int releases = 0;
    Cause releaseCause = Cause::Normal;
    bool answered = false;

    void setup(CallRef callref, const std::string& caller, NumberType, const std::string& number) override
    {
        ref = callref;
        callerId = caller;
        dialled = number;
        setups++;
        system->alerting(callref);
        system->answer(callref);
    }
    void proceeding(CallRef) override {}
    void alerting(CallRef) override {}
    void answer(CallRef) override { answered = true; }
    void release(CallRef, Cause cause) override
    {
        releases++;
        releaseCause = cause;
        ref = 0;
    }
};

struct Bench
{
    SampleClock clock{8000.0};
    CellularSystem system{clock, ToneSet::Denmark};
    std::map<std::string, std::unique_ptr<Mobile>> paged;   // the legs the pager made
    std::vector<std::string> traces;
    std::vector<std::string> failures;      // "caller -> dialled: cause"
    int endpoints = 0;

    Bench()
    {
        system.setAnswerDelay(0.0);
        system.setToneTimeout(0.1);         // busy and refusal tones end the call soon
        // phones of this network: 7 digits starting with 3 (as a country digit)
        system.setPager([this](const std::string& number) -> MobileLeg* {
            if (number.size() != 7 || number[0] != '3') {
                return nullptr;
            }
            std::unique_ptr<Mobile>& m = paged[number];
            if (!m)
            {
                m.reset(new Mobile());
                m->system = &system;
            }
            return m.get();
        });
        system.setConsoleNumber("1000001");
        system.setSmsCentreCheck([](const std::string&, const std::string& dialled) { return dialled == "1234567"; });
        system.setRouteListener([this](const std::string& trace) { traces.push_back(trace); });
        system.setFailureListener([this](const std::string& caller, const std::string& dialled, Cause cause) {
            failures.push_back(caller + " -> " + dialled + ": " + Dialplan::causeText(cause));
        });
    }

    DialRule echo()
    {
        DialRule r = rule(DialRule::Match::Any, "", DialRule::Target::Endpoint);
        r.endpoint = [this]() {
            endpoints++;
            return std::unique_ptr<AudioEndpoint>(new EchoEndpoint());
        };
        r.name = "echo, 1.0 s, 0 dB";
        return r;
    }

    void run(int steps = 20)
    {
        for (int i = 0; i < steps; i++)
        {
            clock.advance(kAudioFrameSamples);
            system.run();
        }
    }
};

// The rules as text, the rewrite, the lengths, the order, no match.
static void testRules()
{
    DialRule r = rule(DialRule::Match::Prefix, "0", DialRule::Target::Phone);
    r.minLength = 11;
    r.maxLength = 11;
    r.dialStrip = 1;
    r.callerAdd = "0";
    CHECK(r.matchText() == "prefix 0, 11 digits");
    CHECK(r.targetText() == "the phone");
    CHECK(Dialplan::rewrite("02162177526", 1, "") == "2162177526");
    CHECK(Dialplan::rewrite("2163334444", 0, "0") == "02163334444");
    CHECK(Dialplan::rewrite("12", 5, "9") == "9");
    CHECK(Dialplan::rewrite("2163334444", 3, "", "1000001") == "1000001");

    DialRule refuse = rule(DialRule::Match::Exact, "112", DialRule::Target::Refuse);
    refuse.cause = Cause::Busy;
    CHECK(refuse.targetText() == "refused (busy)");

    Dialplan plan;
    plan.setRules({refuse, r, rule(DialRule::Match::Prefix, "555", DialRule::Target::Console)});
    const Dialplan::Context context;

    Dialplan::Result x = plan.route("2163334444", "02162177526", context);
    std::printf("%s\n", x.trace.c_str());
    CHECK(x.rule == 2 && x.dialled == "2162177526" && x.caller == "02163334444");
    CHECK(x.trace == "rule 2 prefix 0, 11 digits: 02162177526 -> 2162177526, caller 2163334444 -> 02163334444, to the phone");
    CHECK(plan.route("1", "0216217752", context).rule == 0);         // 10 digits: too short for rule 2
    CHECK(plan.route("1", "112", context).rule == 1);
    CHECK(plan.route("1", "5551", context).rule == 3 && plan.route("1", "5551", context).dialled == "5551");
    const Dialplan::Result none = plan.route("1", "999", context);
    CHECK(none.rule == 0 && none.trace == "no rule takes 999: refused (unknown number)");
}

// The default rules of a network give what the exchange did before: the SMS centre is the
// protocol's, the console's number the console, a phone (registered or paged), any other echo.
static void testDefaultRules()
{
    Bench b;
    Mobile caller, registered, console;
    caller.system = registered.system = console.system = &b.system;
    b.system.registerSubscriber("3111111", caller);
    b.system.registerSubscriber("3222222", registered);
    b.system.registerSubscriber("1000001", console);
    b.system.setDialplan({rule(DialRule::Match::SmsCentre, "", DialRule::Target::SmsCentre),
        rule(DialRule::Match::Console, "", DialRule::Target::Console),
        rule(DialRule::Match::Phone, "", DialRule::Target::Phone), b.echo()});

    CHECK(b.system.route("3111111", "1234567").rule == 1);
    CHECK(b.system.route("3111111", "1000001").rule == 2);
    CHECK(b.system.route("3111111", "3222222").rule == 3);
    CHECK(b.system.route("3111111", "3999999").rule == 3);       // not registered, of the network's form
    CHECK(b.system.route("3111111", "555").rule == 4);

    // a registered phone
    CHECK(b.system.setup(caller, "3111111", "3222222").ok());
    b.run();
    CHECK(registered.setups == 1 && registered.dialled == "3222222" && registered.callerId == "3111111");
    b.system.release(registered.ref, Cause::Normal);
    b.run();

    // a phone that is not registered: paged
    CHECK(b.system.setup(caller, "3111111", "3999999").ok());
    b.run();
    CHECK(b.paged.count("3999999") == 1 && b.paged["3999999"]->setups == 1);
    b.system.release(b.paged["3999999"]->ref, Cause::Normal);
    b.run();

    // the console
    CHECK(b.system.setup(caller, "3111111", "1000001").ok());
    b.run();
    CHECK(console.setups == 1);
    b.system.release(console.ref, Cause::Normal);
    b.run();

    // another number: echo
    CHECK(b.system.setup(caller, "3111111", "555").ok());
    b.run();
    CHECK(b.endpoints == 1 && b.system.callCount() == 1);
    CHECK(b.traces.back() == "rule 4 any: 555, to echo, 1.0 s, 0 dB");
    for (const std::string& t : b.traces) {
        std::printf("  %s\n", t.c_str());
    }
}

// A rewrite: the called phone is given the rewritten caller; the caller stays busy under its own
// number. A refusal: the caller hears the tone of the cause, then the call ends with it. No rule:
// refused as unknown at once.
static void testRewriteAndRefuse()
{
    Bench b;
    Mobile caller, other, target;
    caller.system = other.system = target.system = &b.system;
    b.system.registerSubscriber("3111111", caller);
    b.system.registerSubscriber("3333333", other);
    b.system.registerSubscriber("3222222", target);
    DialRule strip = rule(DialRule::Match::Prefix, "0", DialRule::Target::Phone);
    strip.minLength = strip.maxLength = 8;
    strip.dialStrip = 1;
    strip.callerAdd = "0";
    DialRule busy = rule(DialRule::Match::Exact, "112", DialRule::Target::Refuse);
    busy.cause = Cause::Busy;
    b.system.setDialplan({strip, busy, rule(DialRule::Match::Phone, "", DialRule::Target::Phone)});

    CHECK(b.system.setup(caller, "3111111", "03222222").ok());
    b.run();
    CHECK(target.setups == 1 && target.dialled == "3222222" && target.callerId == "03111111");
    // the caller is busy under its own number, not the rewritten one
    CHECK(b.system.setup(other, "3333333", "3111111").ok());
    b.run();
    CHECK(other.releases == 1 && other.releaseCause == Cause::Busy);
    b.system.release(target.ref, Cause::Normal);
    b.run();

    const int before = caller.releases;
    CHECK(b.system.setup(caller, "3111111", "112").ok());
    b.run();                    // the tone plays its timeout, then the call ends
    CHECK(caller.releases == before + 1 && caller.releaseCause == Cause::Busy);

    // no rule: the tone of an unknown number, then the call ends with that cause
    const size_t failures = b.failures.size();
    CHECK(b.system.setup(caller, "3111111", "999").ok());
    b.run();
    CHECK(caller.releases == before + 2 && caller.releaseCause == Cause::InvalidNumber);
    // the rule says why; no failure afterwards (refused at the setup)
    CHECK(b.traces.back() == "no rule takes 999: refused (unknown number)");
    CHECK(b.failures.size() == failures);
    // any number to a phone, one the network cannot page (not of its form): the same
    b.system.setDialplan({rule(DialRule::Match::Any, "", DialRule::Target::Phone)});
    CHECK(b.system.setup(caller, "3111111", "41234567").ok());
    b.run();
    CHECK(caller.releases == before + 3 && caller.releaseCause == Cause::InvalidNumber);

    // a test call with its called leg is not routed: the number stays, no rule runs
    const size_t traces = b.traces.size();
    CHECK(b.system.setup(caller, "3111111", "999", &target).ok());
    CHECK(b.traces.size() == traces);
}

// A rule to SIP: the call goes to the SIP leg with the number as rewritten; without a SIP leg,
// and for a call that came by SIP, it is refused as unknown (never back out by SIP).
static void testSip()
{
    Bench b;
    Mobile caller, sip;
    caller.system = sip.system = &b.system;
    b.system.registerSubscriber("3111111", caller);
    DialRule out = rule(DialRule::Match::Prefix, "00", DialRule::Target::Sip);
    out.dialStrip = 2;
    out.dialAdd = "+";
    b.system.setDialplan({out, rule(DialRule::Match::Phone, "", DialRule::Target::Phone)});
    CHECK(out.targetText() == "SIP");

    // no SIP leg yet
    CHECK(b.system.setup(caller, "3111111", "00441234").ok());
    b.run();
    CHECK(caller.releases == 1 && caller.releaseCause == Cause::InvalidNumber && sip.setups == 0);

    b.system.setSipLeg(&sip);
    CHECK(b.system.setup(caller, "3111111", "00441234").ok());
    b.run();
    CHECK(sip.setups == 1 && sip.dialled == "+441234" && sip.callerId == "3111111" && caller.answered);
    b.system.release(caller.ref, Cause::Normal);
    b.run();

    // from SIP: to a phone it goes; to SIP again it is refused
    Mobile phone;
    phone.system = &b.system;
    b.system.registerSubscriber("3222222", phone);
    CHECK(b.system.setup(sip, "+441234", "3222222").ok());
    b.run();
    CHECK(phone.setups == 1 && phone.callerId == "+441234");
    const int setups = sip.setups;
    CHECK(b.system.setup(sip, "+441234", "00449999").ok());
    b.run();
    CHECK(sip.setups == setups && sip.releaseCause == Cause::InvalidNumber);
}

// A far end that refuses at once with a cause (SIP: 486, 404, 503).
struct Refusing : public MobileLeg
{
    CellularSystem* system = nullptr;
    Cause cause = Cause::Busy;

    void setup(CallRef callref, const std::string&, NumberType, const std::string&) override { system->release(callref, cause); }
    void proceeding(CallRef) override {}
    void alerting(CallRef) override {}
    void answer(CallRef) override {}
    void release(CallRef, Cause) override {}
    bool numberBusyInCall() const override { return false; }
};

// A call that fails before the answer is logged once with its cause and the tone the caller hears:
// the far end busy (SIP 486), a busy phone, a far end with no channel. No line for a caller from
// SIP (it says the cause itself).
static void testFailedLog()
{
    Bench b;
    Mobile caller, inCall, other;
    caller.system = inCall.system = other.system = &b.system;
    Refusing sip;
    sip.system = &b.system;
    b.system.registerSubscriber("3111111", caller);
    b.system.registerSubscriber("3222222", inCall);
    b.system.registerSubscriber("3333333", other);
    b.system.setSipLeg(&sip);
    b.system.setDialplan({rule(DialRule::Match::Prefix, "55", DialRule::Target::Sip), rule(DialRule::Match::Phone, "", DialRule::Target::Phone)});
    CHECK(b.system.setup(caller, "3111111", "552").ok());
    b.run();
    CHECK(b.failures.size() == 1 && b.failures.back() == "3111111 -> 552: busy" && caller.releaseCause == Cause::Busy);

    sip.cause = Cause::NoChannel;
    CHECK(b.system.setup(caller, "3111111", "553").ok());
    b.run();
    CHECK(b.failures.size() == 2 && b.failures.back() == "3111111 -> 553: congestion");

    // a phone in a call is busy
    CHECK(b.system.setup(other, "3333333", "3222222").ok());
    b.run();
    CHECK(b.system.setup(caller, "3111111", "3222222").ok());
    b.run();
    CHECK(b.failures.size() == 3 && b.failures.back() == "3111111 -> 3222222: busy");

    // the caller hangs up during the tone: nothing more
    sip.cause = Cause::Busy;
    const CallRouter::SetupResult hangUp = b.system.setup(caller, "3111111", "554");
    CHECK(hangUp.ok());
    b.system.run();
    b.system.run();
    CHECK(b.failures.size() == 4);
    b.system.release(hangUp.callref, Cause::Normal);
    b.run();
    CHECK(b.failures.size() == 4);

    // refused at the setup (a rule, no rule): the rule's trace says why, no failure
    b.system.setDialplan({rule(DialRule::Match::Phone, "", DialRule::Target::Phone)});
    CHECK(b.system.setup(caller, "3111111", "999").ok());
    b.run();
    CHECK(b.failures.size() == 4 && b.traces.back() == "no rule takes 999: refused (unknown number)");

    // from SIP: none
    b.system.setSipLeg(nullptr);
    CHECK(b.system.setup(sip, "+441234", "3222222").ok());
    b.run();
    CHECK(b.failures.size() == 4);
    for (const std::string& t : b.failures) {
        std::printf("  %s\n", t.c_str());
    }
}

int main()
{
    testFailedLog();
    testSip();
    testRules();
    testDefaultRules();
    testRewriteAndRefuse();

    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("dialplan tests passed\n");
    return 0;
}
