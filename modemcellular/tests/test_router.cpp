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

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "callrouter.h"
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

// Records everything the router tells it. Optionally calls back into the router.
struct FakeLeg : public MobileLeg
{
    std::string name;
    CallRouter* router = nullptr;
    std::vector<std::string> events;
    CallRef lastRef = 0;
    bool releaseBackFromRelease = false;

    explicit FakeLeg(const char* n) : name(n) {}

    void setup(CallRef callref, const std::string& callerId, NumberType type, const std::string& dialed) override
    {
        lastRef = callref;
        events.push_back("setup:" + callerId + ":" + dialed + ":" + (type == NumberType::Subscriber ? "sub" : "na"));
    }

    void proceeding(CallRef) override { events.push_back("proceeding"); }
    void alerting(CallRef) override { events.push_back("alerting"); }
    void answer(CallRef) override { events.push_back("answer"); }
    void callWaiting(CallRef, const std::string& callerId) override { events.push_back("waiting:" + callerId); }

    void release(CallRef callref, Cause cause) override
    {
        events.push_back(std::string("release:") + causeName(cause));

        if (releaseBackFromRelease && router) {
            router->release(callref, Cause::Normal);    // must be ignored
        }
    }

    static const char* causeName(Cause c)
    {
        switch (c) {
        case Cause::Normal: return "normal";
        case Cause::Busy: return "busy";
        case Cause::NoChannel: return "nochannel";
        case Cause::OutOfOrder: return "outoforder";
        case Cause::InvalidNumber: return "invalid";
        case Cause::TempFail: return "tempfail";
        }
        return "?";
    }

    std::string joined() const
    {
        std::string s;

        for (const auto& e : events) {
            s += (s.empty() ? "" : ",") + e;
        }

        return s;
    }
};

struct Fixture
{
    SampleClock clock{1000.0};
    TimerService timers{clock};
    CallRouter router;

    explicit Fixture(ToneSet toneSet = ToneSet::Denmark) : router(timers, toneSet) {}

    // Runs due timers; timers started while running wait for the next call.
    void run() { timers.run(); }
    void step(int64_t ms) { clock.advance(ms); timers.run(); }
};

static bool silent(const std::vector<float>& v)
{
    for (float x : v) {
        if (x != 0.0f) {
            return false;
        }
    }

    return true;
}

static float peak(const std::vector<float>& v)
{
    float p = 0.0f;

    for (float x : v) {
        p = std::fmax(p, std::fabs(x));
    }

    return p;
}

// Reads a block of audio for a mobile.
static std::vector<float> readAudio(CallRouter& router, CallRef ref, int count = 160)
{
    std::vector<float> out(count, 7.0f);
    router.audioToMobile(ref, out.data(), count);
    return out;
}

static void testUnregisteredNumberGoesToMusic()
{
    Fixture f;
    FakeLeg a("A");
    f.router.setFallback(CallRouter::Fallback::Music);

    CallRouter::SetupResult r = f.router.setup(a, "100", "999");
    CHECK(r.ok());
    CHECK(r.cause == Cause::Normal);
    CHECK(a.events.empty());            // nothing happens inside setup()

    f.run();
    CHECK(a.joined() == "proceeding");
    f.run();
    CHECK(a.joined() == "proceeding,answer");

    CHECK(peak(readAudio(f.router, r.callref)) > 0.0f);

    f.router.release(r.callref, Cause::Normal);
    CHECK(f.router.callCount() == 0);
    CHECK(a.joined() == "proceeding,answer");   // the releasing leg is not notified
}

static void testEchoFallbackReturnsAudio()
{
    Fixture f;
    FakeLeg a("A");
    f.router.setFallback(CallRouter::Fallback::Echo);

    CallRouter::SetupResult r = f.router.setup(a, "100", "999");
    f.run();
    f.run();
    CHECK(a.joined() == "proceeding,answer");

    // Default echo delay is one second.
    std::vector<float> in(160, 0.25f);
    f.router.audioFromMobile(r.callref, in.data(), 160);
    CHECK(silent(readAudio(f.router, r.callref)));

    for (int i = 0; i < 49; i++) {      // 50 blocks of 160 = 1 s
        f.router.audioFromMobile(r.callref, in.data(), 160);
        readAudio(f.router, r.callref);
    }

    f.router.audioFromMobile(r.callref, in.data(), 160);
    CHECK(readAudio(f.router, r.callref)[0] == 0.25f);
}

// A call to a fallback endpoint ends at its time limit, or when the endpoint finished.
struct OnceEndpoint : public AudioEndpoint
{
    int left;
    explicit OnceEndpoint(int samples) : left(samples) {}
    void fromMobile(const float*, int) override {}
    void toMobile(float* samples, int count) override
    {
        std::fill(samples, samples + count, 0.0f);
        left -= count;
    }
    bool finished() const override { return left <= 0; }
};

static void testCallLimitAndFinishedEndpoint()
{
    {
        Fixture f;
        FakeLeg a("A");
        f.router.setFallback(CallRouter::Fallback::Echo);
        f.router.setCallLimit(3.0);
        f.router.setup(a, "100", "999");
        f.step(0);
        f.step(0);
        CHECK(a.joined() == "proceeding,answer");
        f.step(2800);
        CHECK(a.joined() == "proceeding,answer");
        f.step(400);
        CHECK(a.joined() == "proceeding,answer,release:normal");
        CHECK(f.router.callCount() == 0);
    }
    {
        // a call between two mobiles: both ends released at the limit
        Fixture f;
        FakeLeg a("A");
        FakeLeg b("B");
        f.router.registerSubscriber("100", a);
        f.router.registerSubscriber("200", b);
        f.router.setCallLimit(3.0);
        f.router.setup(a, "100", "200");
        f.run();
        f.router.alerting(b.lastRef);
        f.router.answer(b.lastRef);
        f.step(2800);
        CHECK(a.joined() == "proceeding,alerting,answer");
        f.step(400);
        CHECK(a.joined() == "proceeding,alerting,answer,release:normal");
        CHECK(b.events.back() == "release:normal");
        CHECK(f.router.callCount() == 0);
    }
    {
        // no limit: the call stays
        Fixture f;
        FakeLeg a("A");
        f.router.setFallback(CallRouter::Fallback::Echo);
        f.router.setup(a, "100", "999");
        f.step(0);
        f.step(60000);
        CHECK(a.joined() == "proceeding,answer");
    }
    {
        // the endpoint played once: 1 s of audio pulled, the call ends
        Fixture f;
        FakeLeg a("A");
        f.router.setFallbackFactory([] { return std::unique_ptr<AudioEndpoint>(new OnceEndpoint(8000)); });
        CallRouter::SetupResult r = f.router.setup(a, "100", "999");
        f.step(0);
        f.step(0);
        for (int i = 0; i < 49; i++) {
            readAudio(f.router, r.callref);
        }
        f.step(200);
        CHECK(a.joined() == "proceeding,answer");
        readAudio(f.router, r.callref);
        f.step(200);
        CHECK(a.joined() == "proceeding,answer,release:normal");
    }
}

static void testAnswerDelayOfEndpoint()
{
    Fixture f;
    FakeLeg a("A");
    f.router.setAnswerDelay(2.0);

    f.router.setup(a, "100", "999");
    f.step(0);
    CHECK(a.joined() == "proceeding");
    f.step(1999);
    CHECK(a.joined() == "proceeding");
    f.step(1);
    CHECK(a.joined() == "proceeding,answer");
}

static void testAudioBeforeAnswerIsDropped()
{
    Fixture f;
    FakeLeg a("A");
    CallRouter::SetupResult r = f.router.setup(a, "100", "999");

    std::vector<float> loud(160, 1.0f);
    CHECK(silent(readAudio(f.router, r.callref)));
    f.router.audioFromMobile(r.callref, loud.data(), 160);  // ignored, must not crash
}

// A mobile that does not listen for a while does not stay behind for the rest of the call: above
// 200 ms the queue is cut down to the newest 60 ms (480 samples). Both directions.
static void testAudioQueueIsBounded()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    const CallRef refA = f.router.setup(a, "100", "200").callref;
    const CallRef refB = b.lastRef;
    f.run();
    f.router.alerting(refB);
    f.router.answer(refB);
    readAudio(f.router, refA, 800);
    readAudio(f.router, refB, 800);

    for (int direction = 0; direction < 2; direction++)
    {
        const CallRef from = direction ? refB : refA;
        const CallRef to = direction ? refA : refB;

        // 0.5 s in blocks of 160 samples, numbered; nobody reads
        for (int block = 0; block < 25; block++)
        {
            std::vector<float> samples(160);

            for (int i = 0; i < 160; i++) {
                samples[i] = static_cast<float>(block * 160 + i + 1);
            }
            f.router.audioFromMobile(from, samples.data(), 160);
        }

        // what is left are the newest samples, at most 200 ms, at least 60 ms
        std::vector<float> got = readAudio(f.router, to, 4000);
        size_t first = 0;

        while (first < got.size() && got[first] == 0.0f) {
            first++;
        }
        std::vector<float> heard(got.begin() + static_cast<long>(first), got.end());
        while (!heard.empty() && heard.back() == 0.0f) {
            heard.pop_back();
        }

        CHECK(!heard.empty());
        CHECK(heard.size() >= 480 && heard.size() <= 1600);
        CHECK(heard.back() == 4000.0f);                         // 25 * 160, the newest sample
        for (size_t i = 1; i < heard.size(); i++) {
            CHECK(heard[i] == heard[i - 1] + 1.0f);             // one piece, in order
        }
    }
}

static void testRegisteredNumberRoutesToMobileWithRingback()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    CHECK(f.router.registerSubscriber("100", a));
    CHECK(f.router.registerSubscriber("200", b));
    CHECK(f.router.isRegistered("200"));

    CallRouter::SetupResult r = f.router.setup(a, "100", "200");
    CHECK(r.ok());
    CHECK(b.joined() == "setup:100:200:sub");
    const CallRef refA = r.callref;
    const CallRef refB = b.lastRef;
    CHECK(refB != 0);
    CHECK(refB != refA);

    f.run();
    CHECK(a.joined() == "proceeding");
    CHECK(silent(readAudio(f.router, refA)));       // no tone before the far end rings

    f.router.alerting(refB);
    CHECK(a.joined() == "proceeding,alerting");

    // The caller hears ringback, the called mobile hears nothing.
    const std::vector<float> ring = readAudio(f.router, refA, 800);
    CHECK(peak(ring) > 0.2f);
    CHECK(silent(readAudio(f.router, refB)));

    // Audio from the caller is dropped while the tone plays.
    std::vector<float> aSends(160, 0.5f);
    f.router.audioFromMobile(refA, aSends.data(), 160);

    f.router.answer(refB);
    CHECK(a.joined() == "proceeding,alerting,answer");
    CHECK(silent(readAudio(f.router, refA)));       // tone stopped, nothing was queued
    CHECK(silent(readAudio(f.router, refB)));

    // Audio crosses in both directions.
    std::vector<float> bSends(160);
    std::vector<float> aSends2(160);

    for (int i = 0; i < 160; i++) {
        aSends2[i] = static_cast<float>(i + 1);
        bSends[i] = static_cast<float>(-(i + 1));
    }

    f.router.audioFromMobile(refA, aSends2.data(), 160);
    f.router.audioFromMobile(refB, bSends.data(), 160);
    CHECK(readAudio(f.router, refB) == aSends2);
    CHECK(readAudio(f.router, refA) == bSends);
    CHECK(silent(readAudio(f.router, refB)));       // nothing queued any more

    // The caller hangs up: the called mobile is released, the caller is not told.
    f.router.release(refA, Cause::Normal);
    CHECK(b.joined() == "setup:100:200:sub,release:normal");
    CHECK(a.joined() == "proceeding,alerting,answer");
    CHECK(f.router.callCount() == 0);

    // Both numbers are free again.
    f.router.registerSubscriber("100", a);
    CHECK(f.router.setup(b, "200", "100").ok());
    CHECK(b.joined() == "setup:100:200:sub,release:normal");
    CHECK(a.joined().find("setup:200:100:sub") != std::string::npos);
}

static void testCallerHangsUpWhileRinging()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    CallRouter::SetupResult r = f.router.setup(a, "100", "200");
    f.run();
    f.router.alerting(b.lastRef);
    f.router.release(r.callref, Cause::Normal);
    CHECK(b.joined() == "setup:100:200:sub,release:normal");
    CHECK(f.router.callCount() == 0);
    CHECK(silent(readAudio(f.router, r.callref)));  // unknown call: silence
}

static void testCalledMobileCannotBeReachedGivesCongestionTone()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);
    f.router.setToneTimeout(2.0);

    CallRouter::SetupResult r = f.router.setup(a, "100", "200");
    f.run();
    f.router.release(b.lastRef, Cause::NoChannel);      // paging got no answer

    CHECK(a.joined() == "proceeding");
    const std::vector<float> tone = readAudio(f.router, r.callref, 2000);     // 0.25 s
    CHECK(peak(tone) > 0.2f);
    // Denmark congestion cadence: 0.25 s on, 0.25 s off
    const std::vector<float> gap = readAudio(f.router, r.callref, 2000);
    CHECK(silent(gap));

    f.step(1999);
    CHECK(a.joined() == "proceeding");
    f.step(1);
    CHECK(a.joined() == "proceeding,release:nochannel");
    CHECK(f.router.callCount() == 0);
    CHECK(b.joined() == "setup:100:200:sub");           // the called mobile is not told again
}

static void testCallerHangsUpDuringTone()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    CallRouter::SetupResult r = f.router.setup(a, "100", "200");
    f.run();
    f.router.release(b.lastRef, Cause::Busy);
    CHECK(f.router.callCount() == 1);

    f.router.release(r.callref, Cause::Normal);
    CHECK(f.router.callCount() == 0);
    CHECK(a.joined() == "proceeding");
    CHECK(b.joined() == "setup:100:200:sub");

    f.step(60000);                                      // the tone timer died with the call
    CHECK(a.joined() == "proceeding");
}

static void testCalledMobileReleasesWithNormalCauseHasNoTone()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    f.router.setup(a, "100", "200");
    f.run();
    f.router.release(b.lastRef, Cause::Normal);
    CHECK(a.joined() == "proceeding,release:normal");
    CHECK(f.router.callCount() == 0);
}

static void testCalledMobileHangsUpWhenConnected()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    CallRouter::SetupResult r = f.router.setup(a, "100", "200");
    f.run();
    f.router.alerting(b.lastRef);
    f.router.answer(b.lastRef);
    f.router.release(b.lastRef, Cause::Busy);           // cause is passed on, no tone
    CHECK(a.joined() == "proceeding,alerting,answer,release:busy");
    CHECK(f.router.callCount() == 0);
    CHECK(silent(readAudio(f.router, r.callref)));
}

static void testFarEndEventsBeforeProceedingAreOrdered()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    f.router.setup(a, "100", "200");
    f.router.alerting(b.lastRef);
    f.router.answer(b.lastRef);
    CHECK(a.events.empty());                            // the caller has not been told "proceeding" yet

    f.run();
    CHECK(a.joined() == "proceeding,alerting,answer");

    // Ringing, then busy before "proceeding": busy tone replaces ringback.
    FakeLeg c("C");
    FakeLeg d("D");
    f.router.registerSubscriber("300", c);
    f.router.registerSubscriber("400", d);
    CallRouter::SetupResult r = f.router.setup(c, "300", "400");
    f.router.alerting(d.lastRef);
    f.router.release(d.lastRef, Cause::Busy);
    f.run();
    CHECK(c.joined() == "proceeding,alerting");

    // Denmark busy cadence: 0.25 s on, 0.25 s off
    CHECK(peak(readAudio(f.router, r.callref, 2000)) > 0.2f);
    CHECK(silent(readAudio(f.router, r.callref, 2000)));
}

static void testBusyCalleeGivesBusyTone()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    FakeLeg c("C");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);
    f.router.registerSubscriber("300", c);
    f.router.setToneTimeout(5.0);

    CHECK(f.router.setup(a, "100", "200").ok());

    CallRouter::SetupResult busy = f.router.setup(c, "300", "200");
    CHECK(busy.ok());                                   // accepted: the caller hears the tone
    CHECK(f.router.callCount() == 2);
    CHECK(c.events.empty());

    f.run();
    CHECK(c.joined() == "proceeding");
    CHECK(b.joined() == "setup:100:200:sub");           // the busy mobile is not disturbed

    CHECK(peak(readAudio(f.router, busy.callref, 2000)) > 0.2f);
    CHECK(silent(readAudio(f.router, busy.callref, 2000)));

    f.step(5000);
    CHECK(c.joined() == "proceeding,release:busy");
    CHECK(f.router.callCount() == 1);
}

static void testCallToBusyCallerNumberAndSelfCall()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    FakeLeg c("C");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);
    f.router.registerSubscriber("300", c);

    CHECK(f.router.setup(a, "100", "200").ok());

    // 100 is in a call as the caller, so it is busy for others too.
    CallRouter::SetupResult toCaller = f.router.setup(c, "300", "100");
    CHECK(toCaller.ok());
    f.run();
    CHECK(c.joined() == "proceeding");
    CHECK(peak(readAudio(f.router, toCaller.callref, 2000)) > 0.2f);

    // A mobile calling its own number hears busy.
    CallRouter::SetupResult self = f.router.setup(c, "300", "300");
    CHECK(self.ok());
    f.run();
    CHECK(c.joined() == "proceeding,proceeding");
    CHECK(peak(readAudio(f.router, self.callref, 2000)) > 0.2f);
    CHECK(b.joined() == "setup:100:200:sub");
}

// The first samples of a tone of a region.
static std::vector<float> toneOf(ToneSet toneSet, Tone tone, int count = 1600)
{
    ToneGenerator reference(toneSet);
    reference.setTone(tone);
    std::vector<float> expected(count);
    reference.generate(expected.data(), count);
    return expected;
}

// The base station of a standard plays the tones of its region: the router created with a
// tone set gives that set to the caller for ringback, busy and congestion.
static void testToneSetOfTheBaseStation()
{
    std::vector<std::vector<float>> heardBusy;

    for (ToneSet set : {ToneSet::American, ToneSet::Denmark, ToneSet::Uk, ToneSet::Japan})
    {
        Fixture f(set);
        FakeLeg a("A");
        FakeLeg b("B");
        f.router.registerSubscriber("100", a);
        f.router.registerSubscriber("200", b);

        // Ringback while the called mobile rings
        CallRouter::SetupResult r = f.router.setup(a, "100", "200");
        f.run();
        f.router.alerting(b.lastRef);
        CHECK(readAudio(f.router, r.callref, 1600) == toneOf(set, Tone::Ringback));

        // Busy tone when it turns out to be busy
        f.router.release(b.lastRef, Cause::Busy);
        // one second: the busy tones of UK and Japan only differ after 0.375 s
        heardBusy.push_back(readAudio(f.router, r.callref, 8000));
        CHECK(heardBusy.back() == toneOf(set, Tone::Busy, 8000));
        f.router.release(r.callref, Cause::Normal);

        // Congestion tone when the called mobile cannot be reached
        FakeLeg c("C");
        FakeLeg d("D");
        f.router.registerSubscriber("300", c);
        f.router.registerSubscriber("400", d);
        CallRouter::SetupResult r2 = f.router.setup(c, "300", "400");
        f.run();
        f.router.release(d.lastRef, Cause::NoChannel);
        CHECK(readAudio(f.router, r2.callref, 1600) == toneOf(set, Tone::Congestion));
    }

    for (size_t i = 0; i < heardBusy.size(); i++) {
        for (size_t j = i + 1; j < heardBusy.size(); j++) {
            CHECK(heardBusy[i] != heardBusy[j]);
        }
    }
}

static void testInvalidAndRefused()
{
    Fixture f;
    FakeLeg a("A");

    CallRouter::SetupResult r = f.router.setup(a, "100", "");
    CHECK(!r.ok());
    CHECK(r.cause == Cause::InvalidNumber);

    f.router.setFallbackFactory([] { return std::unique_ptr<AudioEndpoint>(); });
    r = f.router.setup(a, "100", "999");
    CHECK(!r.ok());
    CHECK(r.cause == Cause::NoChannel);
    CHECK(f.router.callCount() == 0);
}

static void testCustomFallbackFactory()
{
    Fixture f;
    FakeLeg a("A");
    int made = 0;

    f.router.setFallbackFactory([&made] {
        made++;
        return std::unique_ptr<AudioEndpoint>(new EchoEndpoint(0.0));
    });

    CallRouter::SetupResult r = f.router.setup(a, "100", "999");
    CHECK(r.ok());
    CHECK(made == 1);
    f.run();
    f.run();

    std::vector<float> in(10, 0.5f);
    f.router.audioFromMobile(r.callref, in.data(), 10);
    CHECK(readAudio(f.router, r.callref, 10)[0] == 0.5f);

    f.router.setFallback(CallRouter::Fallback::Music);  // drops the factory
    f.router.setup(a, "100", "998");
    CHECK(made == 1);
}

static void testRegistrationMoveAndUnregister()
{
    Fixture f;
    FakeLeg oldLeg("old");
    FakeLeg newLeg("new");
    FakeLeg caller("caller");

    f.router.registerSubscriber("200", oldLeg);
    f.router.registerSubscriber("200", newLeg);     // handset moved to another channel

    CHECK(!f.router.unregisterSubscriber("200", oldLeg));   // stale: must not remove the new entry
    CHECK(f.router.isRegistered("200"));

    CHECK(f.router.setup(caller, "100", "200").ok());
    CHECK(newLeg.joined() == "setup:100:200:sub");
    CHECK(oldLeg.events.empty());
    f.router.release(newLeg.lastRef, Cause::Normal);
    f.run();

    CHECK(f.router.unregisterSubscriber("200", newLeg));
    CHECK(!f.router.isRegistered("200"));

    // Not registered any more: the call ends on the fallback endpoint.
    CallRouter::SetupResult r = f.router.setup(caller, "100", "200");
    CHECK(r.ok());
    CHECK(newLeg.joined() == "setup:100:200:sub");
    CHECK(!f.router.registerSubscriber("", newLeg));
}

static void testDetachEndsCallsAndUnregisters()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    FakeLeg c("C");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);
    f.router.registerSubscriber("201", b);
    f.router.setToneTimeout(1.0);

    CHECK(f.router.setup(a, "100", "200").ok());
    CHECK(f.router.setup(c, "300", "999").ok());   // endpoint call of another leg

    const std::vector<std::string> removed = f.router.detach(b);
    CHECK(removed.size() == 2);
    CHECK(!f.router.isRegistered("200"));
    CHECK(!f.router.isRegistered("201"));
    CHECK(f.router.isRegistered("100"));
    CHECK(b.joined() == "setup:100:200:sub");      // the detached leg is not notified

    f.run();                                        // the caller hears congestion tone first
    CHECK(a.joined() == "proceeding");
    CHECK(f.router.callCount() == 2);
    f.step(1000);
    CHECK(a.joined() == "proceeding,release:outoforder");
    CHECK(f.router.callCount() == 1);

    CHECK(c.joined() == "proceeding,answer");
    f.router.detach(c);                             // endpoint call of c ends silently
    CHECK(f.router.callCount() == 0);
    f.step(5000);
    CHECK(c.joined() == "proceeding,answer");
}

static void testDetachOfCalledMobileInConnectedCallReleasesCaller()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    f.router.setup(a, "100", "200");
    f.run();
    f.router.answer(b.lastRef);
    f.router.detach(b);
    CHECK(a.joined() == "proceeding,answer,release:outoforder");
    CHECK(f.router.callCount() == 0);

    // Detaching the calling mobile releases the called mobile.
    FakeLeg c("C");
    FakeLeg d("D");
    f.router.registerSubscriber("300", c);
    f.router.registerSubscriber("400", d);
    f.router.setup(c, "300", "400");
    f.router.detach(c);
    CHECK(d.joined() == "setup:300:400:sub,release:outoforder");
    CHECK(f.router.callCount() == 0);
}

static void testReleaseCallbackMayCallBack()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    a.router = &f.router;
    a.releaseBackFromRelease = true;
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    f.router.setup(a, "100", "200");
    f.run();
    f.router.answer(b.lastRef);
    f.router.release(b.lastRef, Cause::Normal);
    CHECK(a.joined() == "proceeding,answer,release:normal");
    CHECK(f.router.callCount() == 0);

    f.router.release(12345, Cause::Normal);         // unknown reference
    f.router.alerting(12345);
    f.router.answer(12345);
    CHECK(f.router.callCount() == 0);
}

static void testReleaseDuringProceedingCallback()
{
    // The origin leg releases the call from inside "proceeding" (timer callback context).
    struct ReleasingLeg : public FakeLeg
    {
        using FakeLeg::FakeLeg;
        CallRef ref = 0;
        void proceeding(CallRef callref) override
        {
            FakeLeg::proceeding(callref);
            router->release(callref, Cause::Normal);
        }
    };

    Fixture f;
    ReleasingLeg a("A");
    a.router = &f.router;

    f.router.setup(a, "100", "999");
    f.run();
    CHECK(a.joined() == "proceeding");
    CHECK(f.router.callCount() == 0);
    f.step(5000);
    CHECK(a.joined() == "proceeding");      // the answer timer died with the call
}

static void testNotificationHandlerQueuesInsteadOfDelivering()
{
    Fixture f;
    FakeLeg a("A");
    FakeLeg b("B");
    std::vector<CallRouter::Notification> queue;
    f.router.setNotificationHandler([&queue](CallRouter::Notification&& n) { queue.push_back(std::move(n)); });
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);

    f.router.setup(a, "100", "200");
    f.run();
    CHECK(a.events.empty());
    CHECK(b.events.empty());
    CHECK(queue.size() == 2);

    for (const auto& n : queue) {
        CallRouter::deliver(n);
    }

    CHECK(b.joined() == "setup:100:200:sub");
    CHECK(a.joined() == "proceeding");
}

// A leg of the outside (SIP): it is told at once why its call failed, and its numbers are not
// busy while in a call (each call its own).
struct OutsideLeg : public FakeLeg
{
    explicit OutsideLeg(const char* n) : FakeLeg(n) {}
    void failed(CallRef, Cause cause) override { events.push_back(std::string("failed:") + causeName(cause)); }
    bool numberBusyInCall() const override { return false; }
};

static void testOutsideLeg()
{
    // a call from the outside to a busy phone: "failed: busy" right after proceeding, the tone
    // still plays (until the leg releases the call, or the tone times out)
    {
        Fixture f;
        FakeLeg a("A"), b("B");
        OutsideLeg sip("SIP");
        f.router.registerSubscriber("100", a);
        f.router.registerSubscriber("200", b);
        f.router.setToneTimeout(5.0);
        CHECK(f.router.setup(a, "100", "200").ok());
        const CallRouter::SetupResult r = f.router.setup(sip, "0441234", "200");
        CHECK(r.ok());
        f.run();
        CHECK(sip.joined() == "proceeding,failed:busy");
        CHECK(peak(readAudio(f.router, r.callref, 2000)) > 0.2f);
        f.router.release(r.callref, Cause::Normal);
        CHECK(f.router.callCount() == 1);
        // a phone is not told (it hears the tone)
        CHECK(a.joined().find("failed") == std::string::npos);
    }
    // a refused number: "failed" with the refusal's cause
    {
        Fixture f;
        OutsideLeg sip("SIP");
        const CallRouter::SetupResult r = f.router.setup(sip, "0441234", "999", nullptr, nullptr, Cause::InvalidNumber);
        CHECK(r.ok());
        f.run();
        CHECK(sip.joined() == "proceeding,failed:invalid");
    }
    // two phones call the same outside number on the leg: both calls go out, none busy; and the
    // caller from the outside with a phone's number does not make that phone busy
    {
        Fixture f;
        FakeLeg a("A"), b("B"), c("C");
        OutsideLeg sip("SIP");
        f.router.registerSubscriber("100", a);
        f.router.registerSubscriber("200", b);
        f.router.registerSubscriber("300", c);
        CHECK(f.router.setup(a, "100", "0441234", &sip).ok());
        CHECK(f.router.setup(b, "200", "0441234", &sip).ok());
        f.run();
        CHECK(sip.joined() == "setup:100:0441234:sub,setup:200:0441234:sub");
        CHECK(a.joined() == "proceeding" && b.joined() == "proceeding");
        OutsideLeg sip2("SIP2");
        CHECK(f.router.setup(sip2, "300", "300").ok());     // "300" calling from the outside to phone 300
        f.run();
        CHECK(c.events.size() == 1 && c.events[0] == "setup:300:300:sub");
    }
}

// The amplitude of a frequency in a block (8 kHz).
static double toneLevel(const std::vector<float>& v, double hz)
{
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < v.size(); i++)
    {
        re += v[i] * std::cos(2.0 * M_PI * hz * i / kAudioSampleRate);
        im += v[i] * std::sin(2.0 * M_PI * hz * i / kAudioSampleRate);
    }
    return v.empty() ? 0.0 : 2.0 * std::sqrt(re * re + im * im) / v.size();
}

// A connected call B -> A; C calls A: it waits (C rings back, A hears the call waiting tone over its
// call and its leg is told); a fourth call is busy. A swaps: C is answered, A talks with C, B is held
// (hears nothing); swaps back and forth. A hangs up talking with C: C is released, A is called again
// for B (after its link clears), answers, and talks with B again without B being told.
static void testCallWaiting()
{
    Fixture f;
    f.router.setCallWaiting(true, 30.0);
    FakeLeg a("A"), b("B"), c("C"), d("D");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);
    f.router.registerSubscriber("300", c);
    f.router.registerSubscriber("400", d);

    const CallRouter::SetupResult rb = f.router.setup(b, "200", "100");
    f.run();
    const CallRef ra = a.lastRef;
    f.router.alerting(ra);
    f.router.answer(ra);
    f.run();
    CHECK(b.joined() == "proceeding,alerting,answer");

    const CallRouter::SetupResult rc = f.router.setup(c, "300", "100");
    f.run();
    CHECK(rc.ok() && c.joined() == "proceeding,alerting");
    CHECK(a.events.back() == "waiting:300");
    // the call waiting tone (Denmark: 425 Hz, 0.2 s on first) over A's call
    CHECK(toneLevel(readAudio(f.router, ra, 800), 425.0) > 0.1);
    // a fourth call: busy
    const CallRouter::SetupResult rd = f.router.setup(d, "400", "100");
    f.run();
    CHECK(rd.ok() && toneLevel(readAudio(f.router, rd.callref, 800), 425.0) > 0.1 && !silent(readAudio(f.router, rd.callref)));

    // swap: C is answered; A talks with C, B hears nothing
    CHECK(f.router.waitingAction("100", CallRouter::WaitingAction::Swap));
    f.run();
    CHECK(c.events.back() == "answer");
    std::vector<float> word(160, 0.3f);
    f.router.audioFromMobile(ra, word.data(), 160);
    CHECK(peak(readAudio(f.router, rc.callref)) > 0.29f);
    CHECK(silent(readAudio(f.router, rb.callref)));
    f.router.audioFromMobile(rc.callref, word.data(), 160);
    CHECK(peak(readAudio(f.router, ra)) > 0.29f);
    // no call waiting tone once taken
    CHECK(toneLevel(readAudio(f.router, ra, 800), 425.0) < 0.01);

    // swap back: A talks with B
    CHECK(f.router.waitingAction("100", CallRouter::WaitingAction::Swap));
    f.router.audioFromMobile(ra, word.data(), 160);
    CHECK(peak(readAudio(f.router, rb.callref)) > 0.29f);
    CHECK(silent(readAudio(f.router, rc.callref)));
    // and to C again
    CHECK(f.router.waitingAction("100", CallRouter::WaitingAction::Swap));

    // A hangs up talking with C: C is released; A is called again for B after 3 s
    const size_t eventsA = a.events.size();
    f.router.release(ra, Cause::Normal);
    f.run();
    CHECK(c.events.back() == "release:normal");
    CHECK(a.events.size() == eventsA);
    f.step(3100);
    CHECK(a.events.size() == eventsA + 1 && a.events.back() == "setup:200:100:sub");
    const CallRef again = a.lastRef;
    CHECK(again != ra);
    const size_t eventsB = b.events.size();
    f.router.alerting(again);
    f.router.answer(again);
    f.run();
    CHECK(b.events.size() == eventsB);          // B is not told anything: it was held
    f.router.audioFromMobile(again, word.data(), 160);
    CHECK(peak(readAudio(f.router, rb.callref)) > 0.29f);
    // B hangs up: A is released
    f.router.release(rb.callref, Cause::Normal);
    f.run();
    CHECK(a.events.back() == "release:normal");
    CHECK(f.router.callCount() == 1);           // D's busy tone still plays
    std::printf("call waiting: A %s; B %s; C %s\n", a.joined().c_str(), b.joined().c_str(), c.joined().c_str());
}

// The same with the called leg named by the caller (a dialplan rule "a phone, to the phone"): the
// call waits, it is not busy.
static void testCallWaitingNamedLeg()
{
    Fixture f;
    f.router.setCallWaiting(true, 30.0);
    FakeLeg a("A"), b("B"), c("C");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);
    f.router.registerSubscriber("300", c);

    f.router.setup(b, "200", "100", &a);
    f.run();
    const CallRef ra = a.lastRef;
    f.router.alerting(ra);
    f.router.answer(ra);
    f.run();
    CHECK(b.joined() == "proceeding,alerting,answer");

    const CallRouter::SetupResult rc = f.router.setup(c, "300", "100", &a);
    f.run();
    CHECK(rc.ok() && c.joined() == "proceeding,alerting");
    CHECK(a.events.back() == "waiting:300");
    CHECK(toneLevel(readAudio(f.router, ra, 800), 425.0) > 0.1);
}

// The other actions: end the current call and take the waiting one; refuse it (busy); nobody takes it
// (released after the timeout, the tone stops); the phone hangs up with one waiting: it rings for it.
static void testCallWaitingActions()
{
    Fixture f;
    f.router.setCallWaiting(true, 30.0);
    FakeLeg a("A"), b("B"), c("C");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("200", b);
    f.router.registerSubscriber("300", c);
    auto connect = [&]() {
        const CallRouter::SetupResult r = f.router.setup(b, "200", "100");
        f.run();
        f.router.alerting(a.lastRef);
        f.router.answer(a.lastRef);
        f.run();
        return r;
    };

    // end and take: B is released, C answered on A's link
    CallRouter::SetupResult rb = connect();
    CallRef ra = a.lastRef;
    CallRouter::SetupResult rc = f.router.setup(c, "300", "100");
    f.run();
    CHECK(f.router.waitingAction("100", CallRouter::WaitingAction::ReleaseAndTake));
    f.run();
    CHECK(b.events.back() == "release:normal" && c.events.back() == "answer");
    std::vector<float> word(160, 0.3f);
    f.router.audioFromMobile(ra, word.data(), 160);
    CHECK(peak(readAudio(f.router, rc.callref)) > 0.29f);
    CHECK(!f.router.waitingAction("100", CallRouter::WaitingAction::Swap));     // nothing waits now
    f.router.release(ra, Cause::Normal);
    f.run();
    CHECK(c.events.back() == "release:normal" && f.router.callCount() == 0);

    // refuse: C hears busy, A keeps B
    rb = connect();
    ra = a.lastRef;
    rc = f.router.setup(c, "300", "100");
    f.run();
    CHECK(f.router.waitingAction("100", CallRouter::WaitingAction::Refuse));
    f.run();
    CHECK(toneLevel(readAudio(f.router, rc.callref, 800), 425.0) > 0.1);
    CHECK(toneLevel(readAudio(f.router, ra, 800), 425.0) < 0.01);
    f.router.release(rc.callref, Cause::Normal);
    f.run();

    // nobody takes it: after 30 s C hears the congestion tone, A's tone stops
    rc = f.router.setup(c, "300", "100");
    f.run();
    f.step(30100);
    CHECK(!f.router.waitingAction("100", CallRouter::WaitingAction::Swap));
    CHECK(toneLevel(readAudio(f.router, ra, 800), 425.0) < 0.01);
    CHECK(toneLevel(readAudio(f.router, rc.callref, 800), 425.0) > 0.1);
    f.router.release(rc.callref, Cause::Normal);
    f.run();

    // A hangs up with C waiting: B is released, A rings for C; its answer answers C
    rc = f.router.setup(c, "300", "100");
    f.run();
    const size_t eventsC = c.events.size();
    f.router.release(ra, Cause::Normal);
    f.run();
    CHECK(b.events.back() == "release:normal");
    f.step(3100);
    CHECK(a.events.back() == "setup:300:100:sub");
    f.router.answer(a.lastRef);
    f.run();
    CHECK(c.events.size() == eventsC + 1 && c.events.back() == "answer");
    f.router.release(a.lastRef, Cause::Normal);
    f.run();
    CHECK(f.router.callCount() == 0);
    (void) rb;
}

// A call held and called back keeps the time left of its limit: limit 20 s, the call to the echo
// talks 8 s, is held for a waiting call, the phone hangs up and is called back for it; the call ends
// at 20 s from its answer, not 20 s after the recall.
static void testCallLimitOverRecall()
{
    Fixture f;
    f.router.setCallWaiting(true, 30.0);
    f.router.setFallback(CallRouter::Fallback::Echo);
    f.router.setCallLimit(20.0);
    FakeLeg a("A"), c("C");
    f.router.registerSubscriber("100", a);
    f.router.registerSubscriber("300", c);
    const CallRef ra = f.router.setup(a, "100", "999").callref;
    f.step(0);
    f.step(0);
    CHECK(a.joined() == "proceeding,answer");
    f.step(8000);
    f.router.setup(c, "300", "100");
    f.run();
    CHECK(f.router.waitingAction("100", CallRouter::WaitingAction::Swap));     // the echo held, C taken
    f.run();
    f.router.release(ra, Cause::Normal);                                        // C ends, the echo calls A back
    f.run();
    f.step(3100);
    CHECK(a.events.back().rfind("setup:", 0) == 0);
    f.router.answer(a.lastRef);
    f.run();
    const size_t events = a.events.size();
    f.step(8000);           // 19.1 s since the answer of the echo call: still up
    CHECK(a.events.size() == events);
    f.step(1500);           // 20.6 s: ended by the limit (the old code went on to 31 s)
    CHECK(a.events.size() > events && a.events.back() == "release:normal");
}

int main()
{
    testCallLimitOverRecall();
    testCallWaiting();
    testCallWaitingNamedLeg();
    testCallWaitingActions();
    testOutsideLeg();
    testUnregisteredNumberGoesToMusic();
    testEchoFallbackReturnsAudio();
    testCallLimitAndFinishedEndpoint();
    testAnswerDelayOfEndpoint();
    testAudioBeforeAnswerIsDropped();
    testRegisteredNumberRoutesToMobileWithRingback();
    testAudioQueueIsBounded();
    testCallerHangsUpWhileRinging();
    testCalledMobileCannotBeReachedGivesCongestionTone();
    testCallerHangsUpDuringTone();
    testCalledMobileReleasesWithNormalCauseHasNoTone();
    testCalledMobileHangsUpWhenConnected();
    testFarEndEventsBeforeProceedingAreOrdered();
    testBusyCalleeGivesBusyTone();
    testCallToBusyCallerNumberAndSelfCall();
    testToneSetOfTheBaseStation();
    testInvalidAndRefused();
    testCustomFallbackFactory();
    testRegistrationMoveAndUnregister();
    testDetachEndsCallsAndUnregisters();
    testDetachOfCalledMobileInConnectedCallReleasesCaller();
    testReleaseCallbackMayCallBack();
    testReleaseDuringProceedingCallback();
    testNotificationHandlerQueuesInsteadOfDelivering();

    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }

    std::printf("all router tests passed\n");
    return 0;
}
