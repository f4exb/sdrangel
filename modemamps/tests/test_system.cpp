///////////////////////////////////////////////////////////////////////////////////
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

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "ampsfvc.h"
#include "ampsmessages.h"
#include "ampssystem.h"

using namespace modemamps;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

// The test network: 353 CC/PC, 356 and 359 VC, SID 54; the phone of the capture
static const int kCc = 0;
static const int kVc = 1;

struct Network
{
    modemcellular::SampleClock clock;
    AmpsSystem system;
    std::vector<std::string> calls;
    int clears = 0;
    int registrations = 0;
    bool accept = true;

    static AmpsSystemConfig config(double roundTrip = 0.0)
    {
        AmpsSystemConfig c;
        c.si.sid = 54;
        c.channels = {{353, AmpsChannelType::ControlPaging, 0}, {356, AmpsChannelType::Voice, 0},
            {359, AmpsChannelType::Voice, 0}};
        c.roundTrip = roundTrip;
        return c;
    }

    explicit Network(double roundTrip = 0.0) :
        clock(48000.0),
        system(clock, config(roundTrip))
    {
        system.setCallHandler([this](const AmpsSubscriber&, const std::string& d) {
            calls.push_back(d);
            return accept;
        });
        system.setClearHandler([this](const AmpsSubscriber&) { clears++; });
        system.setRegistrationHandler([this](const AmpsSubscriber&, bool) { registrations++; });
    }

    void wait(double seconds)
    {
        const int64_t step = 480;
        for (int64_t s = 0; s < static_cast<int64_t>(seconds * 48000.0); s += step)
        {
            clock.advance(step);
            system.run();
        }
    }
};

static ReccMessage phone(uint8_t t, uint8_t order, uint8_t ordq, const std::string& dialled)
{
    ReccMessage m;
    m.t = t;
    m.order = order;
    m.ordq = ordq;
    m.min1 = ReccAssembler::min1Of(AmpsVariant::Amps, "2177526");
    m.min2 = ReccAssembler::min2Of("216");
    m.esn = 0xe0ec3aac;
    m.hasEsn = true;
    m.dialled = dialled;
    return m;
}

static uint64_t field(const WordDef& def, uint64_t word, const char *name)
{
    return wordField(def, word, name);
}

// The registration: acknowledged once on the FOCC with its order echoed, then gone
static void testRegistration()
{
    Network n;
    FoccMessage m;

    n.system.receivedRecc(kCc, phone(1, kOrderRegistration, 3, ""));
    CHECK(n.registrations == 1);
    CHECK(n.system.nextFocc(kCc, m));
    CHECK(field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderRegistration);
    CHECK(field(words::kExtendedAddressOrder, m.word2, "ORDQ") == 3);
    CHECK(field(words::kAbbreviatedAddress, m.word1, "MIN1") == ReccAssembler::min1Of(AmpsVariant::Amps, "2177526"));
    CHECK(!n.system.nextFocc(kCc, m));
    CHECK(n.system.transactions().empty());
    CHECK(n.system.registeredCount() == 1);
    int seen = 0;
    n.system.forEachRegistered([&seen](const AmpsSubscriber& s) { seen += s.number(AmpsVariant::Amps) == "2162177526"; });
    CHECK(seen == 1);

    // a power down (MSG_TYPE 1) is acknowledged the same way, and the phone is gone
    ReccMessage down = phone(1, kOrderRegistration, 3, "");
    down.msgType = 1;
    n.system.receivedRecc(kCc, down);
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "LOCAL/MSG_TYPE") == 1);
    CHECK(n.system.registeredCount() == 0 && n.registrations == 2);
}

// An origination to 555 as in the capture: the designation of 356 (SCC 0, VMAC 4), the SAT of the
// phone, the call, the phone's tone of 1.67 s releases it
static void testOrigination()
{
    Network n;
    FoccMessage m;

    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    CHECK(n.calls.size() == 1 && n.calls[0] == "555");
    CHECK(n.system.nextFocc(kCc, m));
    CHECK(field(words::kExtendedAddressChannel, m.word2, "CHAN") == 356);
    CHECK(field(words::kExtendedAddressChannel, m.word2, "SCC") == 0 && field(words::kExtendedAddressChannel, m.word2, "VMAC") == 4);
    CHECK(n.system.mode(kVc) == AmpsMode::Silence);         // keyed while the designation goes out
    CHECK(!n.system.nextFocc(kCc, m));                      // sent: the phone is moved
    CHECK(n.system.transactions().size() == 1 && n.system.transactions()[0].state == AmpsSystem::State::MoAssignConfirm);

    n.wait(0.5);
    n.system.satChanged(kVc, 0);
    CHECK(n.system.mode(kVc) == AmpsMode::Audio && n.system.transactions()[0].state == AmpsSystem::State::Call);

    n.wait(5.0);
    n.system.signallingTone(kVc, true);
    n.wait(1.67);
    n.system.signallingTone(kVc, false);
    CHECK(n.clears == 1 && n.system.transactions().empty() && n.system.mode(kVc) == AmpsMode::Off);
}

// The network refuses the call: reorder on the FOCC (ORDER 4), then gone
static void testRefused()
{
    Network n;
    FoccMessage m;

    n.accept = false;
    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderReorder);
    CHECK(!n.system.nextFocc(kCc, m) && n.system.transactions().empty());
    CHECK(n.system.mode(kVc) == AmpsMode::Off);
}

static void connect(Network& n)
{
    FoccMessage m;
    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    n.system.satChanged(kVc, 0);
}

// The phone takes the first repeat of the designation and comes over: its SAT on the voice channel
// before the system has moved the call there (the designation still going out) is kept and
// confirms the channel when it does
static void testSatBeforeAssignment()
{
    Network n;
    FoccMessage m;

    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    n.system.nextFocc(kCc, m);              // the designation goes out, the voice channel keyed
    CHECK(n.system.mode(kVc) == AmpsMode::Silence);
    n.system.satChanged(kVc, 0);            // the phone is there already
    n.system.nextFocc(kCc, m);              // the designation is out: the call on the voice channel
    CHECK(n.system.transactions().size() == 1 && n.system.transactions()[0].state == AmpsSystem::State::Call
        && n.system.mode(kVc) == AmpsMode::Audio);
}

// A phone that calls and takes its voice channel registered by it (R 1: REGH and REGR); its power
// down takes it off. With REGR 0 the network cannot know the phone's R: not counted. A call that
// does not reach the voice channel does not count.
static void testRegisteredByCall()
{
    {
        Network n;
        connect(n);
        CHECK(n.system.registeredCount() == 1 && n.registrations == 1);
        n.system.receivedRecc(kCc, [] { ReccMessage m = phone(1, kOrderRegistration, 0, ""); m.msgType = 1; m.ordq = 3; return m; }());
        CHECK(n.system.registeredCount() == 0);
    }
    {
        AmpsSystemConfig c = Network::config();
        c.si.regr = 0;
        modemcellular::SampleClock clock(48000.0);
        AmpsSystem system(clock, c);
        system.setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
        FoccMessage m;
        system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
        system.nextFocc(kCc, m);
        system.nextFocc(kCc, m);
        system.satChanged(kVc, 0);
        CHECK(system.transactions().size() == 1 && system.transactions()[0].state == AmpsSystem::State::Call);
        CHECK(system.registeredCount() == 0);
    }
    {
        Network n;
        FoccMessage m;
        n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
        n.system.nextFocc(kCc, m);
        n.system.nextFocc(kCc, m);
        n.wait(12.0);                       // no SAT: released
        CHECK(n.system.registeredCount() == 0 && n.registrations == 0);
    }
}

// A phone of another base station (or its image in the receiver) on the voice channel just
// designated: its SAT is not the channel's and does not confirm it, also when it is there before
// the designation is out; the channel's own SAT does.
static void testForeignSat()
{
    Network n;
    FoccMessage m;

    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    n.system.nextFocc(kCc, m);              // the designation goes out (SAT 0)
    n.system.satChanged(kVc, 1);            // another SAT there already
    n.system.nextFocc(kCc, m);
    CHECK(n.system.transactions().size() == 1 && n.system.transactions()[0].state == AmpsSystem::State::MoAssignConfirm);
    CHECK(n.system.mode(kVc) == AmpsMode::Silence);
    n.wait(0.5);
    n.system.satChanged(kVc, 2);
    CHECK(n.system.transactions()[0].state == AmpsSystem::State::MoAssignConfirm);
    n.system.satChanged(kVc, 0);
    CHECK(n.system.transactions()[0].state == AmpsSystem::State::Call && n.system.mode(kVc) == AmpsMode::Audio);

    // a voice channel on SAT 1 (the B presets): designated with SAT 1, confirmed by SAT 1 only
    AmpsSystemConfig c = Network::config();
    c.channels[1].scc = 1;
    modemcellular::SampleClock clock(48000.0);
    AmpsSystem system(clock, c);
    system.setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
    system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    CHECK(system.nextFocc(kCc, m) && field(words::kExtendedAddressChannel, m.word2, "SCC") == 1);
    system.nextFocc(kCc, m);
    system.satChanged(kVc, 0);
    CHECK(system.transactions()[0].state == AmpsSystem::State::MoAssignConfirm);
    system.satChanged(kVc, 1);
    CHECK(system.transactions()[0].state == AmpsSystem::State::Call);
}

// No SAT on the voice channel within 5 s: our release on the FVC, again and again, the network told;
// the phone's tone of 1 s confirms it
static void testNoSat()
{
    Network n;
    FoccMessage m;
    uint64_t w = 0;

    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    n.wait(4.9);
    CHECK(n.system.mode(kVc) == AmpsMode::Silence);
    n.wait(0.2);
    CHECK(n.system.mode(kVc) == AmpsMode::Frame && n.clears == 1);
    for (int i = 0; i < 3; i++)
    {
        CHECK(n.system.nextFvc(kVc, w));
        CHECK(field(words::kFvcOrder, w, "ORDER") == kOrderRelease && field(words::kFvcOrder, w, "SCC") == 3);
    }
    n.system.signallingTone(kVc, true);
    n.wait(1.0);
    n.system.signallingTone(kVc, false);
    CHECK(n.system.transactions().empty() && n.system.mode(kVc) == AmpsMode::Off);
}

// The network releases the call: the release on the FVC (the network is not told back); no
// confirmation within 5 s: idle anyway
static void testNetworkRelease()
{
    Network n;
    uint64_t w = 0;

    connect(n);
    CHECK(n.system.releaseCall("2162177526"));
    CHECK(n.system.mode(kVc) == AmpsMode::Frame && n.clears == 0);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderRelease);
    n.wait(5.1);
    CHECK(n.system.transactions().empty() && n.system.mode(kVc) == AmpsMode::Off);
    CHECK(!n.system.releaseCall("2162177526"));
}

// The SAT lost: back within 5 s the call goes on, gone for 5 s our release
static void testSatFade()
{
    Network n;

    connect(n);
    n.system.satChanged(kVc, -1);
    n.wait(3.0);
    n.system.satChanged(kVc, 0);
    n.wait(5.0);
    CHECK(n.system.mode(kVc) == AmpsMode::Audio && n.clears == 0);
    n.system.satChanged(kVc, -1);
    n.wait(5.1);
    CHECK(n.system.mode(kVc) == AmpsMode::Frame && n.clears == 1);
}

// A tone of 0.5 s is a flash, the call goes on; a tone held 3 s releases
static void testFlashAndHeldTone()
{
    Network n;

    connect(n);
    n.system.signallingTone(kVc, true);
    n.wait(0.5);
    n.system.signallingTone(kVc, false);
    CHECK(n.system.mode(kVc) == AmpsMode::Audio && n.clears == 0);
    n.system.signallingTone(kVc, true);
    n.wait(3.1);
    CHECK(n.clears == 1 && n.system.mode(kVc) == AmpsMode::Off);
}

// A flash and its called address (553-A 2.6.4.4): orders wait while the phone's tone is on (they
// would cut the flash short); a second after the flash Send Called-Address; the digits are taken only
// in its window, 10 s from the end of the flash and the round trip; no answer is logged
// The tone's length is the detector's (its windows), not the time between its detections: a tone
// timed 0.1 s on the clock but 0.4 s long is a flash, one timed 0.4 s but 0.1 s long is none
static void testToneLength()
{
    Network n(0.5);
    int flashes = 0;

    n.system.setFlashHandler([&flashes](const AmpsSubscriber&, const std::string&) { flashes++; });
    connect(n);
    n.system.signallingTone(kVc, true);
    n.wait(0.1);
    n.system.signallingTone(kVc, false, 0.4);
    CHECK(flashes == 1);
    n.wait(3.0);
    n.system.signallingTone(kVc, true);
    n.wait(0.4);
    n.system.signallingTone(kVc, false, 0.1);
    CHECK(flashes == 1 && n.system.transactions().size() == 1);
}

// The windows of the tone in the conversation: a flash 0.25-0.65 s with the SAT at its end, a
// release from 1.5 s, neither between (logged) or shorter
static void testToneWindows()
{
    Network n(0.5);
    int flashes = 0;
    std::vector<std::string> logs;
    const auto tone = [&n](double length) {
        n.system.signallingTone(kVc, true);
        n.system.signallingTone(kVc, false, length);
        n.wait(3.0);                    // the called address asked for after a flash, and given up
    };

    n.system.setLogHandler([&logs](const std::string& t) { logs.push_back(t); });
    n.system.setFlashHandler([&flashes](const AmpsSubscriber&, const std::string&) { flashes++; });
    connect(n);
    tone(0.2);
    CHECK(flashes == 0);
    tone(0.267);
    CHECK(flashes == 1);
    tone(0.6);
    CHECK(flashes == 2);
    tone(0.8);
    tone(1.4);
    CHECK(flashes == 2 && n.system.transactions().size() == 1);
    CHECK(std::find(logs.begin(), logs.end(), "2162177526: tone of 1.40 s, neither a flash nor a release: ignored") != logs.end());
    // a flash's length, the SAT gone at its end (the phone left): no flash
    n.system.signallingTone(kVc, true);
    n.system.satChanged(kVc, -1);
    n.system.signallingTone(kVc, false, 0.4);
    CHECK(flashes == 2);
    CHECK(std::find(logs.begin(), logs.end(), "2162177526: tone of 0.40 s without the SAT at its end: not a flash, ignored") != logs.end());
    n.system.satChanged(kVc, 0);
    n.system.signallingTone(kVc, true);
    n.system.signallingTone(kVc, false, 1.5);
    CHECK(n.system.transactions().empty());
}

// The fast detector's tone (the gate) holds an order in the conversation: closing alone it lets the
// order go (no flash), with the slow detector on the order waits for that too; no gate without the
// SAT; a gate the slow detector does not confirm in 0.5 s lets it go
static void testToneGate()
{
    Network n(0.5);
    uint64_t w = 0;
    int flashes = 0;
    std::vector<std::string> logs;
    const std::string number = "2162177526";
    const auto auditOut = [&n, &w]() {
        const bool out = n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderAudit;
        while (n.system.nextFvc(kVc, w)) {
        }
        return out;
    };

    n.system.setLogHandler([&logs](const std::string& t) { logs.push_back(t); });
    n.system.setFlashHandler([&flashes](const AmpsSubscriber&, const std::string&) { flashes++; });
    connect(n);
    CHECK(n.system.toneGateWanted(kVc) && !n.system.toneGateWanted(kCc));

    // the gate alone: held, then goes when it closes
    n.system.signallingToneGate(kVc, true);
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.mode(kVc) == AmpsMode::Audio && !n.system.nextFvc(kVc, w));
    n.wait(0.1);
    n.system.signallingToneGate(kVc, false);
    CHECK(auditOut() && flashes == 0);

    // the gate and the slow detector: the gate closing first, the order waits for the slow one
    n.wait(1.0);
    n.system.signallingToneGate(kVc, true);
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent);
    n.wait(0.25);
    n.system.signallingTone(kVc, true);
    n.wait(0.15);
    n.system.signallingToneGate(kVc, false);
    CHECK(n.system.mode(kVc) == AmpsMode::Audio && !n.system.nextFvc(kVc, w));
    n.system.signallingTone(kVc, false, 0.4);
    CHECK(flashes == 1 && auditOut());
    n.wait(12.0);                           // the flash's Send Called-Address and its window over
    while (n.system.nextFvc(kVc, w)) {
    }

    // no gate without the SAT
    n.system.satChanged(kVc, -1);
    n.system.signallingToneGate(kVc, true);
    n.system.satChanged(kVc, 0);
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent && auditOut());
    n.system.signallingToneGate(kVc, false);

    // not confirmed in 0.5 s: no tone, the order goes
    n.system.signallingToneGate(kVc, true);
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent);
    n.wait(0.45);
    CHECK(!n.system.nextFvc(kVc, w));
    n.wait(0.1);
    CHECK(auditOut() && flashes == 1);
    CHECK(std::find(logs.begin(), logs.end(), number + ": the fast detector's tone not confirmed in 0.5 s: no tone, the orders go") != logs.end());
}

static void testFlashCalledAddress()
{
    Network n(0.5);
    uint64_t w = 0;
    std::vector<std::string> digits;
    std::vector<std::string> logs;
    const auto logged = [&logs](const std::string& text) {
        return std::find(logs.begin(), logs.end(), text) != logs.end();
    };

    n.system.setLogHandler([&logs](const std::string& t) { logs.push_back(t); });
    n.system.setFlashHandler([&digits](const AmpsSubscriber&, const std::string& d) { digits.push_back(d); });
    connect(n);

    // an order while the tone is on waits for its end
    n.system.signallingTone(kVc, true);
    CHECK(n.system.audit("2162177526") == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.mode(kVc) == AmpsMode::Audio && !n.system.nextFvc(kVc, w));
    n.wait(0.4);
    n.system.signallingTone(kVc, false);
    CHECK(digits.size() == 1 && n.system.mode(kVc) == AmpsMode::Frame);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderAudit);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Audio);

    // a second later: Send Called-Address; the digits come within the window
    n.wait(1.0);
    CHECK(n.system.mode(kVc) == AmpsMode::Frame);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderSendCalledAddress);
    CHECK(!n.system.nextFvc(kVc, w));
    n.system.receivedRvcCalledAddress(kVc, "5551234");
    CHECK(digits.size() == 2 && digits.back() == "5551234");
    n.system.receivedRvcCalledAddress(kVc, "5551234");          // a second one: not asked for, shown only
    CHECK(digits.size() == 2 && logged("2162177526: called address 5551234 not asked for (no Send Called-Address in the 10 s "
        "after a flash), not acted on"));

    // a flash without an answer: after 10 s and the round trip the window ends with a line; an
    // answer later is ignored
    n.system.signallingTone(kVc, true);
    n.wait(0.4);
    n.system.signallingTone(kVc, false);
    n.wait(1.0);
    n.system.nextFvc(kVc, w);
    n.system.nextFvc(kVc, w);
    n.wait(9.3);                                                // 10.3 s after the flash: still open
    CHECK(!logged("2162177526: flash: no called address from the phone (no digits dialled, or the flash was cut short)"));
    n.wait(0.3);
    CHECK(logged("2162177526: flash: no called address from the phone (no digits dialled, or the flash was cut short)"));
    n.system.receivedRvcCalledAddress(kVc, "9");
    CHECK(digits.size() == 3);                                  // the flash, not its late digits
    CHECK(logged("2162177526: called address 9 not asked for (no Send Called-Address in the 10 s after a flash), not acted on"));
    CHECK(n.system.transactions().size() == 1 && n.clears == 0);

    // a flash without new digits: the phone answers with the number of its call (555), which is
    // no digits of the flash
    n.system.signallingTone(kVc, true);
    n.wait(0.4);
    n.system.signallingTone(kVc, false);
    n.wait(1.0);
    n.system.nextFvc(kVc, w);
    n.system.nextFvc(kVc, w);
    n.system.receivedRvcCalledAddress(kVc, "555");
    CHECK(digits.size() == 4);                                  // the flash alone
    CHECK(logged("2162177526: flash: no new digits (the phone answered with the number of its call, 555)"));
    CHECK(!logged("2162177526: flash with 555"));
    // (while the phone rings its tone is on all the time and orders go: testOrders)
}

// The handoff: the new channel keyed with its SAT, the order on the old one, the speech going on;
// the phone's SAT on the new channel moves the call; without it the call stays where the phone is
// heard, or the fade releases it; what is refused
static void testHandoff()
{
    Network n;
    uint64_t w = 0;
    int heard = 0;
    std::vector<float> s(160, 0.1f);
    const std::string number = "2162177526";
    const int kVc2 = 2;

    n.system.setAudioHandlers([&heard](const AmpsSubscriber&, const float*, int c) { heard += c; },
        [](const AmpsSubscriber&, float*, int) {});
    CHECK(n.system.handoff(number, 359) == AmpsSystem::OrderResult::NoCall);
    connect(n);
    CHECK(n.system.handoff(number, 353) == AmpsSystem::OrderResult::Invalid);      // the control channel
    CHECK(n.system.handoff(number, 356) == AmpsSystem::OrderResult::Invalid);      // its own channel
    CHECK(n.system.handoff(number, 400) == AmpsSystem::OrderResult::Invalid);      // not the network's

    // to 359: keyed, the order on 356 (CHAN, SCC, PSCC, VMAC), the speech goes on
    CHECK(n.system.handoff(number, 359) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.mode(kVc2) == AmpsMode::Silence && n.system.mode(kVc) == AmpsMode::Frame);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcHandoff, w, "SCC") == 0 && field(words::kFvcHandoff, w, "CHAN") == 359
        && field(words::kFvcHandoff, w, "PSCC") == 0 && field(words::kFvcHandoff, w, "VMAC") == 4);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Audio);
    n.system.satChanged(kVc, -1);                       // the phone leaves: no fade
    n.system.audioFromMobile(kVc, s.data(), 160);
    CHECK(heard == 160);
    n.system.satChanged(kVc2, 0);                       // it is on 359
    CHECK(n.system.transactions().size() == 1 && n.system.transactions()[0].state == AmpsSystem::State::Call
        && n.system.transactions()[0].channel == kVc2);
    CHECK(n.system.mode(kVc) == AmpsMode::Off && n.system.mode(kVc2) == AmpsMode::Audio);
    n.wait(6.0);
    CHECK(n.clears == 0);

    // back to 356, the phone does not come but stays on 359: the call stays there
    CHECK(n.system.handoff(number, 0) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.mode(kVc) == AmpsMode::Silence);
    n.system.nextFvc(kVc2, w);
    n.system.nextFvc(kVc2, w);
    n.wait(3.1);
    CHECK(n.system.transactions()[0].state == AmpsSystem::State::Call && n.system.transactions()[0].channel == kVc2);
    CHECK(n.system.mode(kVc) == AmpsMode::Off && n.system.mode(kVc2) == AmpsMode::Audio);

    // again, and the phone is on neither: the fade releases the call, both channels free
    CHECK(n.system.handoff(number, 356) == AmpsSystem::OrderResult::Sent);
    n.system.nextFvc(kVc2, w);
    n.system.nextFvc(kVc2, w);
    n.system.satChanged(kVc2, -1);
    n.wait(3.1);
    CHECK(n.system.transactions()[0].state == AmpsSystem::State::Call && n.clears == 0 && n.system.mode(kVc) == AmpsMode::Off);
    n.wait(5.1);
    CHECK(n.clears == 1);
}

// The combined channel (CC/PC/VC): the last choice of a voice channel; for a call it stops being the
// control channel (designated with its own number), the network cannot page meanwhile, after the
// call it is the control channel again
static void testCombined()
{
    modemcellular::SampleClock clock(48000.0);
    AmpsSystemConfig c;
    c.si.sid = 54;
    c.channels = {{353, AmpsChannelType::ControlPagingVoice, 0}};
    AmpsSystem system(clock, c);
    FoccMessage m;
    int clears = 0;
    const auto wait = [&clock, &system](double seconds) {
        for (int64_t s = 0; s < static_cast<int64_t>(seconds * 48000.0); s += 480)
        {
            clock.advance(480);
            system.run();
        }
    };

    system.setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
    system.setClearHandler([&clears](const AmpsSubscriber&) { clears++; });
    CHECK(system.mode(0) == AmpsMode::Control);
    system.receivedRecc(0, phone(1, kOrderPage, 0, "555"));
    CHECK(system.nextFocc(0, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 353);
    CHECK(system.mode(0) == AmpsMode::Control);             // the designation still on the FOCC
    CHECK(!system.nextFocc(0, m) && system.mode(0) == AmpsMode::Silence);
    system.satChanged(0, 0);
    CHECK(system.mode(0) == AmpsMode::Audio && system.transactions()[0].state == AmpsSystem::State::Call);
    // no control channel meanwhile: no paging, an idle phone's order waits
    modemcellular::Cause cause = modemcellular::Cause::Normal;
    CHECK(!system.startCall("2162170000", &cause) && cause == modemcellular::Cause::NoChannel);
    CHECK(system.audit("2162170000") == AmpsSystem::OrderResult::Busy);
    // the phone's release: the control channel again
    system.signallingTone(0, true);
    wait(1.7);
    system.signallingTone(0, false);
    CHECK(clears == 1 && system.mode(0) == AmpsMode::Control && system.transactions().empty());
    CHECK(system.startCall("2162170000"));

    // with a voice channel free, the combined channel stays the control channel
    AmpsSystemConfig c2 = c;
    c2.channels.push_back({356, AmpsChannelType::Voice, 0});
    AmpsSystem both(clock, c2);
    both.setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
    both.receivedRecc(0, phone(1, kOrderPage, 0, "555"));
    CHECK(both.nextFocc(0, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 356);
    both.nextFocc(0, m);
    CHECK(both.mode(0) == AmpsMode::Control && both.mode(1) == AmpsMode::Silence);
}

// The audio taps see the speech of a call both ways (listening in, touch tones), not before it
static void testAudioTaps()
{
    Network n;
    int from = 0;
    int to = 0;
    std::vector<float> s(160, 0.1f);

    n.system.setAudioHandlers([](const AmpsSubscriber&, const float*, int) {}, [](const AmpsSubscriber&, float*, int) {});
    n.system.setAudioTaps([&from](const AmpsSubscriber& p, const float*, int c) { from += p.number(AmpsVariant::Amps) == "2162177526" ? c : 0; },
        [&to](const AmpsSubscriber&, const float*, int c) { to += c; });
    n.system.audioFromMobile(kVc, s.data(), 160);
    CHECK(from == 0);
    connect(n);
    n.system.audioFromMobile(kVc, s.data(), 160);
    n.system.audioToMobile(kVc, s.data(), 160);
    CHECK(from == 160 && to == 160);
}

struct Mt
{
    int alerting = 0;
    int answered = 0;
    std::vector<modemcellular::Cause> failed;
};

static void mtHandlers(Network& n, Mt& mt)
{
    n.system.setCallToPhoneHandlers([&mt](const AmpsSubscriber&) { mt.alerting++; },
        [&mt](const AmpsSubscriber&) { mt.answered++; },
        [&mt](const AmpsSubscriber&, modemcellular::Cause c) { mt.failed.push_back(c); });
}

// A call to the phone: paged on the FOCC (ORDER 0), its page response (T 0), the designation, its SAT,
// the alert on the FVC, its tone (ringing), the tone off (answered), the call
static void testCallToPhone()
{
    Network n;
    Mt mt;
    FoccMessage m;
    uint64_t w = 0;

    mtHandlers(n, mt);
    n.system.receivedRecc(kCc, phone(1, kOrderRegistration, 3, ""));
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    CHECK(n.system.startCall("2162177526"));
    CHECK(n.system.nextFocc(kCc, m));
    CHECK(field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderPage && field(words::kExtendedAddressOrder, m.word2, "SCC") == 3);
    CHECK(!n.system.nextFocc(kCc, m));                      // sent: waiting for the response
    n.wait(1.0);
    n.system.receivedRecc(kCc, phone(0, kOrderPage, 0, ""));
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 356);
    CHECK(!n.system.nextFocc(kCc, m));
    CHECK(n.system.mode(kVc) == AmpsMode::Silence);
    n.system.satChanged(kVc, 0);
    CHECK(n.system.mode(kVc) == AmpsMode::Frame);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderAlert);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Silence);
    n.wait(0.5);
    n.system.signallingTone(kVc, true);
    CHECK(mt.alerting == 1 && n.system.mode(kVc) == AmpsMode::Audio);
    n.wait(3.0);
    n.system.signallingTone(kVc, false);
    CHECK(mt.answered == 1 && mt.failed.empty());
    CHECK(n.system.transactions().size() == 1 && n.system.transactions()[0].state == AmpsSystem::State::Call);
    // a phone in a call is busy
    modemcellular::Cause cause = modemcellular::Cause::Normal;
    CHECK(!n.system.startCall("2162177526", &cause) && cause == modemcellular::Cause::Busy);
    CHECK(!n.system.startCall("21621775", &cause) && cause == modemcellular::Cause::InvalidNumber);
}

// With caller id on: the first alert is the alert with info (ORDER 17, the length, the characters),
// the phone rings on it as on the alert
static void testCallerId()
{
    AmpsSystemConfig c = Network::config();
    c.sendCallerId = true;
    modemcellular::SampleClock clock(48000.0);
    AmpsSystem system(clock, c);
    FoccMessage m;
    uint64_t w = 0;
    std::vector<uint64_t> sent;

    CHECK(system.startCall("2162177526", nullptr, "1000001"));
    system.nextFocc(kCc, m);
    system.nextFocc(kCc, m);
    system.receivedRecc(kCc, phone(0, kOrderPage, 0, ""));
    system.nextFocc(kCc, m);
    system.nextFocc(kCc, m);
    system.satChanged(kVc, 0);
    while (system.nextFvc(kVc, w)) {
        sent.push_back(w);
    }
    CHECK(sent.size() == 5 && sent == fvc::alertWithInfo(0, "1000001"));
    CHECK(system.mode(kVc) == AmpsMode::Silence);
}

// The tester's orders: to an idle phone on the FOCC (sent once, its confirmation on the RECC shown),
// in the call on the FVC (back to the speech after them), while it rings back to the ringing; what
// is refused
static void testOrders()
{
    Network n;
    Mt mt;
    FoccMessage m;
    uint64_t w = 0;
    std::vector<std::string> logs;
    const std::string number = "2162177526";
    const auto logged = [&logs](const std::string& text) {
        for (const std::string& l : logs) {
            if (l == text) {
                return true;
            }
        }
        return false;
    };

    n.system.setLogHandler([&logs](const std::string& t) { logs.push_back(t); });
    mtHandlers(n, mt);

    // idle: audit and message waiting on the FOCC
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "SCC") == 3
        && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderAudit
        && field(words::kAbbreviatedAddress, m.word1, "MIN1") == ReccAssembler::min1Of(AmpsVariant::Amps, "2177526"));
    CHECK(!n.system.nextFocc(kCc, m) && n.system.transactions().empty());
    n.system.receivedRecc(kCc, phone(0, kOrderAudit, 0, ""));
    CHECK(logged(number + ": Audit confirmed"));
    CHECK(n.system.messageWaiting(number, 3) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderMessageWaiting
        && field(words::kExtendedAddressOrder, m.word2, "ORDQ") == 0 && field(words::kExtendedAddressOrder, m.word2, "LOCAL/MSG_TYPE") == 3);
    CHECK(!n.system.nextFocc(kCc, m));
    // the idle phone's confirmations (553-A 2.6.2.3): Message Waiting, Abbreviated Alert, and the
    // Protocol Capability Indicator with its MPCI; a reserved ORDQ of Message Waiting is none
    ReccMessage c = phone(0, kOrderMessageWaiting, 0, "");
    c.msgType = 3;
    n.system.receivedRecc(kCc, c);
    CHECK(logged(number + ": Message Waiting confirmed"));
    n.system.receivedRecc(kCc, phone(0, kOrderAlert, 1, ""));
    CHECK(logged(number + ": Abbreviated Alert confirmed"));
    c = phone(0, kOrderProtocolCapability, 4, "");
    c.mpci = 3;
    n.system.receivedRecc(kCc, c);
    CHECK(logged(number + ": Protocol Capability Indicator confirmed: MPCI 3, IS-136 dual-mode mobile station"));
    // T 1: the phone's capability registration, without (MSG_TYPE 0) and with Word C (1); a
    // confirmation (T 0) has no MSG_TYPE 1
    c = phone(1, kOrderProtocolCapability, 4, "");
    c.mpci = 2;
    n.system.receivedRecc(kCc, c);
    CHECK(logged(number + ": protocol capability registration: MPCI 2, IS-95 dual-mode mobile station"));
    c.mpci = 1;
    c.msgType = 1;
    n.system.receivedRecc(kCc, c);
    CHECK(logged(number + ": protocol capability registration: MPCI 1, 627 dual-mode mobile station"));
    c.t = 0;
    n.system.receivedRecc(kCc, c);
    CHECK(logged(number + ": unsupported RECC message, ORDER 26 ORDQ 4 MSG_TYPE 1"));
    n.system.receivedRecc(kCc, phone(0, kOrderMessageWaiting, 1, ""));
    CHECK(logged(number + ": unsupported RECC message, ORDER 5 ORDQ 1 MSG_TYPE 0"));
    CHECK(n.system.transactions().empty());
    // change power is of a call only; values out of range
    CHECK(n.system.changePower(number, 2) == AmpsSystem::OrderResult::NoCall);
    CHECK(n.system.changePower(number, 8) == AmpsSystem::OrderResult::Invalid);
    CHECK(n.system.messageWaiting(number, 32) == AmpsSystem::OrderResult::Invalid);
    CHECK(n.system.messageWaiting(number, -1) == AmpsSystem::OrderResult::Invalid);
    CHECK(n.system.audit("216217752") == AmpsSystem::OrderResult::Invalid);

    // a call to the phone: paged (busy), ringing (message waiting on the FVC, back to ringing)
    CHECK(n.system.startCall(number));
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Busy);
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    n.system.receivedRecc(kCc, phone(0, kOrderPage, 0, ""));
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    n.system.satChanged(kVc, 0);
    n.system.nextFvc(kVc, w);
    n.system.nextFvc(kVc, w);
    // the alert waits for the phone's tone (553-A Waiting for Order): change power goes, back to the
    // silence; the flash with info the phone would ignore now waits (busy)
    CHECK(n.system.changePower(number, 3) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.flashWithInfo(number, "Hi") == AmpsSystem::OrderResult::Busy);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderChangePower && field(words::kFvcOrder, w, "ORDQ") == 3);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Silence);
    // an audit still waiting when the phone rings goes then
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent);
    n.system.signallingTone(kVc, true);
    CHECK(mt.alerting == 1 && n.system.mode(kVc) == AmpsMode::Frame);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderAudit);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Audio);
    // ringing (Waiting for Answer): the flash with info goes, a second caller text
    CHECK(n.system.flashWithInfo(number, "Hi") == AmpsSystem::OrderResult::Sent);
    std::vector<uint64_t> flash;
    while (n.system.nextFvc(kVc, w)) {
        flash.push_back(w);
    }
    CHECK(flash == fvc::flashWithInfo(0, "Hi") && n.system.mode(kVc) == AmpsMode::Audio);
    CHECK(n.system.disableDtmf(number) == AmpsSystem::OrderResult::NoCall);       // ringing: not taken (2.6.4.4 only)
    CHECK(n.system.messageWaiting(number, 31) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.mode(kVc) == AmpsMode::Frame);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderMessageWaiting
        && field(words::kFvcOrder, w, "ORDQ") == 0 && field(words::kFvcOrder, w, "LOCAL/MSG_TYPE") == 31);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Audio);

    // answered: change power and audit on the FVC, the phone confirms on the RVC
    n.system.signallingTone(kVc, false);
    CHECK(mt.answered == 1 && n.system.transactions()[0].state == AmpsSystem::State::Call);
    CHECK(n.system.changePower(number, 2) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderChangePower && field(words::kFvcOrder, w, "ORDQ") == 2);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderAudit);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Audio);
    n.system.receivedRvcOrder(kVc, kOrderChangePower, 2);
    CHECK(logged(number + ": Change Power to Power Level 2 confirmed"));
    // disable DTMF in the conversation (ORDER 22, not 23: Message Encryption Mode)
    CHECK(n.system.disableDtmf(number) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == 22 && field(words::kFvcOrder, w, "ORDQ") == 0);
    CHECK(!n.system.nextFvc(kVc, w) && n.system.mode(kVc) == AmpsMode::Audio);
    n.system.receivedRvcOrder(kVc, kOrderDisableDtmf, 0);
    CHECK(logged(number + ": Disable DTMF confirmed"));
    // a text to the display in the call: the words of the flash with info, back to the speech
    CHECK(n.system.flashWithInfo(number, "Call waiting") == AmpsSystem::OrderResult::Sent);
    std::vector<uint64_t> sent;
    while (n.system.nextFvc(kVc, w)) {
        sent.push_back(w);
    }
    CHECK(sent == fvc::flashWithInfo(0, "Call waiting") && n.system.mode(kVc) == AmpsMode::Audio);
    CHECK(n.system.flashWithInfo(number, "") == AmpsSystem::OrderResult::Invalid);
    CHECK(n.system.flashWithInfo(number, std::string(34, 'x')) == AmpsSystem::OrderResult::Invalid);
    CHECK(n.system.flashWithInfo(number, "caf\xc3\xa9") == AmpsSystem::OrderResult::Invalid);
    CHECK(n.system.flashWithInfo("2162170000", "hi") == AmpsSystem::OrderResult::NoCall);
    CHECK(n.system.transactions().size() == 1 && n.system.transactions()[0].state == AmpsSystem::State::Call);

    // a release goes before the orders
    CHECK(n.system.audit(number) == AmpsSystem::OrderResult::Sent);
    CHECK(n.system.releaseCall(number));
    CHECK(n.system.nextFvc(kVc, w) && field(words::kFvcOrder, w, "ORDER") == kOrderRelease);
}

// No page response: paged again after 8 s, given up 4 s after that
static void testNoPageResponse()
{
    Network n;
    Mt mt;
    FoccMessage m;

    mtHandlers(n, mt);
    CHECK(n.system.startCall("2162177526"));
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    n.wait(7.9);
    CHECK(!n.system.nextFocc(kCc, m));
    n.wait(0.2);
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderPage);
    n.system.nextFocc(kCc, m);
    n.wait(4.1);
    CHECK(mt.failed.size() == 1 && !mt.failed.empty() && mt.failed[0] == modemcellular::Cause::OutOfOrder);
    CHECK(n.system.transactions().empty());
}

// The phone does not ring after three alerts: our release, the call failed
static void testNoRing()
{
    Network n;
    Mt mt;
    FoccMessage m;
    uint64_t w = 0;
    int alerts = 0;

    mtHandlers(n, mt);
    n.system.startCall("2162177526");
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    n.system.receivedRecc(kCc, phone(0, kOrderPage, 0, ""));
    n.system.nextFocc(kCc, m);
    n.system.nextFocc(kCc, m);
    n.system.satChanged(kVc, 0);
    for (int k = 0; k < 6; k++)
    {
        while (n.system.mode(kVc) == AmpsMode::Frame && n.system.nextFvc(kVc, w))
        {
            if (field(words::kFvcOrder, w, "ORDER") == kOrderAlert) {
                alerts++;
            } else {
                break;
            }
        }
        n.wait(1.0);
    }
    CHECK(alerts == 3);
    CHECK(mt.failed.size() == 1 && !mt.failed.empty() && mt.failed[0] == modemcellular::Cause::TempFail);
    CHECK(mt.alerting == 0);
}

// A page waiting for its response does not hold up the control channel: another phone's
// origination meanwhile gets its designation at once, a registration its confirmation; the page
// still times out and is sent again as before
static void testQueueBehindPage()
{
    Network n;
    Mt mt;
    FoccMessage m;

    mtHandlers(n, mt);
    CHECK(n.system.startCall("2162170000"));
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderPage);
    CHECK(!n.system.nextFocc(kCc, m));                      // sent: waiting for the response
    n.wait(1.0);
    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 356
        && field(words::kAbbreviatedAddress, m.word1, "MIN1") == ReccAssembler::min1Of(AmpsVariant::Amps, "2177526"));
    CHECK(!n.system.nextFocc(kCc, m));
    n.system.satChanged(kVc, 0);
    n.system.receivedRecc(kCc, [] { ReccMessage r = phone(1, kOrderRegistration, 3, ""); r.min1 = ReccAssembler::min1Of(AmpsVariant::Amps, "2171111"); return r; }());
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderRegistration);
    CHECK(!n.system.nextFocc(kCc, m));
    // the page: still waiting, sent again 8 s after it went out
    n.wait(6.8);
    CHECK(!n.system.nextFocc(kCc, m));
    n.wait(0.3);
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderPage
        && field(words::kAbbreviatedAddress, m.word1, "MIN1") == ReccAssembler::min1Of(AmpsVariant::Amps, "2170000"));
    CHECK(mt.failed.empty() && n.clears == 0);
}

// The combined channel (CC/PC/VC) alone: a page waits for its response, another phone calls. Its
// designation goes at once; the channel carries the call and pages no more (as startCall refuses
// then): the page fails for want of a channel; the call goes on there
static void testCombinedBehindPage()
{
    modemcellular::SampleClock clock(48000.0);
    AmpsSystemConfig c;
    c.si.sid = 54;
    c.channels = {{353, AmpsChannelType::ControlPagingVoice, 0}};
    AmpsSystem system(clock, c);
    FoccMessage m;
    std::vector<modemcellular::Cause> failed;

    system.setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
    system.setCallToPhoneHandlers(nullptr, nullptr, [&failed](const AmpsSubscriber&, modemcellular::Cause cause) { failed.push_back(cause); });
    CHECK(system.startCall("2162170000"));
    system.nextFocc(0, m);
    CHECK(!system.nextFocc(0, m));
    system.receivedRecc(0, phone(1, kOrderPage, 0, "555"));
    CHECK(system.nextFocc(0, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 353);
    CHECK(!system.nextFocc(0, m) && system.mode(0) == AmpsMode::Silence);
    CHECK(failed.size() == 1 && !failed.empty() && failed[0] == modemcellular::Cause::NoChannel);
    system.satChanged(0, 0);
    CHECK(system.transactions().size() == 1 && system.transactions()[0].state == AmpsSystem::State::Call
        && system.mode(0) == AmpsMode::Audio && system.toneGateWanted(0));
}

// A voice channel designated is held from then on, not only when it is keyed: two calls before
// either designation goes out get two channels; a handoff does not take a channel designated
// to another phone
static void testVoiceChannelHeld()
{
    Network n;
    FoccMessage m;
    const auto second = [](uint8_t t, uint8_t order, uint8_t ordq, const std::string& dialled) {
        ReccMessage r = phone(t, order, ordq, dialled);
        r.min1 = ReccAssembler::min1Of(AmpsVariant::Amps, "2171111");
        return r;
    };

    n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
    n.system.receivedRecc(kCc, second(1, kOrderPage, 0, "556"));
    CHECK(n.calls.size() == 2);
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 356);
    CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 359
        && field(words::kAbbreviatedAddress, m.word1, "MIN1") == ReccAssembler::min1Of(AmpsVariant::Amps, "2171111"));
    CHECK(!n.system.nextFocc(kCc, m));
    n.system.satChanged(kVc, 0);
    n.system.satChanged(2, 0);
    CHECK(n.system.transactions().size() == 2 && n.clears == 0 && n.system.transactions()[0].state == AmpsSystem::State::Call
        && n.system.transactions()[1].state == AmpsSystem::State::Call);

    // the first phone's call on 356, the second's designation of 359 not out yet: no handoff to 359,
    // and no third call (no channel free)
    Network h;
    connect(h);
    h.system.receivedRecc(kCc, second(1, kOrderPage, 0, "556"));
    CHECK(h.system.handoff("2162177526", 0) == AmpsSystem::OrderResult::Invalid);
    modemcellular::Cause cause = modemcellular::Cause::Normal;
    CHECK(!h.system.startCall("2162170000", &cause) && cause == modemcellular::Cause::NoChannel);
    CHECK(h.system.nextFocc(kCc, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 359);
}

// A registration of a phone ends its transaction: the network is told. A call to it not answered
// yet fails (temporary failure), its call is cleared (in the conversation, or designated); the
// registration is confirmed
static void testRegistrationEndsTransaction()
{
    FoccMessage m;
    const ReccMessage registration = phone(1, kOrderRegistration, 0, "");

    // paged, waiting for the page response: the phone came on line, its call stays; the
    // registration is confirmed, it is paged again, and its page response gets the voice channel
    {
        Network n;
        Mt mt;
        mtHandlers(n, mt);
        CHECK(n.system.startCall("2162177526"));
        n.system.nextFocc(kCc, m);
        n.system.nextFocc(kCc, m);
        n.system.receivedRecc(kCc, registration);
        CHECK(mt.failed.empty() && n.clears == 0 && n.system.transactions().size() == 1);
        CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderRegistration);
        CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderPage);
        n.system.receivedRecc(kCc, phone(0, kOrderPage, 0, ""));
        CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressChannel, m.word2, "CHAN") == 356);
        CHECK(mt.failed.empty());
    }
    // the same while its page is on the air: confirmed after it, then paged again
    {
        Network n;
        Mt mt;
        mtHandlers(n, mt);
        CHECK(n.system.startCall("2162177526"));
        n.system.nextFocc(kCc, m);
        n.system.receivedRecc(kCc, registration);
        CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderRegistration);
        CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderPage);
        CHECK(mt.failed.empty());
    }
    // paged, and the phone powers down: the call fails
    {
        Network n;
        Mt mt;
        mtHandlers(n, mt);
        CHECK(n.system.startCall("2162177526"));
        n.system.nextFocc(kCc, m);
        n.system.nextFocc(kCc, m);
        ReccMessage powerDown = phone(1, kOrderRegistration, 3, "");
        powerDown.msgType = 1;
        n.system.receivedRecc(kCc, powerDown);
        CHECK(mt.failed.size() == 1 && !mt.failed.empty() && mt.failed[0] == modemcellular::Cause::TempFail && n.clears == 0);
    }
    // in the conversation: cleared, the voice channel off
    {
        Network n;
        Mt mt;
        mtHandlers(n, mt);
        connect(n);
        n.system.receivedRecc(kCc, registration);
        CHECK(n.clears == 1 && mt.failed.empty() && n.system.mode(kVc) == AmpsMode::Off);
    }
    // its call accepted, the designation not out yet: cleared
    {
        Network n;
        n.system.receivedRecc(kCc, phone(1, kOrderPage, 0, "555"));
        n.system.receivedRecc(kCc, registration);
        CHECK(n.clears == 1);
        CHECK(n.system.nextFocc(kCc, m) && field(words::kExtendedAddressOrder, m.word2, "ORDER") == kOrderRegistration);
    }
    // ringing (alerted, not answered): the call fails
    {
        Network n;
        Mt mt;
        mtHandlers(n, mt);
        uint64_t w = 0;
        n.system.startCall("2162177526");
        n.system.nextFocc(kCc, m);
        n.system.nextFocc(kCc, m);
        n.system.receivedRecc(kCc, phone(0, kOrderPage, 0, ""));
        n.system.nextFocc(kCc, m);
        n.system.nextFocc(kCc, m);
        n.system.satChanged(kVc, 0);
        n.system.nextFvc(kVc, w);
        n.system.nextFvc(kVc, w);
        n.system.signallingTone(kVc, true);
        n.system.receivedRecc(kCc, registration);
        CHECK(mt.alerting == 1 && mt.failed.size() == 1 && !mt.failed.empty() && mt.failed[0] == modemcellular::Cause::TempFail && n.clears == 0);
        CHECK(n.system.mode(kVc) == AmpsMode::Off);
    }
    // an order to the idle phone waiting: replaced, nobody to tell
    {
        Network n;
        Mt mt;
        mtHandlers(n, mt);
        CHECK(n.system.audit("2162177526") == AmpsSystem::OrderResult::Sent);
        n.system.receivedRecc(kCc, registration);
        CHECK(n.clears == 0 && mt.failed.empty());
    }
}

int main()
{
    testRegistrationEndsTransaction();
    testVoiceChannelHeld();
    testQueueBehindPage();
    testCombinedBehindPage();
    testCallToPhone();
    testCallerId();
    testNoPageResponse();
    testNoRing();
    testRegistration();
    testOrigination();
    testRefused();
    testSatBeforeAssignment();
    testForeignSat();
    testRegisteredByCall();
    testNoSat();
    testNetworkRelease();
    testSatFade();
    testFlashAndHeldTone();
    testOrders();
    testAudioTaps();
    testToneLength();
    testToneWindows();
    testToneGate();
    testFlashCalledAddress();
    testHandoff();
    testCombined();

    if (g_failures == 0) {
        std::printf("all system tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
