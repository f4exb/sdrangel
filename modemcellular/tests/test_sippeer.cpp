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

// The gateway against a far end written by hand on plain UDP sockets of the loopback: its
// requests and RTP packets are exactly what the test says, and what the gateway sends is read as
// it is. The test's thread is the owner of the network: it runs the system and pumps the gateway,
// so what the owner gets happens at a known time.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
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

// the gateway and the far end (its SIP port), on the loopback
static const int kGatewayPort = 35080;
static const int kPeerPort = 35082;

// A UDP socket bound to an address of the loopback
struct Udp
{
    int fd = -1;

    Udp(const char *ip, int port)
    {
        fd = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a = address(ip, port);
        if (fd >= 0 && bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0)
        {
            std::fprintf(stderr, "cannot bind %s:%d\n", ip, port);
            close(fd);
            fd = -1;
        }
    }
    ~Udp()
    {
        if (fd >= 0) {
            close(fd);
        }
    }
    Udp(const Udp&) = delete;
    Udp& operator=(const Udp&) = delete;

    static sockaddr_in address(const char *ip, int port)
    {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<uint16_t>(port));
        inet_pton(AF_INET, ip, &a.sin_addr);
        return a;
    }
    void send(const char *ip, int port, const std::string& data) const
    {
        sockaddr_in a = address(ip, port);
        sendto(fd, data.data(), data.size(), 0, reinterpret_cast<sockaddr *>(&a), sizeof(a));
    }
    // one datagram within ms; false when none came
    bool receive(std::string& data, int ms) const
    {
        pollfd p{fd, POLLIN, 0};
        if (fd < 0 || poll(&p, 1, ms) <= 0) {
            return false;
        }
        char buffer[4096];
        const ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n < 0) {
            return false;
        }
        data.assign(buffer, static_cast<size_t>(n));
        return true;
    }
    // the datagrams waiting now (read and dropped)
    int drain() const
    {
        int count = 0;
        std::string data;
        while (receive(data, 0)) {
            count++;
        }
        return count;
    }
};

// A phone of the network: rings when called, answers when the test says
struct Phone : public MobileLeg
{
    CallRef ref = 0;
    bool ringing = false;
    bool connected = false;
    int setups = 0;
    int releases = 0;
    std::string callerId;
    std::string dialled;

    void setup(CallRef callref, const std::string& caller, NumberType, const std::string& number) override
    {
        ref = callref;
        ringing = true;
        setups++;
        callerId = caller;
        dialled = number;
    }
    void proceeding(CallRef) override {}
    void alerting(CallRef) override {}
    void answer(CallRef) override { connected = true; }
    void release(CallRef, Cause) override
    {
        releases++;
        ringing = false;
        connected = false;
        ref = 0;
    }
};

static DialRule rule(DialRule::Match match, DialRule::Target target)
{
    DialRule r;
    r.match = match;
    r.target = target;
    return r;
}

// The network with its phone 3222222 and its gateway (a trunk to the far end); the test's thread
// is the owner
struct Bench
{
    SteadyClock clock;
    CellularSystem system{clock, ToneSet::Denmark};
    SipGateway sip;
    Phone phone;
    std::mutex logMutex;
    std::vector<std::string> log;
    std::vector<float> heard;           // what the phone heard while connected

    Bench()
    {
        system.setAnswerDelay(0.0);
        system.setDialplan({rule(DialRule::Match::Phone, DialRule::Target::Phone)});
        system.setPager([](const std::string&) -> MobileLeg* { return nullptr; });
        system.registerSubscriber("3222222", phone);
        sip.setEventHandler([this](int n, const std::string& t) {
            std::lock_guard<std::mutex> l(logMutex);
            log.push_back(t);
            std::printf("  [%d] %s\n", n, t.c_str());
        });
    }
    ~Bench()
    {
        sip.stop();
        sip.removeNetwork(1);
    }

    static SipSettings settings()
    {
        SipSettings s;
        s.server = "127.0.0.1:" + std::to_string(kPeerPort);
        s.localAddress = "127.0.0.1";
        s.localPort = kGatewayPort;
        s.rtpPortMin = 35100;           // the RTP port: 35100 (the range gives the even port below its top)
        s.rtpPortMax = 35102;
        return s;
    }
    bool start(const SipSettings& s)
    {
        std::string error;
        const bool ok = sip.start(s, error);
        if (!ok) {
            std::printf("  start: %s\n", error.c_str());
        }
        sip.addNetwork(1, system);
        return ok;
    }

    // the owner's turns for ms, every 20 ms: the system, the phone's speech, the gateway's pump,
    // then what the test does meanwhile
    void turns(int ms, const std::function<void()>& meanwhile = nullptr)
    {
        auto next = std::chrono::steady_clock::now();
        for (int t = 0; t < ms; t += 20)
        {
            system.run();
            if (phone.connected && phone.ref != 0)
            {
                const float out[kAudioFrameSamples] = {0.0f};
                float in[kAudioFrameSamples];
                system.audioFromMobile(phone.ref, out, kAudioFrameSamples);
                system.audioToMobile(phone.ref, in, kAudioFrameSamples);
                heard.insert(heard.end(), in, in + kAudioFrameSamples);
            }
            sip.pump(1, kAudioFrameSamples);
            if (meanwhile) {
                meanwhile();
            }
            next += std::chrono::milliseconds(20);
            std::this_thread::sleep_until(next);
        }
    }
    bool logged(const std::string& what)
    {
        std::lock_guard<std::mutex> l(logMutex);
        for (const std::string& t : log)
        {
            if (t.find(what) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
};

// a request of the far end to the gateway (headers: more header lines, each with its CRLF)
static std::string request(const std::string& method, const std::string& user, const std::string& callId, int cseq,
    const std::string& contentType, const std::string& body, const std::string& toTag = std::string(),
    const std::string& headers = std::string())
{
    return method + " sip:" + user + "@127.0.0.1:" + std::to_string(kGatewayPort) + " SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 127.0.0.1:" + std::to_string(kPeerPort) + ";branch=z9hG4bK-" + callId + "-" + method + std::to_string(cseq) + ";rport\r\n"
        "Max-Forwards: 70\r\n"
        "From: <sip:3111111@127.0.0.1>;tag=peer-" + callId + "\r\n"
        "To: <sip:" + user + "@127.0.0.1>" + (toTag.empty() ? std::string() : ";tag=" + toTag) + "\r\n"
        "Call-ID: " + callId + "@127.0.0.1\r\n"
        "CSeq: " + std::to_string(cseq) + " " + method + "\r\n"
        "Contact: <sip:3111111@127.0.0.1:" + std::to_string(kPeerPort) + ">\r\n"
        + headers
        + (contentType.empty() ? std::string() : "Content-Type: " + contentType + "\r\n")
        + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

// an offer: the RTP port of the far end and its formats ("96 0" and their rtpmap lines)
static std::string offer(int rtpPort, const std::string& formats, const std::string& rtpmaps)
{
    return "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\n"
        "m=audio " + std::to_string(rtpPort) + " RTP/AVP " + formats + "\r\n" + rtpmaps;
}

// the answers the far end got: their status lines and whole texts
struct Answers
{
    std::vector<std::string> all;

    void collect(const Udp& u)
    {
        std::string data;
        while (u.receive(data, 0)) {
            all.push_back(data);
        }
    }
    // the first answer with this status ("SIP/2.0 488"), empty if none
    std::string with(int code) const
    {
        const std::string status = "SIP/2.0 " + std::to_string(code) + " ";
        for (const std::string& a : all)
        {
            if (a.compare(0, status.size(), status) == 0) {
                return a;
            }
        }
        return std::string();
    }
};

// Formats with more than one channel are not ours: L16/8000/2 is skipped (PCMU is taken in its
// place), and an offer of it alone is refused (488)
static void testStereoSkipped()
{
    std::printf("stereo formats:\n");
    Bench bench;
    Udp peer("127.0.0.1", kPeerPort);
    SipSettings s = Bench::settings();
    s.rtpPortMax = 35140;           // a port for each call (a refusal is the codec's, not for want of a port)
    CHECK(bench.start(s));

    peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "stereo1", 1, "application/sdp",
        offer(35090, "96 0", "a=rtpmap:96 L16/8000/2\r\na=rtpmap:0 PCMU/8000\r\n")));
    Answers answers;
    bench.turns(600, [&]() { answers.collect(peer); });
    CHECK(bench.logged("call in (PCMU)"));
    CHECK(!bench.logged("call in (L16)"));

    peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "stereo2", 1, "application/sdp",
        offer(35092, "96", "a=rtpmap:96 L16/8000/2\r\n")));
    bench.turns(600, [&]() { answers.collect(peer); });
    CHECK(!answers.with(488).empty());

    // a static payload type is matched by its number alone: PCMU with two channels too
    Answers answers2;
    peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "stereo3", 1, "application/sdp",
        offer(35092, "0", "a=rtpmap:0 PCMU/8000/2\r\n")));
    bench.turns(600, [&]() { answers2.collect(peer); });
    CHECK(!answers2.with(488).empty());
}

// the first request the far end got with this method, empty if none
static std::string requestOf(const Answers& got, const std::string& method)
{
    for (const std::string& a : got.all)
    {
        if (a.compare(0, method.size() + 1, method + " ") == 0) {
            return a;
        }
    }
    return std::string();
}

static std::string firstLine(const std::string& text)
{
    return text.substr(0, text.find("\r\n"));
}

// Numbers in SIP URIs: a code with # (not a character of a URI's user part) goes out escaped,
// in a call and in a short message; a number that comes escaped is taken as its characters
static void testUriUser()
{
    std::printf("numbers in URIs:\n");
    Bench bench;
    bench.system.setDialplan({rule(DialRule::Match::Phone, DialRule::Target::Phone), rule(DialRule::Match::Any, DialRule::Target::Sip)});
    Udp peer("127.0.0.1", kPeerPort);
    CHECK(bench.start(Bench::settings()));
    Answers got;

    // the phone dials a code: the INVITE's request URI has it escaped
    const CallRouter::SetupResult dialled = bench.system.setup(bench.phone, "3222222", "#31#3111111");
    CHECK(dialled.ok());
    bench.turns(400, [&]() { got.collect(peer); });
    const std::string invite = requestOf(got, "INVITE");
    std::printf("  the far end got: %s\n", firstLine(invite).c_str());
    CHECK(firstLine(invite) == "INVITE sip:%2331%233111111@127.0.0.1:" + std::to_string(kPeerPort) + " SIP/2.0");
    bench.system.release(dialled.callref, Cause::Normal);
    bench.turns(200, [&]() { got.collect(peer); });

    // a short message to the code
    CHECK(bench.sip.sendMessage(1, "3222222", "#31#3111111", "hello"));
    bench.turns(200, [&]() { got.collect(peer); });
    const std::string message = requestOf(got, "MESSAGE");
    std::printf("  the far end got: %s\n", firstLine(message).c_str());
    CHECK(firstLine(message) == "MESSAGE sip:%2331%233111111@127.0.0.1:" + std::to_string(kPeerPort) + " SIP/2.0");

    // a call for %33222222 (3222222 with its first digit escaped) rings the phone 3222222
    const int setups = bench.phone.setups;
    peer.send("127.0.0.1", kGatewayPort, request("INVITE", "%33222222", "escaped1", 1, "application/sdp",
        offer(35090, "0", "a=rtpmap:0 PCMU/8000\r\n")));
    bench.turns(400, [&]() { got.collect(peer); });
    CHECK(bench.phone.setups == setups + 1 && bench.phone.dialled == "3222222");
}

// the gateway's RTP port (Bench::settings)
static const int kGatewayRtpPort = 35100;

// RTP of a tone (PCMU, 20 ms packets) from a socket to the gateway's RTP port
struct RtpSender
{
    const Udp& socket;
    uint32_t ssrc;
    double hz;
    uint16_t sequence = 0;
    uint32_t timestamp = 0;
    double phase = 0.0;

    RtpSender(const Udp& s, uint32_t source, double frequency) : socket(s), ssrc(source), hz(frequency) {}

    void send()
    {
        float samples[kAudioFrameSamples];
        for (int i = 0; i < kAudioFrameSamples; i++)
        {
            samples[i] = static_cast<float>(0.5 * std::sin(phase));
            phase += 2.0 * M_PI * hz / kAudioSampleRate;
        }
        std::vector<uint8_t> payload;
        sipaudio::encode(sipaudio::Codec::Pcmu, samples, kAudioFrameSamples, payload);
        std::string packet(12, '\0');
        packet[0] = static_cast<char>(0x80);
        packet[1] = 0;                              // PCMU
        packet[2] = static_cast<char>(sequence >> 8);
        packet[3] = static_cast<char>(sequence);
        for (int i = 0; i < 4; i++)
        {
            packet[4 + i] = static_cast<char>(timestamp >> (24 - 8 * i));
            packet[8 + i] = static_cast<char>(ssrc >> (24 - 8 * i));
        }
        packet.append(reinterpret_cast<const char *>(payload.data()), payload.size());
        socket.send("127.0.0.1", kGatewayRtpPort, packet);
        sequence++;
        timestamp += kAudioFrameSamples;
    }
};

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

// The far end calls the phone (its RTP described at rtpPort of 127.0.0.1); the phone rings and
// answers, the far end acknowledges the 200. meanwhile runs every 20 ms from the INVITE on.
static bool callIn(Bench& bench, const Udp& peer, const std::string& callId, int rtpPort, const std::function<void()>& meanwhile)
{
    Answers got;
    peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", callId, 1, "application/sdp",
        offer(rtpPort, "0", "a=rtpmap:0 PCMU/8000\r\n")));
    bench.turns(300, [&]() { got.collect(peer); meanwhile(); });
    if (!bench.phone.ringing) {
        return false;
    }
    bench.system.alerting(bench.phone.ref);
    bench.system.answer(bench.phone.ref);
    bench.phone.ringing = false;
    bench.phone.connected = true;
    bench.turns(200, [&]() { got.collect(peer); meanwhile(); });
    const std::string ok = got.with(200);
    const size_t to = ok.find("\r\nTo:");
    const size_t tag = ok.find("tag=", to);
    if (to == std::string::npos || tag == std::string::npos) {
        return false;
    }
    const std::string toTag = ok.substr(tag + 4, ok.find_first_of(";\r", tag) - tag - 4);
    peer.send("127.0.0.1", kGatewayPort, request("ACK", "3222222", callId, 1, std::string(), std::string(), toTag));
    return true;
}

// RTP is taken from the far end only, and our RTP goes to it only: one on another address that
// sends first (while the phone rings) and keeps sending gets nothing out and is not heard
static void testRtpSource()
{
    std::printf("RTP from another address:\n");
    Bench bench;
    Udp peer("127.0.0.1", kPeerPort);
    Udp far("127.0.0.1", 35090);                    // the address in the far end's description
    Udp other("127.0.0.2", 35092);
    RtpSender farTone(far, 0x600d, 600.0), otherTone(other, 0xbad, 1400.0);
    CHECK(bench.start(Bench::settings()));

    CHECK(callIn(bench, peer, "rtp1", 35090, [&]() { otherTone.send(); }));
    // both send for a second; what each gets in its last half
    int toFar = 0, toOther = 0;
    bench.turns(500, [&]() { otherTone.send(); farTone.send(); });
    far.drain();
    other.drain();
    const size_t from = bench.heard.size();
    bench.turns(500, [&]() {
        otherTone.send();
        farTone.send();
        toFar += far.drain();
        toOther += other.drain();
    });
    const double farHeard = amplitude(bench.heard, from, bench.heard.size() - from, 600.0);
    const double otherHeard = amplitude(bench.heard, from, bench.heard.size() - from, 1400.0);
    std::printf("  in 0.5 s: %d packets to the far end, %d to the other; the phone hears the far end at %.3f, the other at %.3f\n",
        toFar, toOther, farHeard, otherHeard);
    CHECK(toFar >= 20 && toOther == 0);
    CHECK(farHeard > 0.3 && otherHeard < 0.05);
}

// Behind a NAT the far end's packets come from another port of its described address: the first
// is followed (latched), once; then another port of that address is not heard and gets nothing
static void testRtpLatch()
{
    std::printf("RTP from another port of the described address:\n");
    Bench bench;
    Udp peer("127.0.0.1", kPeerPort);
    Udp mapped("127.0.0.1", 35094);                 // the far end as its NAT maps it (described: 35096)
    Udp other("127.0.0.1", 35098);
    RtpSender mappedTone(mapped, 0x600d, 600.0), otherTone(other, 0xbad, 1400.0);
    CHECK(bench.start(Bench::settings()));

    CHECK(callIn(bench, peer, "rtp2", 35096, []() {}));
    bench.turns(300, [&]() { mappedTone.send(); });    int toMapped = 0, toOther = 0;
    bench.turns(300, [&]() { mappedTone.send(); otherTone.send(); });
    mapped.drain();
    other.drain();
    const size_t from = bench.heard.size();
    bench.turns(500, [&]() {
        mappedTone.send();
        otherTone.send();
        toMapped += mapped.drain();
        toOther += other.drain();
    });
    const double mappedHeard = amplitude(bench.heard, from, bench.heard.size() - from, 600.0);
    const double otherHeard = amplitude(bench.heard, from, bench.heard.size() - from, 1400.0);
    std::printf("  in 0.5 s: %d packets to the mapped port, %d to the other; the phone hears the far end at %.3f, the other at %.3f\n",
        toMapped, toOther, mappedHeard, otherHeard);
    CHECK(toMapped >= 20 && toOther == 0);
    CHECK(mappedHeard > 0.3 && otherHeard < 0.05);
}

// A stop ends the network's side of the calls too: the router's release of a call going out
// (the far end has not answered yet) is done by the stop itself, in the owner's thread; a call
// coming in that the owner had not placed yet leaves no phone ringing
static void testStopReleases()
{
    std::printf("stop with calls:\n");
    {
        Bench bench;
        bench.system.setDialplan({rule(DialRule::Match::Phone, DialRule::Target::Phone), rule(DialRule::Match::Any, DialRule::Target::Sip)});
        Udp peer("127.0.0.1", kPeerPort);       // takes the INVITE, never answers
        CHECK(bench.start(Bench::settings()));
        const CallRouter::SetupResult dialled = bench.system.setup(bench.phone, "3222222", "3111111");
        CHECK(dialled.ok());
        Answers got;
        bench.turns(300, [&]() { got.collect(peer); });
        CHECK(!requestOf(got, "INVITE").empty());
        CHECK(bench.phone.releases == 0);
        // the router's release plays the caller a tone (0.1 s here), then releases it
        bench.system.setToneTimeout(0.1);
        bench.sip.stop();
        bench.turns(400);
        std::printf("  after the stop: the caller was released %d times\n", bench.phone.releases);
        CHECK(bench.phone.releases == 1);
    }
    {
        Bench bench;
        Udp peer("127.0.0.1", kPeerPort);
        CHECK(bench.start(Bench::settings()));
        bench.turns(100);
        peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "stop2", 1, "application/sdp",
            offer(35090, "0", "a=rtpmap:0 PCMU/8000\r\n")));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));   // no pump: the owner has not placed it
        bench.sip.stop();
        bench.turns(100);
        std::printf("  the call coming in: the phone was called %d times, released %d times, %s\n", bench.phone.setups,
            bench.phone.releases, bench.phone.ringing ? "rings" : "does not ring");
        CHECK(!bench.phone.ringing && bench.phone.ref == 0);
    }
}

// the answers that came within ms (no turns of the owner meanwhile)
static void waitAnswers(const Udp& peer, Answers& got, int ms)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    std::string data;
    while (std::chrono::steady_clock::now() < end)
    {
        if (peer.receive(data, 20)) {
            got.all.push_back(data);
        }
    }
}

// The network attached but not running (nobody pumps): what needs its owner is refused at once
// (503), not left waiting; and what came while it ran and waits when it stops is refused soon
// (503), and not done when it runs again
static void testOwnerSilent()
{
    std::printf("the owner does not run:\n");
    Bench bench;
    int delivered = 0;
    bench.sip.setMessageHandler([&](const std::string&, const std::string&, const std::string&, std::string& reason) {
        delivered++;
        reason = "Accepted";
        return 202;
    });
    Udp peer("127.0.0.1", kPeerPort);
    CHECK(bench.start(Bench::settings()));

    // never pumped
    Answers message1, invite1;
    peer.send("127.0.0.1", kGatewayPort, request("MESSAGE", "3222222", "silent1", 1, "text/plain;charset=UTF-8", "hello"));
    waitAnswers(peer, message1, 1000);
    std::printf("  a message, never pumped: %s\n", message1.all.empty() ? "no answer" : firstLine(message1.all.back()).c_str());
    CHECK(!message1.with(503).empty());
    peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "silent2", 1, "application/sdp",
        offer(35090, "0", "a=rtpmap:0 PCMU/8000\r\n")));
    waitAnswers(peer, invite1, 1000);
    std::printf("  a call, never pumped: %s\n", invite1.all.empty() ? "no answer" : firstLine(invite1.all.back()).c_str());
    CHECK(!invite1.with(503).empty());

    // pumped once, then not: what came is refused after a while, and not done later
    Answers message2;
    bench.turns(20);
    peer.send("127.0.0.1", kGatewayPort, request("MESSAGE", "3222222", "silent3", 1, "text/plain;charset=UTF-8", "hello"));
    peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "silent4", 1, "application/sdp",
        offer(35090, "0", "a=rtpmap:0 PCMU/8000\r\n")));
    waitAnswers(peer, message2, 3000);
    for (const std::string& a : message2.all) {
        std::printf("  pumped once, then not: %s\n", firstLine(a).c_str());
    }
    bool message503 = false, invite503 = false;
    for (const std::string& a : message2.all)
    {
        message503 = message503 || (a.compare(0, 12, "SIP/2.0 503 ") == 0 && a.find(" MESSAGE\r\n") != std::string::npos);
        invite503 = invite503 || (a.compare(0, 12, "SIP/2.0 503 ") == 0 && a.find(" INVITE\r\n") != std::string::npos);
    }
    CHECK(message503 && invite503);
    bench.turns(200);
    std::printf("  running again: %d messages delivered, the phone was called %d times\n", delivered, bench.phone.setups);
    CHECK(delivered == 0 && bench.phone.setups == 0);
}

// A server by name, with the name servers of the system: so only when asked for, in a network
// namespace (unshare -rnm) whose /etc/resolv.conf names 127.0.0.1 and where a name server of the
// test's own is on 127.0.0.1:53 (the suite itself asks no name server).
// MODEMCELLULAR_SIPPEER_DNS=silent: that name server takes the queries and never answers; start
// and stop do not wait for it (a blocking lookup held the stop for the resolver's timeout).
// MODEMCELLULAR_SIPPEER_DNS=answer: it answers sip-server.test with 127.0.0.1; the far end there
// is the server, so its call is taken (not 403: not an allowed address).
static void testServerByName()
{
    const char *mode = std::getenv("MODEMCELLULAR_SIPPEER_DNS");
    if (!mode)
    {
        std::printf("a server by name: skipped (MODEMCELLULAR_SIPPEER_DNS not set)\n");
        return;
    }
    const bool answer = std::string(mode) == "answer";
    std::printf("a server by name (the name server %s):\n", answer ? "answers" : "is silent");
    Bench bench;
    Udp peer("127.0.0.1", kPeerPort);
    SipSettings s = Bench::settings();
    s.server = std::string(answer ? "sip-server.test:" : "sip-server.invalid:") + std::to_string(kPeerPort);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(bench.start(s));
    const double startMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (answer)
    {
        Answers got;
        bench.turns(500);
        peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "byname1", 1, "application/sdp",
            offer(35090, "0", "a=rtpmap:0 PCMU/8000\r\n")));
        bench.turns(300, [&]() { got.collect(peer); });
        std::printf("  %s; the call from the server: %s\n", bench.sip.status().c_str(),
            got.all.empty() ? "no answer" : firstLine(got.all.front()).c_str());
        CHECK(got.with(403).empty() && !got.with(183).empty());
    }
    else
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    const auto t1 = std::chrono::steady_clock::now();
    bench.sip.stop();
    const double stopMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    std::printf("  start %.0f ms, stop %.0f ms; %s\n", startMs, stopMs, bench.sip.status().c_str());
    CHECK(startMs < 1000.0 && stopMs < 1000.0);
}

// A voice mail notice that waits for the owner when SIP stops is dropped: the stop may run in
// another thread (the worker retires a gateway so: its networks leave, then it is stopped there),
// or in the owner's while it goes (the worker's teardown, its networks still attached)
static void testStopDropsNotices()
{
    std::printf("voice mail notices at a stop:\n");
    for (const bool retired : {true, false})
    {
        Bench bench;
        std::atomic<int> notices{0};
        bench.sip.setVoiceMailHandler([&](const std::string&, bool, int) { notices++; });
        Udp peer("127.0.0.1", kPeerPort);
        CHECK(bench.start(Bench::settings()));
        bench.turns(20);
        const std::string body = "Messages-Waiting: yes\r\n";
        peer.send("127.0.0.1", kGatewayPort, request("NOTIFY", "3222222", retired ? "notice1" : "notice2", 1,
            "application/simple-message-summary", body, std::string(), "Event: message-summary\r\nSubscription-State: active\r\n"));
        Answers got;
        waitAnswers(peer, got, 200);        // answered by the SIP thread; the notice waits for the owner
        if (retired)
        {
            bench.sip.removeNetwork(1);
            std::thread([&]() { bench.sip.stop(); }).join();
        }
        else
        {
            bench.sip.stop();
        }
        std::printf("  %s: the notice was %s; the handler was called %d times\n", retired ? "retired, stopped in another thread"
            : "stopped by the owner", got.with(200).empty() ? "not taken" : "taken", notices.load());
        CHECK(!got.with(200).empty());
        CHECK(notices == 0);
    }
}

// a header line of a message ("To" -> "To: <sip:...>;tag=x\r\n"), empty if none
static std::string headerLine(const std::string& message, const std::string& name)
{
    const size_t at = message.find("\r\n" + name + ":");
    if (at == std::string::npos) {
        return std::string();
    }
    const size_t end = message.find("\r\n", at + 2);
    return message.substr(at + 2, end - at);
}

// the far end's answer to a request of the gateway (its Via, From, To with a tag, Call-ID, CSeq)
static std::string answerTo(const std::string& requestText, int code, const std::string& reason, const std::string& more = std::string())
{
    std::string to = headerLine(requestText, "To");
    if (to.find(";tag=") == std::string::npos && to.size() >= 2) {
        to.insert(to.size() - 2, ";tag=farend");
    }
    return "SIP/2.0 " + std::to_string(code) + " " + reason + "\r\n" + headerLine(requestText, "Via") + headerLine(requestText, "From")
        + to + headerLine(requestText, "Call-ID") + headerLine(requestText, "CSeq") + more + "Content-Length: 0\r\n\r\n";
}

// The far end for ms: the gateway's requests of a method are answered with code (0: not
// answered); how many came
static int serve(const Udp& peer, const std::string& method, int code, const std::string& reason, int ms,
    const std::function<std::string(const std::string&)>& more = nullptr)
{
    int count = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    std::string data;
    while (std::chrono::steady_clock::now() < end)
    {
        if (!peer.receive(data, 20) || data.compare(0, method.size() + 1, method + " ") != 0) {
            continue;
        }
        count++;
        if (code != 0) {
            peer.send("127.0.0.1", kGatewayPort, answerTo(data, code, reason, more ? more(data) : std::string()));
        }
    }
    return count;
}

// The keep-alive of a trunk: an OPTIONS to the peer at the start and on; any final answer is
// "answers" (200, 404 too), none "does not answer"; an account sends none
static void testKeepAlive()
{
    std::printf("keep-alive:\n");
    const std::string peerText = "peer 127.0.0.1:" + std::to_string(kPeerPort);
    {
        Bench bench;
        Udp peer("127.0.0.1", kPeerPort);
        SipSettings s = Bench::settings();
        s.keepAliveSeconds = 1;
        CHECK(bench.start(s));
        const int asked = serve(peer, "OPTIONS", 200, "OK", 500);
        std::printf("  answering peer: %d OPTIONS in 0.5 s; %s\n", asked, bench.sip.status().c_str());
        CHECK(asked == 1);
        CHECK(bench.sip.status().find("listening on 127.0.0.1:" + std::to_string(kGatewayPort) + ", " + peerText + " answered OPTIONS (200, ") == 0);
        serve(peer, "OPTIONS", 404, "Not Found", 1200);
        std::printf("  peer answering 404: %s\n", bench.sip.status().c_str());
        CHECK(bench.sip.status().find(peerText + " answered OPTIONS (404, ") != std::string::npos);
        serve(peer, "OPTIONS", 0, std::string(), 2200);
        std::printf("  peer silent: %s\n", bench.sip.status().c_str());
        CHECK(bench.sip.status().find(peerText + " did not answer OPTIONS (") != std::string::npos);
    }
    {
        Bench bench;
        Udp peer("127.0.0.1", kPeerPort);
        SipSettings s = Bench::settings();
        s.mode = SipSettings::Mode::Account;
        s.user = "1000";
        s.keepAliveSeconds = 1;
        CHECK(bench.start(s));
        const int asked = serve(peer, "OPTIONS", 200, "OK", 1500);
        std::printf("  account: %d OPTIONS in 1.5 s\n", asked);
        CHECK(asked == 0);
    }
}

// The keep-alive is off unless asked for (not every peer answers OPTIONS): a trunk sends none,
// its peer is not checked, its health stays pending
static void testKeepAliveOff()
{
    std::printf("keep-alive off (the default):\n");
    Bench bench;
    Udp peer("127.0.0.1", kPeerPort);
    CHECK(Bench::settings().keepAliveSeconds == 0);
    CHECK(bench.start(Bench::settings()));
    const int asked = serve(peer, "OPTIONS", 200, "OK", 1500);
    std::printf("  %d OPTIONS in 1.5 s; %s\n", asked, bench.sip.status().c_str());
    CHECK(asked == 0);
    CHECK(bench.sip.status() == "listening on 127.0.0.1:" + std::to_string(kGatewayPort) + ", the peer is not checked");
    CHECK(bench.sip.health() == SipHealth::Pending);
}

static const char *healthText(SipHealth h);

// Real traffic counts, keep-alive or not: with it off, a call in from the peer makes the health
// ok, a call out that gets no answer at all failed (after the stack's INVITE transaction timeout,
// 64 T1 = 32 s)
static void testTraffic()
{
    std::printf("traffic, keep-alive off:\n");
    const std::string peerText = "peer 127.0.0.1:" + std::to_string(kPeerPort);
    {
        Bench bench;
        Udp peer("127.0.0.1", kPeerPort);
        CHECK(bench.start(Bench::settings()));
        const SipHealth before = bench.sip.health();
        peer.send("127.0.0.1", kGatewayPort, request("INVITE", "3222222", "traffic1", 1, "application/sdp",
            offer(35090, "0", "a=rtpmap:0 PCMU/8000\r\n")));
        bench.turns(300);
        std::printf("  a call in: %s, then %s; %s\n", healthText(before), healthText(bench.sip.health()), bench.sip.status().c_str());
        CHECK(before == SipHealth::Pending);
        CHECK(bench.sip.health() == SipHealth::Ok);
        CHECK(bench.sip.status().find(", " + peerText + " sent INVITE (") != std::string::npos);
    }
    {
        Bench bench;
        bench.system.setDialplan({rule(DialRule::Match::Phone, DialRule::Target::Phone), rule(DialRule::Match::Any, DialRule::Target::Sip)});
        Udp peer("127.0.0.1", kPeerPort);           // takes the INVITE, never answers
        CHECK(bench.start(Bench::settings()));
        CHECK(bench.system.setup(bench.phone, "3222222", "3111111").ok());
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 40 * 50 && bench.sip.health() == SipHealth::Pending; i++) {
            bench.turns(20);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  a call out, no answer: %s after %.0f ms; %s\n", healthText(bench.sip.health()), ms, bench.sip.status().c_str());
        CHECK(bench.sip.health() == SipHealth::Failed);
        CHECK(bench.sip.status().find(", " + peerText + " did not answer INVITE (") != std::string::npos);
    }
}

static const char *healthText(SipHealth h)
{
    switch (h)
    {
    case SipHealth::Off: return "off";
    case SipHealth::Pending: return "pending";
    case SipHealth::Ok: return "ok";
    case SipHealth::Failed: return "failed";
    }
    return "?";
}

// The health: off before the start and after the stop; a trunk pending until its peer answers
// (404 too), failed when it does not; an account pending until registered, failed when refused;
// failed when the port cannot be had
static void testHealth()
{
    std::printf("health:\n");
    {
        Bench bench;
        Udp peer("127.0.0.1", kPeerPort);
        CHECK(bench.sip.health() == SipHealth::Off);
        SipSettings s = Bench::settings();
        s.keepAliveSeconds = 1;
        CHECK(bench.start(s));
        const SipHealth started = bench.sip.health();
        serve(peer, "OPTIONS", 200, "OK", 500);
        const SipHealth answered = bench.sip.health();
        const SipKeepAlive ka200 = bench.sip.lastKeepAlive();
        serve(peer, "OPTIONS", 404, "Not Found", 1200);
        const SipHealth answered404 = bench.sip.health();
        const SipKeepAlive ka404 = bench.sip.lastKeepAlive();
        serve(peer, "OPTIONS", 0, std::string(), 2200);
        const SipHealth silent = bench.sip.health();
        const SipKeepAlive kaNone = bench.sip.lastKeepAlive();
        bench.sip.stop();
        std::printf("  trunk: started %s, answered %s (%d %s), 404 %s (%d), silent %s (%d), stopped %s\n", healthText(started),
            healthText(answered), ka200.code, ka200.reason.c_str(), healthText(answered404), ka404.code, healthText(silent), kaNone.code,
            healthText(bench.sip.health()));
        CHECK(started == SipHealth::Pending);
        CHECK(answered == SipHealth::Ok && ka200.done && ka200.code == 200 && ka200.reason == "OK");
        CHECK(answered404 == SipHealth::Ok && ka404.code == 404);
        CHECK(silent == SipHealth::Failed && kaNone.done && kaNone.code == 0);
        CHECK(bench.sip.health() == SipHealth::Off);
    }
    for (const int code : {200, 403})
    {
        Bench bench;
        Udp peer("127.0.0.1", kPeerPort);
        SipSettings s = Bench::settings();
        s.mode = SipSettings::Mode::Account;
        s.user = "1000";
        CHECK(bench.start(s));
        const SipHealth started = bench.sip.health();
        const int registers = serve(peer, "REGISTER", code, code == 200 ? "OK" : "Forbidden", 500);
        std::printf("  account, REGISTER answered %d: started %s, then %s; %s\n", code, healthText(started),
            healthText(bench.sip.health()), bench.sip.status().c_str());
        CHECK(registers >= 1);
        CHECK(started == SipHealth::Pending);
        CHECK(bench.sip.health() == (code == 200 ? SipHealth::Ok : SipHealth::Failed));
    }
    {
        Bench bench;
        Udp taken("127.0.0.1", kGatewayPort);   // the SIP port is not free
        std::string error;
        CHECK(!bench.sip.start(Bench::settings(), error));
        std::printf("  port taken: %s (%s)\n", healthText(bench.sip.health()), error.c_str());
        CHECK(bench.sip.health() == SipHealth::Failed);
        bench.sip.stop();
        CHECK(bench.sip.health() == SipHealth::Off);
    }
}

// The SIP calls in progress: a call in counts while it rings and talks, not after
static void testActiveCalls()
{
    std::printf("active calls:\n");
    Bench bench;
    Udp peer("127.0.0.1", kPeerPort);
    CHECK(bench.start(Bench::settings()));
    const int before = bench.sip.activeCalls();
    int ringing = -1;
    CHECK(callIn(bench, peer, "active1", 35090, [&]() { ringing = bench.sip.activeCalls(); }));
    bench.turns(100);
    const int talking = bench.sip.activeCalls();
    bench.system.release(bench.phone.ref, Cause::Normal);
    bench.turns(300);
    std::printf("  before %d, ringing %d, talking %d, after %d\n", before, ringing, talking, bench.sip.activeCalls());
    CHECK(before == 0 && ringing == 1 && talking == 1);
    CHECK(bench.sip.activeCalls() == 0);
}

int main()
{
    testServerByName();
    testKeepAlive();
    testKeepAliveOff();
    testTraffic();
    testHealth();
    testActiveCalls();
    testStereoSkipped();
    testUriUser();
    testRtpSource();
    testRtpLatch();
    testStopReleases();
    testOwnerSilent();
    testStopDropsNotices();

    if (g_failures == 0) {
        std::printf("all sip peer tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
