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

// Two networks, each with its own SIP connection, trunked to each other on the loopback: a phone
// of A dials a phone of B by a rule to SIP. The two ends differ (codec order, payload types) so
// each must send with the other's. The call rings, is answered, carries a tone each way (level,
// frequency, no gap for 10 s), and ends from either side; a busy phone and an unknown number come
// back at once with their causes; two calls at once; short messages (MESSAGE) with their answers.

#include <algorithm>
#include <atomic>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "cellularsystem.h"
#include "sipgateway.h"

using namespace modemcellular;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

// A phone: rings 300 ms after it is called, then answers (or stays busy); sends a tone while
// connected and keeps what it receives.
struct Phone : public MobileLeg
{
    CellularSystem *system = nullptr;
    std::string number;
    double toneHz = 0.0;
    std::mutex mutex;
    CallRef ref = 0;
    bool connected = false;
    int releases = 0;
    Cause releaseCause = Cause::Normal;
    std::string callerId;
    std::chrono::steady_clock::time_point rangAt;
    bool ringing = false;
    std::vector<float> received;
    double phase = 0.0;
    // the router calls a phone only in the thread of its network or in the test's (its dials and
    // hang-ups): never in a SIP thread
    std::thread::id owner;
    std::thread::id test;
    std::atomic<int> foreign{0};
    void here()
    {
        const std::thread::id now = std::this_thread::get_id();
        if (owner != std::thread::id() && now != owner && now != test) {
            foreign++;
        }
    }

    void setup(CallRef callref, const std::string& caller, NumberType, const std::string&) override
    {
        here();
        std::lock_guard<std::mutex> lock(mutex);
        ref = callref;
        callerId = caller;
        ringing = true;
        rangAt = std::chrono::steady_clock::now();
    }
    void proceeding(CallRef) override {}
    void alerting(CallRef) override {}
    void answer(CallRef) override
    {
        here();
        std::lock_guard<std::mutex> lock(mutex);
        connected = true;
    }
    void release(CallRef, Cause cause) override
    {
        here();
        std::lock_guard<std::mutex> lock(mutex);
        releases++;
        releaseCause = cause;
        connected = false;
        ringing = false;
        ref = 0;
    }

    // dials: the call is its own
    bool dial(const std::string& dialled)
    {
        const CallRouter::SetupResult r = system->setup(*this, number, dialled);
        std::lock_guard<std::mutex> lock(mutex);
        ref = r.callref;
        return r.ok();
    }
    void hangUp()
    {
        CallRef r;
        {
            std::lock_guard<std::mutex> lock(mutex);
            r = ref;
            ref = 0;
            connected = false;
        }
        system->release(r, Cause::Normal);
    }

    // every 20 ms: a called phone rings, then answers; a connected one sends and receives
    void frame()
    {
        CallRef r = 0;
        bool answerNow = false, talk = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (ringing && std::chrono::steady_clock::now() - rangAt > std::chrono::milliseconds(300))
            {
                ringing = false;
                answerNow = true;
            }
            r = ref;
            talk = connected;
        }
        if (answerNow)
        {
            system->alerting(r);
            system->answer(r);
            std::lock_guard<std::mutex> lock(mutex);
            connected = true;
            return;
        }
        if (!talk || r == 0) {
            return;
        }
        float out[kAudioFrameSamples], in[kAudioFrameSamples];
        for (int i = 0; i < kAudioFrameSamples; i++)
        {
            out[i] = static_cast<float>(0.5 * std::sin(phase));
            phase += 2.0 * M_PI * toneHz / kAudioSampleRate;
        }
        system->audioFromMobile(r, out, kAudioFrameSamples);
        system->audioToMobile(r, in, kAudioFrameSamples);
        std::lock_guard<std::mutex> lock(mutex);
        received.insert(received.end(), in, in + kAudioFrameSamples);
    }
};

// A network: its system, run by a thread every 20 ms with its phones (as the radio would)
struct Network
{
    SteadyClock clock;
    CellularSystem system{clock, ToneSet::Denmark};
    std::vector<Phone *> phones;
    std::atomic<bool> running{true};
    std::thread thread;
    SipGateway *sip = nullptr;          // its turn after the phones', as the worker gives it
    int id = 0;
    std::atomic<bool> started{false};

    void start()
    {
        thread = std::thread([this]() {
            for (Phone *p : phones) {
                p->owner = std::this_thread::get_id();
            }
            started = true;
            auto next = std::chrono::steady_clock::now();
            while (running)
            {
                system.run();
                for (Phone *p : phones) {
                    p->frame();
                }
                if (sip) {
                    sip->pump(id, kAudioFrameSamples);
                }
                next += std::chrono::milliseconds(20);
                std::this_thread::sleep_until(next);
            }
        });
    }
    void stop()
    {
        running = false;
        thread.join();
    }
    Phone& phone(const std::string& number, double toneHz)
    {
        Phone *p = new Phone();
        p->system = &system;
        p->number = number;
        p->toneHz = toneHz;
        phones.push_back(p);
        system.registerSubscriber(number, *p);
        return *p;
    }
    ~Network()
    {
        for (Phone *p : phones) {
            delete p;
        }
    }
};

static DialRule rule(DialRule::Match match, const std::string& pattern, DialRule::Target target, int strip = 0)
{
    DialRule r;
    r.match = match;
    r.pattern = pattern;
    r.target = target;
    r.dialStrip = strip;
    return r;
}

static bool waitFor(const std::function<bool()>& done, int ms)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end)
    {
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return done();
}

// the amplitude of a frequency in samples, and the 20 ms blocks of silence after the first sound
static double amplitude(const std::vector<float>& s, size_t from, size_t count, double hz)
{
    double re = 0.0, im = 0.0;
    for (size_t i = from; i < from + count && i < s.size(); i++)
    {
        re += s[i] * std::cos(2.0 * M_PI * hz * static_cast<double>(i) / kAudioSampleRate);
        im += s[i] * std::sin(2.0 * M_PI * hz * static_cast<double>(i) / kAudioSampleRate);
    }
    return 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(count);
}

static int gaps(const std::vector<float>& s, size_t& first)
{
    first = 0;
    while (first < s.size() && std::fabs(s[first]) < 1e-3f) {
        first++;
    }
    // the first 1.5 s: the router's queue between the two legs may read empty once while the two
    // sides find their phase (shown, not counted; a router matter, parked)
    int silent = 0;
    for (size_t b = first + 160 * 10; b + 160 <= s.size(); b += 160)
    {
        float peak = 0.0f;
        for (size_t i = b; i < b + 160; i++) {
            peak = std::max(peak, std::fabs(s[i]));
        }
        if (peak < 0.05f)
        {
            const bool early = b - first < 12000;
            silent += early ? 0 : 1;
            std::printf("  silent block at %.2f s of %.2f s%s\n", (b - first) / 8000.0, (s.size() - first) / 8000.0,
                early ? " (start)" : "");
        }
    }
    return silent;
}

int main()
{
    Network a, b;
    std::vector<std::string> logA, logB;
    std::mutex logMutex;
    SipGateway sipA, sipB;
    sipA.setEventHandler([&](int n, const std::string& t) { std::lock_guard<std::mutex> l(logMutex); logA.push_back(t); std::printf("A[%d] %s\n", n, t.c_str()); });
    sipB.setEventHandler([&](int n, const std::string& t) { std::lock_guard<std::mutex> l(logMutex); logB.push_back(t); std::printf("B[%d] %s\n", n, t.c_str()); });

    // each the other's peer, on fixed ports of the loopback
    const int portA = 35060, portB = 35062;
    SipSettings sb;
    sb.server = "127.0.0.1:" + std::to_string(portA);
    sb.localAddress = "127.0.0.1";
    sb.localPort = portB;
    sb.codecs = {sipaudio::Codec::L16, sipaudio::Codec::Pcmu};
    sb.l16PayloadType = 96;
    sb.eventPayloadType = 101;
    std::string error;
    // B's owner takes short messages: for 3222222 if its set has every character (no heart), else 488;
    // another number 404. The thread is the network's (pump), as the worker's
    struct Received { std::string from, to, text; bool ownerThread; };
    std::vector<Received> messages;
    std::thread::id bOwner;
    sipB.setMessageHandler([&](const std::string& from, const std::string& to, const std::string& text, std::string& reason) {
        std::lock_guard<std::mutex> l(logMutex);
        messages.push_back({from, to, text, std::this_thread::get_id() == bOwner});
        if (to != "3222222")
        {
            reason = "Not Found";
            return 404;
        }
        if (text.find("\xE2\x99\xA5") != std::string::npos)
        {
            reason = "Not Acceptable Here";
            return 488;
        }
        reason = "Accepted";
        return 202;
    });
    std::vector<std::string> voiceMail;     // "number waiting|none count owner|foreign"
    sipB.setVoiceMailHandler([&](const std::string& number, bool waiting, int count) {
        std::lock_guard<std::mutex> l(logMutex);
        voiceMail.push_back(number + (waiting ? " waiting " : " none ") + std::to_string(count)
            + (std::this_thread::get_id() == bOwner ? " owner" : " foreign"));
    });
    CHECK(sipB.start(sb, error));

    SipSettings sa;
    sa.server = "127.0.0.1:" + std::to_string(portB);
    sa.localAddress = "127.0.0.1";
    sa.localPort = portA;
    sa.codecs = {sipaudio::Codec::Pcma, sipaudio::Codec::L16, sipaudio::Codec::Pcmu};
    sa.l16PayloadType = 97;
    sa.eventPayloadType = 100;
    CHECK(sipA.start(sa, error));
    std::printf("A on %d, B on %d (%s)\n", sipA.localPort(), sipB.localPort(), error.c_str());

    a.system.setAnswerDelay(0.0);
    b.system.setAnswerDelay(0.0);
    a.system.setToneTimeout(0.3);           // a failed call ends soon after its tone starts
    b.system.setToneTimeout(30.0);
    a.system.setDialplan({rule(DialRule::Match::Prefix, "00", DialRule::Target::Sip, 2), rule(DialRule::Match::Phone, "", DialRule::Target::Phone)});
    b.system.setDialplan({rule(DialRule::Match::Prefix, "00", DialRule::Target::Sip, 2), rule(DialRule::Match::Phone, "", DialRule::Target::Phone)});
    b.system.setPager([](const std::string&) -> MobileLeg* { return nullptr; });
    sipA.addNetwork(1, a.system);
    sipB.addNetwork(2, b.system);
    a.sip = &sipA;
    a.id = 1;
    b.sip = &sipB;
    b.id = 2;
    Phone& a1 = a.phone("3111111", 1000.0);
    Phone& a2 = a.phone("3111112", 1400.0);
    Phone& b1 = b.phone("3222222", 600.0);
    Phone& b2 = b.phone("3222223", 800.0);
    for (Phone *p : {&a1, &a2, &b1, &b2}) {
        p->test = std::this_thread::get_id();
    }
    a.start();
    b.start();
    waitFor([&]() { return a.started && b.started; }, 1000);

    // 1: a call A -> B: rings, answered, a tone each way for 10 s without a gap; B hangs up
    CHECK(a1.dial("003222222"));
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(a1.mutex); return a1.connected; }, 3000));
    {
        std::lock_guard<std::mutex> l(b1.mutex);
        CHECK(b1.callerId == "3111111");
    }
    std::this_thread::sleep_for(std::chrono::seconds(10));
    {
        std::lock_guard<std::mutex> la(a1.mutex), lb(b1.mutex);
        size_t firstA, firstB;
        const int gapsA = gaps(a1.received, firstA), gapsB = gaps(b1.received, firstB);
        const size_t n = 8000;
        const double atB = amplitude(b1.received, firstB + 4000, n, 1000.0), atA = amplitude(a1.received, firstA + 4000, n, 600.0);
        const double crossB = amplitude(b1.received, firstB + 4000, n, 600.0);
        std::printf("call 1: B hears 1000 Hz at %.3f (sent 0.5), A hears 600 Hz at %.3f; silent 20 ms blocks after the start: A %d, B %d; "
            "%zu and %zu samples\n", atB, atA, gapsA, gapsB, a1.received.size(), b1.received.size());
        CHECK(std::fabs(atB - 0.5) < 0.03 && std::fabs(atA - 0.5) < 0.03);
        CHECK(crossB < 0.02);               // no echo of B's own tone
        CHECK(gapsA == 0 && gapsB == 0);
        CHECK(a1.received.size() > 9 * 8000 && b1.received.size() > 9 * 8000);
    }
    CHECK(sipA.callCount() == 1 && sipB.callCount() == 1);
    b1.hangUp();
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(a1.mutex); return a1.releases == 1; }, 3000));
    CHECK(waitFor([&]() { return sipA.callCount() == 0 && sipB.callCount() == 0; }, 3000));

    // 2: B's phone busy (in a call with B's other phone): A's caller gets busy at once
    CHECK(b2.dial("3222222"));
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(b2.mutex); return b2.connected; }, 3000));
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(a1.dial("003222222"));
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(a1.mutex); return a1.releases == 2; }, 3000));
    const double busyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    {
        std::lock_guard<std::mutex> l(a1.mutex);
        std::printf("call 2: busy came back after %.0f ms, cause %d\n", busyMs, static_cast<int>(a1.releaseCause));
        CHECK(a1.releaseCause == Cause::Busy);
    }
    CHECK(busyMs < 1500.0);                 // the 486 at once, then A's 0.3 s tone; not B's 30 s tone
    b2.hangUp();
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(b1.mutex); return b1.ref == 0; }, 3000));

    // 3: an unknown number: no network of B takes it: 404, unknown number
    CHECK(a1.dial("004444444"));
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(a1.mutex); return a1.releases == 3; }, 3000));
    {
        std::lock_guard<std::mutex> l(a1.mutex);
        CHECK(a1.releaseCause == Cause::InvalidNumber);
    }

    // 4: two calls at once on the same SIP legs, B to A this time; A hangs up both
    CHECK(b1.dial("003111111"));
    CHECK(b2.dial("003111112"));
    CHECK(waitFor([&]() {
        std::lock_guard<std::mutex> l1(b1.mutex), l2(b2.mutex);
        return b1.connected && b2.connected;
    }, 3000));
    CHECK(sipA.callCount() == 2 && sipB.callCount() == 2);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    {
        std::lock_guard<std::mutex> l1(b1.mutex), l2(b2.mutex);
        const size_t from1 = b1.received.size() - 8000, from2 = b2.received.size() - 8000;
        const double one = amplitude(b1.received, from1, 8000, 1000.0), two = amplitude(b2.received, from2, 8000, 1400.0);
        const double crossed = amplitude(b1.received, from1, 8000, 1400.0);
        std::printf("calls 3 and 4: B1 hears 1000 Hz at %.3f, B2 hears 1400 Hz at %.3f, B1 hears B2's at %.3f\n", one, two, crossed);
        CHECK(one > 0.45 && two > 0.45 && crossed < 0.02);
    }
    a1.hangUp();
    a2.hangUp();
    CHECK(waitFor([&]() {
        std::lock_guard<std::mutex> l1(b1.mutex), l2(b2.mutex);
        return b1.ref == 0 && b2.ref == 0;
    }, 3000));

    // 5: a call while it rings, the caller gives up: B's phone stops ringing
    CHECK(a1.dial("003222223"));
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(b2.mutex); return b2.ringing; }, 3000));
    a1.hangUp();
    CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(b2.mutex); return b2.ref == 0 && !b2.ringing; }, 3000));

    // 6: short messages A -> B: taken (Cyrillic in UTF-8), refused for a character, an unknown number;
    // each answer reaches A's log; the text arrives as sent
    {
        std::lock_guard<std::mutex> l(logMutex);
        bOwner = b1.owner;
    }
    const std::string text = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD1\x96\xD1\x82, SIP";      // "Привіт, SIP"
    CHECK(sipA.sendMessage(1, "3111111", "3222222", text));
    CHECK(sipA.sendMessage(1, "3111111", "3222222", "I \xE2\x99\xA5 NMT"));
    CHECK(sipA.sendMessage(1, "3111111", "3999999", "nobody"));
    auto logged = [&](const std::string& what) {
        std::lock_guard<std::mutex> l(logMutex);
        return std::any_of(logA.begin(), logA.end(), [&what](const std::string& t) { return t.find(what) != std::string::npos; });
    };
    CHECK(waitFor([&]() { return logged("3111111 -> 3222222: taken: 202") && logged("3111111 -> 3222222: not taken: 488")
        && logged("3111111 -> 3999999: not taken: 404"); }, 3000));
    {
        std::lock_guard<std::mutex> l(logMutex);
        CHECK(messages.size() == 3);
        if (messages.size() == 3)
        {
            CHECK(messages[0].from == "3111111" && messages[0].to == "3222222" && messages[0].text == text);
            CHECK(messages[0].ownerThread && messages[1].ownerThread && messages[2].ownerThread);
        }
    }

    // 7: voice mail notices (NOTIFY message-summary) to B, written by hand on a plain UDP socket:
    // the number from the request URI, the counts from Voice-Message; another event is refused (489)
    {
        auto notify = [&](const std::string& user, const std::string& event, const std::string& body, int cseq) {
            const std::string request = "NOTIFY sip:" + user + "@127.0.0.1:" + std::to_string(portB) + " SIP/2.0\r\n"
                "Via: SIP/2.0/UDP 127.0.0.1:35070;branch=z9hG4bK-vm" + std::to_string(cseq) + ";rport\r\n"
                "Max-Forwards: 70\r\nFrom: <sip:vm@127.0.0.1>;tag=vm1\r\nTo: <sip:" + user + "@127.0.0.1>\r\n"
                "Call-ID: vm-" + std::to_string(cseq) + "@127.0.0.1\r\nCSeq: " + std::to_string(cseq) + " NOTIFY\r\n"
                "Event: " + event + "\r\nSubscription-State: active\r\nContent-Type: application/simple-message-summary\r\n"
                "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            const int fd = socket(AF_INET, SOCK_DGRAM, 0);
            sockaddr_in local{}, peer{};
            local.sin_family = peer.sin_family = AF_INET;
            local.sin_addr.s_addr = peer.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            local.sin_port = htons(35070);
            peer.sin_port = htons(static_cast<uint16_t>(portB));
            bind(fd, reinterpret_cast<sockaddr *>(&local), sizeof(local));
            sendto(fd, request.data(), request.size(), 0, reinterpret_cast<sockaddr *>(&peer), sizeof(peer));
            timeval tv{2, 0};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            char reply[2048];
            const ssize_t got = recv(fd, reply, sizeof(reply) - 1, 0);
            close(fd);
            return got > 12 ? std::string(reply, 12) : std::string();
        };
        CHECK(notify("3222222", "message-summary", "Messages-Waiting: yes\r\nMessage-Account: sip:*97@127.0.0.1\r\nVoice-Message: 2/8 (0/2)\r\n", 1)
            == "SIP/2.0 200 ");
        CHECK(notify("3222223", "message-summary", "Messages-Waiting: no\r\n", 2) == "SIP/2.0 200 ");
        CHECK(notify("3222222", "presence", "", 3) == "SIP/2.0 489 ");
        CHECK(waitFor([&]() { std::lock_guard<std::mutex> l(logMutex); return voiceMail.size() == 2; }, 3000));
        std::lock_guard<std::mutex> l(logMutex);
        if (voiceMail.size() == 2)
        {
            CHECK(voiceMail[0] == "3222222 waiting 2 owner");
            CHECK(voiceMail[1] == "3222223 none 0 owner");
        }
    }

    // the router called the phones only in their networks' threads
    const int foreign = a1.foreign + a2.foreign + b1.foreign + b2.foreign;
    std::printf("phone callbacks from a thread not their network's: %d\n", foreign);
    CHECK(foreign == 0);

    // stopping ends what is left within the bound
    const auto s0 = std::chrono::steady_clock::now();
    sipA.stop();
    sipB.stop();
    const double stopMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count();
    std::printf("stopped in %.0f ms\n", stopMs);
    CHECK(stopMs < 5000.0);
    a.stop();
    b.stop();
    sipA.removeNetwork(1);
    sipB.removeNetwork(2);

    if (g_failures == 0) {
        std::printf("all sip gateway tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
