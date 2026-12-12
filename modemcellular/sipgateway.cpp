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

#include "sipgateway.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#endif

#include <re.h>

#include "dsp/dv/dvdtmf.h"

#include "cellularsystem.h"
#include "mobileleg.h"

namespace modemcellular
{

namespace
{

std::string plText(const struct pl& p)
{
    return p.p ? std::string(p.p, p.l) : std::string();
}

// a number as the user part of a SIP URI: the characters RFC 3261 does not allow there as they
// are (its user = unreserved / user-unreserved / escaped) as %XX: "#31#3111111" -> "%2331%233111111"
std::string uriUser(const std::string& user)
{
    static const char kHex[] = "0123456789ABCDEF";
    static const char kAllowed[] = "-_.!~*'()&=+$,;?/";
    std::string out;
    for (const char ch : user)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        const bool alnum = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (alnum || (c != 0 && std::strchr(kAllowed, c)))
        {
            out += ch;
        }
        else
        {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0x0f];
        }
    }
    return out;
}

// the user part of a SIP URI as its characters: %XX unescaped ("%2331%23" -> "#31#")
std::string userText(const std::string& user)
{
    auto hex = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    std::string out;
    for (size_t i = 0; i < user.size(); i++)
    {
        if (user[i] == '%' && i + 2 < user.size() && hex(user[i + 1]) >= 0 && hex(user[i + 2]) >= 0)
        {
            out += static_cast<char>(hex(user[i + 1]) * 16 + hex(user[i + 2]));
            i += 2;
        }
        else
        {
            out += user[i];
        }
    }
    return out;
}

std::string userText(const struct pl& p)
{
    return userText(plText(p));
}

std::string saText(const struct sa& sa, bool withPort)
{
    char buf[64] = {0};
    sa_ntop(&sa, buf, sizeof(buf));
    return withPort ? std::string(buf) + ":" + std::to_string(sa_port(&sa)) : std::string(buf);
}

// "host[:port]" as host and port (0: none)
void splitHost(const std::string& text, std::string& host, int& port)
{
    const size_t colon = text.rfind(':');
    if (colon != std::string::npos && text.find(':') == colon)
    {
        host = text.substr(0, colon);
        port = std::atoi(text.substr(colon + 1).c_str());
    }
    else
    {
        host = text;
        port = 0;
    }
}

Cause causeOfCode(uint16_t code)
{
    switch (code)
    {
    case 486:
    case 600:
        return Cause::Busy;
    case 404:
    case 410:
    case 484:
    case 604:
        return Cause::InvalidNumber;
    case 408:
    case 480:
    case 487:
    case 603:
        return Cause::OutOfOrder;
    default:
        return Cause::TempFail;
    }
}

void codeOfCause(Cause cause, uint16_t& code, const char *&reason)
{
    switch (cause)
    {
    case Cause::Busy:
        code = 486;
        reason = "Busy Here";
        break;
    case Cause::InvalidNumber:
        code = 404;
        reason = "Not Found";
        break;
    case Cause::NoChannel:
    case Cause::TempFail:
        code = 503;
        reason = "Service Unavailable";
        break;
    case Cause::OutOfOrder:
    case Cause::Normal:
        code = 480;
        reason = "Temporarily Unavailable";
        break;
    }
}

const char *causeText(Cause cause)
{
    switch (cause)
    {
    case Cause::Normal: return "normal";
    case Cause::Busy: return "busy";
    case Cause::NoChannel: return "no channel";
    case Cause::OutOfOrder: return "not reachable";
    case Cause::InvalidNumber: return "unknown number";
    case Cause::TempFail: return "temporary failure";
    }
    return "?";
}

// the speech that may wait between the SIP thread and the owner's: above it the oldest goes
constexpr size_t kMaxWaiting = 4000;        // 500 ms
constexpr size_t kPrime = 2 * kAudioFrameSamples;
constexpr int kKeyEventFrames = 5;          // a key out as an event of 100 ms

// a short message or a call that came in: waiting for the owner, taken by it, or refused by the
// SIP thread
constexpr int kWaiting = 0;
constexpr int kTaken = 1;
constexpr int kRefused = 2;

// The owner runs while it pumps (each block of a network's audio, tens of ms): without a pump for
// this long what needs it is refused (503), not left waiting
constexpr int64_t kOwnerSilenceMs = 1000;
// the work that may wait for the owner: above it what comes in is refused (503)
constexpr size_t kMaxOps = 1000;

// a time of the system clock as the local "13:42:10"
std::string clockText(std::chrono::system_clock::time_point at)
{
    const std::time_t t = std::chrono::system_clock::to_time_t(at);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[16];
    std::strftime(text, sizeof(text), "%H:%M:%S", &local);
    return text;
}

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

struct SipGateway::Impl
{
    // what the legs and the owner hand to the SIP thread
    struct Command
    {
        enum Kind
        {
            Setup,          // a call of a network out by SIP
            Alerting,
            Answer,
            Release,
            Failed,
            SetupDone,      // the owner placed an incoming call in a network (or could not)
            Message,        // a short message of a network's phone out by SIP
            MessageDone,    // the owner's answer to a message that came in
            RemoveNetwork,
            Stop
        };
        Kind kind = Stop;
        int network = 0;
        CallRef ref = 0;
        std::string caller;
        std::string dialled;
        Cause cause = Cause::Normal;
        int call = 0;       // SetupDone: the SIP call; MessageDone: the message
        bool ok = false;    // SetupDone
        std::string text;   // Message: the text (UTF-8); MessageDone: the reason of the answer
        int code = 0;       // MessageDone: the SIP status of the answer
    };

    // a short message that came in, until the owner's answer goes out: its server transaction
    // (holds the request, takes its repeats)
    struct InMessage
    {
        const struct sip_msg *msg = nullptr;
        struct sip_strans *st = nullptr;
        std::string peer;                   // for the log: "615 -> 3726136"
        // who answers it: the owner (taken: it delivers it) or the SIP thread (refused before the
        // owner took it: the owner leaves it)
        std::shared_ptr<std::atomic<int>> state = std::make_shared<std::atomic<int>>(kWaiting);
    };

    // a short message going out, until its final answer
    struct OutMessage
    {
        Impl *impl = nullptr;
        int id = 0;
        int network = 0;
        std::string peer;
        std::string body;
        struct sip_dialog *dlg = nullptr;
        struct sip_auth *auth = nullptr;
        struct sip_request *req = nullptr;
        struct sip_loopstate ls{};
    };

    // The speech of a call between the SIP thread (RTP) and the owner's thread (pump: the router)
    struct Speech
    {
        std::mutex mutex;
        int network = 0;
        CallRef ref = 0;
        bool flowing = false;           // answered: speech both ways
        std::deque<float> in;           // from SIP, to the network
        std::deque<float> out;          // from the network, to SIP
    };

    // The leg of one network on its router: the router's calls (in the owner's thread) go to the
    // SIP thread.
    class Leg : public MobileLeg
    {
    public:
        Leg(Impl& impl, int network, CellularSystem& system) : m_impl(impl), m_network(network), m_system(system) {}

        void setup(CallRef callref, const std::string& callerId, NumberType, const std::string& dialed) override
        {
            Command c;
            c.kind = Command::Setup;
            c.network = m_network;
            c.ref = callref;
            c.caller = callerId;
            c.dialled = dialed;
            // not running: the call cannot go out
            if (!m_impl.post(c)) {
                m_system.release(callref, Cause::TempFail);
            }
        }
        void proceeding(CallRef) override {}
        void alerting(CallRef callref) override { m_impl.post(notice(Command::Alerting, callref, Cause::Normal)); }
        void answer(CallRef callref) override { m_impl.post(notice(Command::Answer, callref, Cause::Normal)); }
        void release(CallRef callref, Cause cause) override { m_impl.post(notice(Command::Release, callref, cause)); }
        void failed(CallRef callref, Cause cause) override { m_impl.post(notice(Command::Failed, callref, cause)); }
        bool numberBusyInCall() const override { return false; }

    private:
        Command notice(Command::Kind kind, CallRef ref, Cause cause) const
        {
            Command c;
            c.kind = kind;
            c.network = m_network;
            c.ref = ref;
            c.cause = cause;
            return c;
        }
        Impl& m_impl;
        int m_network;
        CellularSystem& m_system;
    };

    struct Network
    {
        CellularSystem *system = nullptr;
        std::unique_ptr<Leg> leg;
    };

    struct Call
    {
        Impl *impl = nullptr;
        int id = 0;
        int network = 0;
        CallRef ref = 0;
        bool outgoing = false;
        bool placing = false;               // incoming: the owner places it in a network (no ref yet)
        // placing: who decides it, the owner (taken: it places it) or the SIP thread (refused
        // before the owner took it: the owner leaves it)
        std::shared_ptr<std::atomic<int>> placingState = std::make_shared<std::atomic<int>>(kWaiting);
        std::string peer;                   // for the log: "+441234 -> 3222222"
        struct sipsess *sess = nullptr;
        struct sdp_session *sdp = nullptr;
        struct sdp_media *sdpMedia = nullptr;
        struct rtp_sock *rtp = nullptr;
        struct telev *telev = nullptr;
        bool alerted = false;
        bool media = false;                 // speech flows (answered)
        bool ended = false;
        bool primed = false;                // enough of the network's speech waits to send on
        sipaudio::Codec txCodec = sipaudio::Codec::Pcmu;
        int txPt = 0;
        std::map<int, sipaudio::Codec> rxCodecs;    // by payload type
        int eventPt = -1;
        int lastEvent = -1;
        // touch tones in the network's speech (a phone's keys) go out as events too (RFC 4733),
        // when the far end takes them: a PBX set to events does not listen for tones in the speech
        bool eventOut = false;
        DVDTMF::Detector keyDetector{8000};
        std::deque<char> keysOut;
        int keyEvent = -1;                  // the event going out, -1: none
        int keyFrames = 0;                  // frames of it sent
        uint32_t keyTimestamp = 0;          // of its start
        struct sa remote;                   // our RTP goes there, its RTP is taken from there once latched
        struct sa described;                // the address in the far end's description
        bool latched = false;               // its first packet came (from described's address)
        struct sa signal;                   // where its SIP comes from (the INVITE's source; out: the server)
        bool heard = false;                 // out: the far end answered something
        uint32_t timestamp = 0;
        bool marker = true;
        uint64_t starved = 0;               // frames sent as silence: the network's speech was late
        sipaudio::JitterBuffer jitter;
        sipaudio::ToneInserter tones;
        std::shared_ptr<Speech> speech;
    };

    // the timers are cancelled when a start fails before they are set up: initialised here
    explicit Impl(SipGateway::EventHandler& events) : m_events(events)
    {
        tmr_init(&m_tick);
        tmr_init(&m_guard);
        tmr_init(&m_keepAlive);
    }

    // ---- any thread ----

    bool post(const Command& command)
    {
        std::lock_guard<std::mutex> lock(m_postMutex);
        if (!m_mq) {
            return false;
        }
        Command *c = new Command(command);
        if (mqueue_push(m_mq, 0, c) != 0)
        {
            delete c;
            return false;
        }
        return true;
    }

    // work for the owner's thread (the next pump)
    void toOwner(std::function<void()> work)
    {
        std::lock_guard<std::mutex> lock(m_opsMutex);
        m_ops.push_back(std::move(work));
    }

    // the owner pumped lately
    bool ownerRuns() const
    {
        const int64_t pumped = m_pumpedAt.load();
        return pumped != 0 && nowMs() - pumped <= kOwnerSilenceMs;
    }

    // what comes in for the owner may wait for it: it runs, and not too much waits already
    bool ownerTakes()
    {
        if (!ownerRuns()) {
            return false;
        }
        std::lock_guard<std::mutex> lock(m_opsMutex);
        return m_ops.size() < kMaxOps;
    }

    void event(int network, const std::string& text)
    {
        if (m_events) {
            m_events(network, text);
        }
    }

    void setStatus(const std::string& status)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (status == m_status) {
                return;
            }
            m_status = status;
        }
        event(0, "SIP: " + status);
    }

    // ---- the owner's thread ----

    CellularSystem *systemOf(int network, Leg **leg = nullptr)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_networks.find(network);
        if (it == m_networks.end()) {
            return nullptr;
        }
        if (leg) {
            *leg = it->second.leg.get();
        }
        return it->second.system;
    }

    void pump(int network, int count)
    {
        m_pumpedAt = nowMs();
        std::deque<std::function<void()>> ops;
        {
            std::lock_guard<std::mutex> lock(m_opsMutex);
            ops.swap(m_ops);
        }
        for (std::function<void()>& op : ops) {
            op();
        }
        CellularSystem *system = systemOf(network);
        if (!system || count <= 0) {
            return;
        }
        std::vector<std::shared_ptr<Speech>> speeches;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& s : m_speeches) {
                speeches.push_back(s.second);
            }
        }
        std::vector<float> buffer(static_cast<size_t>(count));
        for (const std::shared_ptr<Speech>& s : speeches)
        {
            CallRef ref;
            {
                std::lock_guard<std::mutex> lock(s->mutex);
                if (s->network != network || !s->flowing || s->ref == 0) {
                    continue;
                }
                ref = s->ref;
                // from SIP: what waits, silence for the rest
                const size_t take = std::min(s->in.size(), buffer.size());
                std::copy(s->in.begin(), s->in.begin() + static_cast<long>(take), buffer.begin());
                std::fill(buffer.begin() + static_cast<long>(take), buffer.end(), 0.0f);
                s->in.erase(s->in.begin(), s->in.begin() + static_cast<long>(take));
            }
            system->audioFromMobile(ref, buffer.data(), count);
            system->audioToMobile(ref, buffer.data(), count);
            std::lock_guard<std::mutex> lock(s->mutex);
            s->out.insert(s->out.end(), buffer.begin(), buffer.end());
            while (s->out.size() > kMaxWaiting) {
                s->out.pop_front();
            }
        }
    }

    // ---- the SIP thread ----

    void run()
    {
        std::string error;
        if (!open(error))
        {
            close();
            std::lock_guard<std::mutex> lock(m_readyMutex);
            m_startError = error.empty() ? "cannot start" : error;
            m_ready = true;
            m_readyChanged.notify_all();
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_readyMutex);
            m_ready = true;
            m_readyChanged.notify_all();
        }
        // the server (a name is looked up in the loop) and the registration, after the start
        findServer();
        re_main(nullptr);
        // after the stop: commands still queued are dropped
        {
            std::lock_guard<std::mutex> lock(m_postMutex);
            m_closing = m_mq;
            m_mq = nullptr;
        }
        close();
    }

    bool open(std::string& error)
    {
        if (libre_init() != 0)
        {
            error = "the SIP library does not start";
            return false;
        }
        m_libre = true;
        if (mqueue_alloc(&m_mq, onCommand, this) != 0)
        {
            error = "no queue";
            return false;
        }

        // the local address: the one given, the one routed to a server given by its address, else
        // the system's default (a server by name is resolved after the start)
        std::string host;
        int port;
        splitHost(m_settings.server, host, port);
        struct sa literal;
        const bool serverLiteral = !host.empty() && sa_set_str(&literal, host.c_str(), static_cast<uint16_t>(port ? port : 5060)) == 0;
        if (!m_settings.localAddress.empty())
        {
            if (sa_set_str(&m_laddr, m_settings.localAddress.c_str(), 0) != 0)
            {
                error = "not an address: " + m_settings.localAddress;
                return false;
            }
        }
        else if (!(serverLiteral && net_dst_source_addr_get(&literal, &m_laddr) == 0)
            && net_default_source_addr_get(AF_INET, &m_laddr) != 0)
        {
            error = "no local address";
            return false;
        }

        // the name servers, for servers given by name (SRV, NAPTR)
        char domain[256] = {0};
        struct sa servers[4];
        uint32_t count = 4;
        if (dns_srv_get(domain, sizeof(domain), servers, &count) == 0 && count > 0) {
            dnsc_alloc(&m_dnsc, nullptr, servers, count);
        }
        if (sip_alloc(&m_sip, m_dnsc, 32, 32, 32, "SDRangel", onExit, this) != 0)
        {
            error = "no SIP stack";
            return false;
        }
        struct sa local = m_laddr;
        sa_set_port(&local, static_cast<uint16_t>(std::max(0, m_settings.localPort)));
        int err = sip_transp_add(m_sip, SIP_TRANSP_UDP, &local);
        if (err != 0)
        {
            char e[64];
            error = "cannot listen on " + saText(local, true) + ": " + str_error(err, e, sizeof(e));
            return false;
        }
        sip_transp_laddr(m_sip, &local, SIP_TRANSP_UDP, nullptr);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_localText = saText(local, false);
            m_localPort = sa_port(&local);
        }
        if (sipsess_listen(&m_sock, m_sip, 32, onInvite, this) != 0 || sip_listen(&m_lsnr, m_sip, true, onRequest, this) != 0)
        {
            error = "cannot take calls";
            return false;
        }
        setStatus("listening on " + saText(local, true));

        tmr_init(&m_tick);
        tmr_init(&m_guard);
        tmr_init(&m_keepAlive);
        m_tickStart = std::chrono::steady_clock::now();
        m_frames = 0;
        tmr_start(&m_tick, 10, onTick, this);
        return true;
    }

    // The server's address: an address as it is; a name by the name servers (the stack's DNS
    // client, as the SIP requests find it), A then AAAA. The query runs in this thread's loop: a
    // name server that does not answer holds nothing, and the stop cancels it.
    void findServer()
    {
        std::string host;
        int port;
        splitHost(m_settings.server, host, port);
        if (host.empty()) {
            return;
        }
        m_serverPort = port ? port : 5060;
        if (sa_set_str(&m_serverAddress, host.c_str(), static_cast<uint16_t>(m_serverPort)) == 0)
        {
            serverFound();
            return;
        }
        m_serverName = host;
        if (!m_dnsc || dnsc_query(&m_serverQuery, m_dnsc, host.c_str(), DNS_TYPE_A, DNS_CLASS_IN, true, onServerFound, this) != 0) {
            serverNotFound(host);
        }
    }

    static void onServerFound(int err, const struct dnshdr *, struct list *ansl, struct list *, struct list *, void *arg)
    {
        Impl& impl = *static_cast<Impl *>(arg);
        if (impl.m_stopping) {
            return;
        }
        const char *name = impl.m_serverName.c_str();
        struct dnsrr *a = err ? nullptr : dns_rrlist_find(ansl, name, DNS_TYPE_A, DNS_CLASS_IN, true);
        struct dnsrr *aaaa = err ? nullptr : dns_rrlist_find(ansl, name, DNS_TYPE_AAAA, DNS_CLASS_IN, true);
        if (a) {
            sa_set_in(&impl.m_serverAddress, a->rdata.a.addr, static_cast<uint16_t>(impl.m_serverPort));
        } else if (aaaa) {
            sa_set_in6(&impl.m_serverAddress, aaaa->rdata.aaaa.addr, static_cast<uint16_t>(impl.m_serverPort));
        }
        if (a || aaaa)
        {
            impl.serverFound();
            return;
        }
        // no IPv4 address: an IPv6 one, then none
        if (!impl.m_triedAaaa)
        {
            impl.m_triedAaaa = true;
            if (dnsc_query(&impl.m_serverQuery, impl.m_dnsc, name, DNS_TYPE_AAAA, DNS_CLASS_IN, true, onServerFound, arg) == 0) {
                return;
            }
        }
        impl.serverNotFound(impl.m_serverName);
    }

    // the server's address is known: the registration, the keep-alive
    void serverFound()
    {
        m_haveServer = true;
        registerAtServer();
        startKeepAlive();
    }

    // ---- keep-alive (a trunk's OPTIONS to its peer) ----

    void startKeepAlive()
    {
        if (m_settings.mode != SipSettings::Mode::Trunk || m_settings.keepAliveSeconds <= 0 || !m_haveServer) {
            return;
        }
        const std::string peer = "sip:" + m_settings.server;
        const std::string from = "sip:" + uriUser(m_settings.user.empty() ? std::string("keepalive") : m_settings.user) + "@"
            + saText(m_laddr, false);
        if (sip_dialog_alloc(&m_keepAliveDialog, peer.c_str(), peer.c_str(), nullptr, from.c_str(), nullptr, 0) != 0) {
            return;
        }
        sendKeepAlive();
    }

    static void onKeepAliveTimer(void *arg)
    {
        static_cast<Impl *>(arg)->sendKeepAlive();
    }

    // the next OPTIONS; the one before still unanswered: the peer does not answer
    void sendKeepAlive()
    {
        if (m_keepAliveRequest)
        {
            m_keepAliveRequest = static_cast<struct sip_request *>(mem_deref(m_keepAliveRequest));
            keepAliveDone(nullptr);
        }
        sip_drequestf(&m_keepAliveRequest, m_sip, true, "OPTIONS", m_keepAliveDialog, 0, nullptr, nullptr, onKeepAlive, this,
            "Accept: application/sdp\r\nContent-Length: 0\r\n\r\n");
        tmr_start(&m_keepAlive, static_cast<uint64_t>(m_settings.keepAliveSeconds) * 1000, onKeepAliveTimer, this);
    }

    static void onKeepAlive(int err, const struct sip_msg *msg, void *arg)
    {
        Impl& impl = *static_cast<Impl *>(arg);
        if (!err && msg && msg->scode < 200) {
            return;
        }
        // the request is over (its transaction gone)
        impl.m_keepAliveRequest = nullptr;
        impl.keepAliveDone(err ? nullptr : msg);
    }

    // the latest word of the peer: it answered (ok) or it did not / it refused
    void peerSaid(bool ok)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_peerState = ok ? PeerState::Ok : PeerState::Failed;
    }

    void serverNotFound(const std::string& host)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverFailed = true;
        }
        setStatus("no server: cannot resolve " + host);
    }

    // Traffic tells how the peer is, keep-alive or not: a request of the peer (an allowed address)
    // or an answer of it to ours is "ok", none to ours "failed". The status says which and when
    // ("peer 192.0.2.7:5060 answered INVITE (180, 13:50:02)", "... sent MESSAGE (13:51:10)",
    // "... did not answer OPTIONS (13:52:00)"); the log when the health changes.
    void peerEvent(bool ok, const struct sa& from, const std::string& what)
    {
        const std::string text = ", peer " + saText(from, true) + " " + what;
        bool changed;
        std::string status;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const PeerState state = ok ? PeerState::Ok : PeerState::Failed;
            changed = state != m_peerState;
            m_peerState = state;
            m_peerText = text;
            status = m_status + m_peerText;
        }
        if (changed) {
            event(0, "SIP: " + status);
        }
    }

    // a request of the peer (method), from its address
    void peerSent(const struct sip_msg *msg)
    {
        if (msg && allowed(msg->src)) {
            peerEvent(true, msg->src, "sent " + plText(msg->met) + " (" + clockText(std::chrono::system_clock::now()) + ")");
        }
    }

    // a request of the peer seen only by its effect (a BYE, a CANCEL)
    void peerSent(const struct sa& from, const std::string& method)
    {
        peerEvent(true, from, "sent " + method + " (" + clockText(std::chrono::system_clock::now()) + ")");
    }

    // the peer's answer to our request (method)
    void peerAnswered(const std::string& method, const struct sip_msg *msg)
    {
        peerEvent(true, msg->src, "answered " + method + " (" + std::to_string(msg->scode) + ", "
            + clockText(std::chrono::system_clock::now()) + ")");
    }

    // no answer to our request (method): the transaction timed out, or it could not be sent
    void peerSilent(const std::string& method)
    {
        peerEvent(false, m_serverAddress, "did not answer " + method + " (" + clockText(std::chrono::system_clock::now()) + ")");
    }

    // the keep-alive's final answer (code), or none (0)
    void keepAliveDone(const struct sip_msg *msg)
    {
        if (msg) {
            peerAnswered("OPTIONS", msg);
        } else {
            peerSilent("OPTIONS");
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_keepAliveCode = msg ? msg->scode : 0;
        m_keepAliveReason = msg ? plText(msg->reason) : std::string();
        m_keepAliveAt = std::chrono::system_clock::now();
    }

    void stopKeepAlive()
    {
        tmr_cancel(&m_keepAlive);
        m_keepAliveRequest = static_cast<struct sip_request *>(mem_deref(m_keepAliveRequest));
        m_keepAliveDialog = static_cast<struct sip_dialog *>(mem_deref(m_keepAliveDialog));
    }

    void registerAtServer()
    {
        const bool account = m_settings.mode == SipSettings::Mode::Account;
        if ((account || m_settings.registerTrunk) && !m_settings.user.empty() && m_haveServer)
        {
            const std::string server = "sip:" + m_settings.server;
            const std::string aor = "sip:" + uriUser(m_settings.user) + "@" + m_settings.server;
            int err = sipreg_alloc(&m_reg, m_sip, server.c_str(), aor.c_str(),
                m_settings.displayName.empty() ? nullptr : m_settings.displayName.c_str(), aor.c_str(),
                static_cast<uint32_t>(std::max(60, m_settings.registerSeconds)), uriUser(m_settings.user).c_str(), nullptr, 0, 0,
                onAuth, this, false, onRegistered, this, nullptr, nullptr);
            if (err == 0) {
                err = sipreg_send(m_reg);
            }
            if (err != 0)
            {
                char e[64];
                peerSaid(false);
                setStatus(std::string("not registered: ") + str_error(err, e, sizeof(e)));
            }
            else
            {
                setStatus("registering at " + m_settings.server + " as " + m_settings.user);
            }
        }
    }

    void close()
    {
        tmr_cancel(&m_tick);
        tmr_cancel(&m_guard);
        stopKeepAlive();
        m_serverQuery = static_cast<struct dns_query *>(mem_deref(m_serverQuery));
        for (auto& c : m_calls) {
            freeCall(*c.second);
        }
        m_calls.clear();
        m_reg = static_cast<struct sipreg *>(mem_deref(m_reg));
        m_lsnr = static_cast<struct sip_lsnr *>(mem_deref(m_lsnr));
        if (m_sock) {
            sipsess_close_all(m_sock);
        }
        m_sock = static_cast<struct sipsess_sock *>(mem_deref(m_sock));
        if (m_sip) {
            sip_close(m_sip, true);
        }
        m_sip = static_cast<struct sip *>(mem_deref(m_sip));
        m_dnsc = static_cast<struct dnsc *>(mem_deref(m_dnsc));
        m_closing = static_cast<struct mqueue *>(mem_deref(m_closing));
        {
            std::lock_guard<std::mutex> lock(m_postMutex);
            m_mq = static_cast<struct mqueue *>(mem_deref(m_mq));
        }
        if (m_libre)
        {
            libre_close();
            m_libre = false;
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_callCount = 0;
        m_activeCalls = 0;
        m_speeches.clear();
    }

    static void onExit(void *)
    {
        re_cancel();
    }

    static void onGuard(void *)
    {
        re_cancel();
    }

    static void onCommand(int, void *data, void *arg)
    {
        std::unique_ptr<Command> command(static_cast<Command *>(data));
        static_cast<Impl *>(arg)->handle(*command);
    }

    Call *findCall(int network, CallRef ref)
    {
        for (auto& c : m_calls)
        {
            if (c.second->network == network && c.second->ref == ref && ref != 0 && !c.second->ended) {
                return c.second.get();
            }
        }
        return nullptr;
    }

    bool placing() const
    {
        for (const auto& c : m_calls)
        {
            if (c.second->placing && !c.second->ended) {
                return true;
            }
        }
        return false;
    }

    // the router of the network, in the owner's thread
    void routerRelease(int network, CallRef ref, Cause cause)
    {
        if (ref == 0) {
            return;
        }
        toOwner([this, network, ref, cause]() {
            if (CellularSystem *s = systemOf(network)) {
                s->release(ref, cause);
            }
        });
    }

    void handle(const Command& command)
    {
        switch (command.kind)
        {
        case Command::Setup:
            if (m_stopping || !callOut(command.network, command.ref, command.caller, command.dialled)) {
                routerRelease(command.network, command.ref, Cause::TempFail);
            }
            break;
        case Command::SetupDone:
            setupDone(command);
            break;
        case Command::Message:
            messageOut(command);
            break;
        case Command::MessageDone:
            messageAnswer(command.call, command.code, command.text);
            break;
        case Command::Alerting:
        case Command::Answer:
        case Command::Release:
        case Command::Failed:
        {
            Call *c = findCall(command.network, command.ref);
            if (!c)
            {
                // the router may tell before the owner's answer of a call coming in arrives
                if (placing()) {
                    m_pending.push_back(command);
                }
                break;
            }
            notice(*c, command);
            break;
        }
        case Command::RemoveNetwork:
            for (auto& c : m_calls)
            {
                if (c.second->network == command.network && !c.second->ended)
                {
                    hangUp(*c.second, Cause::TempFail);
                    endCall(*c.second, false, Cause::TempFail, "the network stopped");
                }
            }
            break;
        case Command::Stop:
            stopAll();
            break;
        }
    }

    // what the router says of a call
    void notice(Call& c, const Command& command)
    {
        switch (command.kind)
        {
        case Command::Alerting:
            if (!c.outgoing && c.sess && !c.alerted)
            {
                c.alerted = true;
                sipsess_progress(c.sess, 180, "Ringing", REL100_DISABLED, nullptr, nullptr);
            }
            break;
        case Command::Answer:
            if (!c.outgoing && c.sess && !c.media)
            {
                struct mbuf *desc = nullptr;
                if (sdp_encode(&desc, c.sdp, false) == 0 && sipsess_answer(c.sess, 200, "OK", desc, nullptr) == 0)
                {
                    startMedia(c);
                    event(c.network, "SIP: " + c.peer + ": answered (" + sipaudio::codecName(c.txCodec) + ")");
                }
                else
                {
                    endCall(c, true, Cause::TempFail, "the answer could not be sent");
                }
                mem_deref(desc);
            }
            break;
        case Command::Release:
        case Command::Failed:
        {
            // the router's side is done (release) or plays a tone (failed): no tone over SIP
            const bool done = command.kind == Command::Release;
            if (!done) {
                routerRelease(c.network, c.ref, Cause::Normal);
            }
            hangUp(c, command.cause);
            endCall(c, false, command.cause, std::string(done ? "released: " : "failed: ") + causeText(command.cause));
            break;
        }
        default:
            break;
        }
    }

    // the owner placed a call coming in (or could not): the call has its reference now, and what
    // the router said of it meanwhile is taken
    void setupDone(const Command& command)
    {
        const auto it = m_calls.find(command.call);
        if (it == m_calls.end() || it->second->ended)
        {
            // the caller gave up meanwhile
            if (command.ok) {
                routerRelease(command.network, command.ref, Cause::Normal);
            }
            return;
        }
        Call& c = *it->second;
        c.placing = false;
        if (!command.ok)
        {
            uint16_t code;
            const char *reason;
            codeOfCause(command.cause, code, reason);
            sipsess_reject(c.sess, code, reason, nullptr);
            endCall(c, false, command.cause, std::string("refused: ") + causeText(command.cause));
            return;
        }
        c.network = command.network;
        c.ref = command.ref;
        {
            std::lock_guard<std::mutex> lock(c.speech->mutex);
            c.speech->network = c.network;
            c.speech->ref = c.ref;
        }
        std::vector<Command> pending;
        pending.swap(m_pending);
        for (const Command& p : pending)
        {
            if (p.network == c.network && p.ref == c.ref)
            {
                if (!c.ended) {
                    notice(c, p);
                }
            }
            else if (placing())
            {
                m_pending.push_back(p);
            }
        }
    }

    // the SIP side of a call ends: a call not answered is refused with the code of the cause, an
    // answered one hangs up (BYE), one placed by us not yet answered is cancelled
    void hangUp(Call& c, Cause cause)
    {
        if (!c.sess) {
            return;
        }
        if (!c.outgoing && !c.media)
        {
            uint16_t code;
            const char *reason;
            codeOfCause(cause, code, reason);
            sipsess_reject(c.sess, code, reason, nullptr);
        }
        // the session itself goes with the call: BYE or CANCEL from its destructor
    }

    // the call is over: the router is told (tellRouter) and the call is freed on the next tick
    void endCall(Call& c, bool tellRouter, Cause cause, const std::string& why)
    {
        if (c.ended) {
            return;
        }
        c.ended = true;
        if (tellRouter) {
            routerRelease(c.network, c.ref, cause);
        }
        {
            std::lock_guard<std::mutex> lock(c.speech->mutex);
            c.speech->flowing = false;
        }
        // how the speech came: samples missing, packets late, samples dropped
        std::string speech;
        if (c.media)
        {
            speech = " (speech in: " + std::to_string(c.jitter.lost()) + " samples missing, " + std::to_string(c.jitter.late())
                + " packets late, " + std::to_string(c.jitter.dropped()) + " samples dropped, " + std::to_string(c.jitter.underruns())
                + " times run dry; speech out: " + std::to_string(c.starved) + " frames late)";
        }
        event(c.network, "SIP: " + c.peer + ": " + why + speech);
        m_dead.push_back(c.id);
    }

    void freeCall(Call& c)
    {
        c.sess = static_cast<struct sipsess *>(mem_deref(c.sess));
        c.rtp = static_cast<struct rtp_sock *>(mem_deref(c.rtp));
        c.sdpMedia = nullptr;
        c.sdp = static_cast<struct sdp_session *>(mem_deref(c.sdp));
        c.telev = static_cast<struct telev *>(mem_deref(c.telev));
        std::lock_guard<std::mutex> lock(m_mutex);
        m_speeches.erase(c.id);
    }

    void freeDead()
    {
        for (int id : m_dead)
        {
            const auto it = m_calls.find(id);
            if (it != m_calls.end())
            {
                freeCall(*it->second);
                m_calls.erase(it);
            }
        }
        m_dead.clear();
    }

    void stopAll()
    {
        m_stopping = true;
        // the server's name not found yet: not waited for
        m_serverQuery = static_cast<struct dns_query *>(mem_deref(m_serverQuery));
        for (auto& c : m_calls)
        {
            // a call the owner has not placed yet is not placed
            c.second->placingState->store(kRefused);
            if (!c.second->ended)
            {
                hangUp(*c.second, Cause::TempFail);
                endCall(*c.second, true, Cause::TempFail, "SIP stopped");
            }
        }
        freeDead();
        // messages: those waiting for the owner are refused, those going out are given up
        std::vector<int> waiting;
        for (const auto& m : m_inMessages)
        {
            m.second.state->store(kRefused);
            waiting.push_back(m.first);
        }
        for (int id : waiting) {
            messageAnswer(id, 503, "Service Unavailable");
        }
        for (auto& m : m_outMessages) {
            freeOut(*m.second);
        }
        m_outMessages.clear();
        stopKeepAlive();
        // unregister (the destructor sends it): the BYEs and the REGISTER go out at once; their
        // answers are waited for at most 0.5 s
        m_reg = static_cast<struct sipreg *>(mem_deref(m_reg));
        tmr_start(&m_guard, 500, onGuard, this);
        if (m_sock) {
            sipsess_close_all(m_sock);
        }
        sip_close(m_sip, false);
    }

    std::unique_ptr<Call> newCall(int network, bool outgoing, const std::string& peer)
    {
        std::unique_ptr<Call> call(new Call());
        call->impl = this;
        call->id = m_nextId++;
        call->network = network;
        call->outgoing = outgoing;
        call->peer = peer;
        call->speech = std::make_shared<Speech>();
        call->speech->network = network;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_speeches[call->id] = call->speech;
        return call;
    }

    // ---- media ----

    void addFormats(struct sdp_media *m)
    {
        for (sipaudio::Codec codec : m_settings.codecs)
        {
            const int pt = codec == sipaudio::Codec::L16 ? m_settings.l16PayloadType : sipaudio::staticPayloadType(codec);
            sdp_format_add(nullptr, m, false, std::to_string(pt).c_str(), sipaudio::codecName(codec), 8000, 1, nullptr, nullptr,
                nullptr, false, nullptr);
        }
        sdp_format_add(nullptr, m, false, std::to_string(m_settings.eventPayloadType).c_str(), "telephone-event", 8000, 1, nullptr, nullptr,
            nullptr, false, "0-15");
        sdp_media_set_lattr(m, true, "ptime", "20");
    }

    // The far end's format of a codec: one the stack matched to ours (supported), 8 kHz, one
    // channel. The stack matches a static payload type by its number alone, so "0 PCMU/8000/2"
    // would pass as PCMU without the channel count here.
    static const struct sdp_format *remoteFormat(const struct sdp_media *m, const char *name)
    {
        if (!m || sdp_media_rport(m) == 0) {
            return nullptr;
        }
        return sdp_media_format_apply(m, false, nullptr, -1, name, 8000, 1,
            [](struct sdp_format *f, void *) { return f->sup; }, nullptr);
    }

    // after the far end's description: the codec to send (ours first, as the far end has it, with
    // its payload type), the payload types to receive, the touch tone events, its address
    // The far end's description (an offer, an answer, a new offer in the call): the codecs both
    // have, ours first. A description with none changes nothing (the call goes on as it was).
    bool negotiate(Call& c)
    {
        std::map<int, sipaudio::Codec> rx;
        bool chosen = false;
        sipaudio::Codec txCodec = c.txCodec;
        int txPt = c.txPt;
        for (sipaudio::Codec codec : m_settings.codecs)
        {
            const struct sdp_format *f = remoteFormat(c.sdpMedia, sipaudio::codecName(codec));
            if (!f) {
                continue;
            }
            const int pt = std::atoi(f->id);
            rx[pt] = codec;
            const int ours = codec == sipaudio::Codec::L16 ? m_settings.l16PayloadType : sipaudio::staticPayloadType(codec);
            rx[ours] = codec;
            if (!chosen)
            {
                txCodec = codec;
                txPt = pt;
                chosen = true;
            }
        }
        if (!chosen) {
            return false;
        }
        c.rxCodecs = rx;
        c.txCodec = txCodec;
        c.txPt = txPt;
        const struct sdp_format *e = sdp_media_rformat(c.sdpMedia, "telephone-event");
        c.eventPt = e ? std::atoi(e->id) : m_settings.eventPayloadType;
        c.eventOut = e != nullptr;
        // the address it describes; a new one (the media moved: a bridge, a transfer) is taken
        // again even after the first packets fixed where they come from (behind a NAT)
        const struct sa *raddr = sdp_media_raddr(c.sdpMedia);
        if (raddr && sa_isset(raddr, SA_ALL) && (!c.latched || !sa_cmp(raddr, &c.described, SA_ALL)))
        {
            c.remote = *raddr;
            c.latched = false;
        }
        if (raddr) {
            c.described = *raddr;
        }
        return true;
    }

    bool openMedia(Call& c)
    {
        if (rtp_listen(&c.rtp, IPPROTO_UDP, &m_laddr, static_cast<uint16_t>(m_settings.rtpPortMin),
                static_cast<uint16_t>(m_settings.rtpPortMax), false, onRtp, nullptr, &c) != 0) {
            return false;
        }
        if (sdp_session_alloc(&c.sdp, &m_laddr) != 0) {
            return false;
        }
        if (sdp_media_add(&c.sdpMedia, c.sdp, "audio", sa_port(rtp_local(c.rtp)), "RTP/AVP") != 0) {
            return false;
        }
        addFormats(c.sdpMedia);
        telev_alloc(&c.telev, 20);
        return true;
    }

    void startMedia(Call& c)
    {
        c.media = true;
        c.jitter.reset();
        c.marker = true;
        c.primed = false;
        c.timestamp = static_cast<uint32_t>(rand_u32());
        std::lock_guard<std::mutex> lock(c.speech->mutex);
        c.speech->in.clear();
        c.speech->out.clear();
        c.speech->flowing = true;
    }

    static void onRtp(const struct sa *src, const struct rtp_header *hdr, struct mbuf *mb, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        if (c.ended || !src) {
            return;
        }
        // RTP from the far end only: anyone else who reaches the port would be heard, take our
        // speech (by sending first) or cut it (a new synchronisation source restarts the jitter
        // buffer). The far end is its description's address. Its first packet may come from
        // another port of that address (a NAT maps the port): that port is followed, once
        // (latching, RFC 7362, kept to the described address); then only that address and port
        // count (symmetric RTP, RFC 4961). A new description starts this again (negotiate).
        if (c.latched)
        {
            if (!sa_cmp(src, &c.remote, SA_ALL)) {
                return;
            }
        }
        else
        {
            if (!sa_isset(&c.described, SA_ADDR) || !sa_cmp(src, &c.described, SA_ADDR)) {
                return;
            }
            c.remote = *src;
            c.latched = true;
        }
        if (hdr->pt == c.eventPt && c.telev)
        {
            int ev = -1;
            bool end = false;
            if (telev_recv(c.telev, mb, &ev, &end) == 0)
            {
                if (!end && ev != c.lastEvent)
                {
                    const char key = sipaudio::dtmfKey(ev);
                    c.tones.key(key);
                    c.impl->event(c.network, std::string("SIP: ") + c.peer + ": touch tone " + key);
                }
                c.lastEvent = end ? -1 : ev;
            }
            return;
        }
        const auto codec = c.rxCodecs.find(hdr->pt);
        if (codec == c.rxCodecs.end()) {
            return;
        }
        float samples[960];
        const int n = sipaudio::decode(codec->second, mbuf_buf(mb), mbuf_get_left(mb), samples, 960);
        c.jitter.put(hdr->ts, hdr->ssrc, samples, n);
    }

    static void onTick(void *arg)
    {
        Impl& impl = *static_cast<Impl *>(arg);
        tmr_start(&impl.m_tick, 10, onTick, arg);
        impl.tick();
    }

    // the frames due by the steady clock since the start (no drift); far behind (the thread
    // stalled), it skips to now
    void tick()
    {
        freeDead();
        if (!ownerRuns()) {
            refuseWaiting();
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_callCount = static_cast<int>(m_calls.size());
            m_activeCalls = static_cast<int>(std::count_if(m_calls.begin(), m_calls.end(),
                [](const std::pair<const int, std::unique_ptr<Call>>& c) { return !c.second->ended; }));
        }
        const auto elapsed = std::chrono::steady_clock::now() - m_tickStart;
        const uint64_t due = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() / 20);
        if (due > m_frames + 25) {
            m_frames = due - 1;
        }
        while (m_frames < due)
        {
            frame();
            m_frames++;
        }
    }

    // The owner does not run (its networks stopped): the messages and calls that wait for it and
    // that it has not taken are refused (503); its work for them, done when it runs again, leaves them
    void refuseWaiting()
    {
        std::vector<int> refused;
        for (const auto& m : m_inMessages)
        {
            int waiting = kWaiting;
            if (m.second.state->compare_exchange_strong(waiting, kRefused)) {
                refused.push_back(m.first);
            }
        }
        for (int id : refused) {
            messageAnswer(id, 503, "Service Unavailable");
        }
        for (auto& entry : m_calls)
        {
            Call& c = *entry.second;
            int waiting = kWaiting;
            if (c.placing && !c.ended && c.placingState->compare_exchange_strong(waiting, kRefused))
            {
                sipsess_reject(c.sess, 503, "Service Unavailable", nullptr);
                endCall(c, false, Cause::TempFail, "refused: the network does not run");
            }
        }
    }

    // one frame of each call: what came by RTP to the network's side, what the network said out
    // by RTP (silence while it is late)
    void frame()
    {
        float in[kAudioFrameSamples];
        float out[kAudioFrameSamples];
        std::vector<uint8_t> payload;
        for (auto& entry : m_calls)
        {
            Call& c = *entry.second;
            if (c.ended || !c.media || !c.rtp) {
                continue;
            }
            c.jitter.get(in, kAudioFrameSamples);
            c.tones.add(in, kAudioFrameSamples);
            bool have = false;
            {
                std::lock_guard<std::mutex> lock(c.speech->mutex);
                c.speech->in.insert(c.speech->in.end(), in, in + kAudioFrameSamples);
                while (c.speech->in.size() > kMaxWaiting) {
                    c.speech->in.pop_front();
                }
                if (!c.primed && c.speech->out.size() >= kPrime) {
                    c.primed = true;
                }
                if (c.primed && c.speech->out.size() >= static_cast<size_t>(kAudioFrameSamples))
                {
                    std::copy(c.speech->out.begin(), c.speech->out.begin() + kAudioFrameSamples, out);
                    c.speech->out.erase(c.speech->out.begin(), c.speech->out.begin() + kAudioFrameSamples);
                    have = true;
                }
            }
            if (!have)
            {
                std::fill(out, out + kAudioFrameSamples, 0.0f);
                if (c.primed) {
                    c.starved++;
                }
            }
            if (!sa_isset(&c.remote, SA_ALL)) {
                continue;
            }
            sipaudio::encode(c.txCodec, out, kAudioFrameSamples, payload);
            struct mbuf *mb = mbuf_alloc(RTP_HEADER_SIZE + payload.size());
            if (!mb) {
                continue;
            }
            mb->pos = RTP_HEADER_SIZE;
            mbuf_write_mem(mb, payload.data(), payload.size());
            mb->pos = RTP_HEADER_SIZE;
            rtp_send(c.rtp, &c.remote, false, c.marker, static_cast<uint8_t>(c.txPt), c.timestamp, 0, mb);
            mem_deref(mb);
            c.marker = false;
            if (c.eventOut) {
                sendKeys(c, out);
            }
            c.timestamp += kAudioFrameSamples;
        }
    }

    // The keys in a frame of the network's speech, out as events: each key (known when its tone
    // ends) as an event of 100 ms, a packet per frame, the last one three times with the end bit.
    void sendKeys(Call& c, const float *speech)
    {
        std::vector<DVDTMF::Detector::Key> found;
        c.keyDetector.process(speech, kAudioFrameSamples, found);
        for (const DVDTMF::Detector::Key& k : found)
        {
            if (sipaudio::dtmfEvent(k.m_key) >= 0) {
                c.keysOut.push_back(k.m_key);
            }
        }
        if (c.keyEvent < 0)
        {
            if (c.keysOut.empty()) {
                return;
            }
            c.keyEvent = sipaudio::dtmfEvent(c.keysOut.front());
            c.keysOut.pop_front();
            c.keyFrames = 0;
            c.keyTimestamp = c.timestamp;
        }
        c.keyFrames++;
        const bool last = c.keyFrames >= kKeyEventFrames;
        const uint16_t duration = static_cast<uint16_t>(c.keyFrames * kAudioFrameSamples);
        for (int i = 0; i < (last ? 3 : 1); i++)
        {
            struct mbuf *mb = mbuf_alloc(RTP_HEADER_SIZE + 4);
            if (!mb) {
                break;
            }
            mb->pos = RTP_HEADER_SIZE;
            mbuf_write_u8(mb, static_cast<uint8_t>(c.keyEvent));
            mbuf_write_u8(mb, static_cast<uint8_t>((last ? 0x80 : 0x00) | 10));     // end bit, volume -10 dBm0
            mbuf_write_u16(mb, htons(duration));
            mb->pos = RTP_HEADER_SIZE;
            rtp_send(c.rtp, &c.remote, false, c.keyFrames == 1, static_cast<uint8_t>(c.eventPt), c.keyTimestamp, 0, mb);
            mem_deref(mb);
        }
        if (last) {
            c.keyEvent = -1;
        }
    }

    // ---- calls out ----

    bool callOut(int network, CallRef ref, const std::string& caller, const std::string& dialled)
    {
        if (!m_haveServer || dialled.empty())
        {
            event(network, "SIP: no server to call " + dialled + " at");
            return false;
        }
        std::unique_ptr<Call> call = newCall(network, true, (caller.empty() ? std::string("?") : caller) + " -> " + dialled);
        Call& c = *call;
        c.ref = ref;
        c.signal = m_serverAddress;
        {
            std::lock_guard<std::mutex> lock(c.speech->mutex);
            c.speech->ref = ref;
        }
        if (!openMedia(c))
        {
            freeCall(c);
            event(network, "SIP: " + c.peer + ": no RTP port");
            return false;
        }
        const bool account = m_settings.mode == SipSettings::Mode::Account;
        const std::string to = "sip:" + uriUser(dialled) + "@" + m_settings.server;
        // an account calls as itself; a trunk with the phone's number
        const std::string user = uriUser(account ? m_settings.user : (caller.empty() ? std::string("anonymous") : caller));
        const std::string domain = account ? m_settings.server : saText(m_laddr, false);
        const std::string from = "sip:" + user + "@" + domain;
        const std::string name = account ? m_settings.displayName : caller;
        char *callid = nullptr;
        str_x64dup(&callid, rand_u64());
        const int err = sipsess_connect(&c.sess, m_sock, to.c_str(), name.empty() ? nullptr : name.c_str(), from.c_str(), user.c_str(),
            nullptr, 0, "application/sdp", onAuth, this, false, callid, onOffer, onReoffer, onAnswer, onProgress, onEstablished,
            onInfo, nullptr, onClose, &c, nullptr);
        mem_deref(callid);
        if (err != 0)
        {
            char e[64];
            event(network, "SIP: " + c.peer + ": " + str_error(err, e, sizeof(e)));
            freeCall(c);
            return false;
        }
        event(network, "SIP: " + c.peer + ": calling " + to);
        m_calls[c.id] = std::move(call);
        return true;
    }

    static int onOffer(struct mbuf **descp, const struct sa *, const struct sa *, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        return sdp_encode(descp, c.sdp, true);
    }

    // a new offer in the call (re-INVITE): answered with what we have
    static int onReoffer(struct mbuf **descp, const struct sip_msg *msg, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        c.impl->peerSent(msg);
        if (mbuf_get_left(msg->mb))
        {
            const int err = sdp_decode(c.sdp, msg->mb, true);
            if (err != 0) {
                return err;
            }
            if (!c.impl->negotiate(c)) {
                return EPROTO;
            }
        }
        return sdp_encode(descp, c.sdp, !mbuf_get_left(msg->mb));
    }

    static int onAnswer(const struct sip_msg *msg, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        const int err = sdp_decode(c.sdp, msg->mb, false);
        if (err != 0) {
            return err;
        }
        if (!c.impl->negotiate(c))
        {
            c.impl->event(c.network, "SIP: " + c.peer + ": no common codec");
            return EPROTO;
        }
        return 0;
    }

    static void onProgress(const struct sip_msg *msg, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        c.heard = true;
        c.impl->peerAnswered("INVITE", msg);
        // 180 and 183 alike: the phone hears the ringback (no early media)
        if ((msg->scode == 180 || msg->scode == 183) && !c.alerted && !c.ended)
        {
            c.alerted = true;
            const int network = c.network;
            const CallRef ref = c.ref;
            Impl *impl = c.impl;
            impl->toOwner([impl, network, ref]() {
                if (CellularSystem *s = impl->systemOf(network)) {
                    s->alerting(ref);
                }
            });
            impl->event(c.network, "SIP: " + c.peer + ": " + std::to_string(msg->scode) + " " + plText(msg->reason));
        }
    }

    static void onEstablished(const struct sip_msg *msg, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        // out: the 200 of the far end; in: its ACK
        if (msg && c.outgoing)
        {
            c.heard = true;
            c.impl->peerAnswered("INVITE", msg);
        }
        else if (msg)
        {
            c.impl->peerSent(msg);
        }
        if (c.ended || c.media || !c.outgoing) {
            return;
        }
        c.impl->startMedia(c);
        const int network = c.network;
        const CallRef ref = c.ref;
        Impl *impl = c.impl;
        impl->toOwner([impl, network, ref]() {
            if (CellularSystem *s = impl->systemOf(network)) {
                s->answer(ref);
            }
        });
        impl->event(c.network, "SIP: " + c.peer + ": answered (" + sipaudio::codecName(c.txCodec) + ")");
    }

    // touch tones as SIP INFO (application/dtmf-relay "Signal=5", application/dtmf "5")
    static void onInfo(struct sip *sip, const struct sip_msg *msg, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        c.impl->peerSent(msg);
        const std::string body = mbuf_get_left(msg->mb) ? std::string(reinterpret_cast<const char *>(mbuf_buf(msg->mb)), mbuf_get_left(msg->mb)) : std::string();
        char key = 0;
        const size_t signal = body.find("Signal=");
        if (signal != std::string::npos && signal + 7 < body.size()) {
            key = body[signal + 7];
        } else if (!body.empty()) {
            key = body[0];
        }
        double low, high;
        if (key && sipaudio::dtmfFrequencies(key, low, high) && !c.ended)
        {
            c.tones.key(key);
            c.impl->event(c.network, std::string("SIP: ") + c.peer + ": touch tone " + key + " (INFO)");
        }
        sip_reply(sip, msg, 200, "OK");
    }

    static void onClose(int err, const struct sip_msg *msg, void *arg)
    {
        Call& c = *static_cast<Call *>(arg);
        if (c.ended) {
            return;
        }
        // what it tells of the peer: its BYE or CANCEL; its refusal of our call; or no answer at all
        if (err == ECONNRESET && msg) {
            c.impl->peerSent(msg);
        } else if (err == ECONNRESET) {
            c.impl->peerSent(c.signal, "BYE");
        } else if (c.outgoing && msg && msg->scode >= 300) {
            c.impl->peerAnswered("INVITE", msg);
        } else if (c.outgoing && !msg && err && !c.heard && !c.media) {
            c.impl->peerSilent("INVITE");
        }
        Cause cause = Cause::Normal;
        std::string why = "hung up";
        if (!c.media)
        {
            // not answered: the far end refused, or nothing answered
            cause = msg && msg->scode >= 300 ? causeOfCode(msg->scode) : (c.outgoing ? Cause::TempFail : Cause::Normal);
            char e[64];
            why = msg && msg->scode >= 300 ? std::to_string(msg->scode) + " " + plText(msg->reason)
                : std::string(c.outgoing ? "no answer: " : "cancelled: ") + str_error(err, e, sizeof(e));
        }
        c.impl->endCall(c, true, cause, why);
    }

    // ---- calls in ----

    static bool onRequest(const struct sip_msg *msg, void *arg)
    {
        Impl& impl = *static_cast<Impl *>(arg);
        impl.peerSent(msg);
        // a keep-alive of the peer (OPTIONS): we are here
        if (pl_strcmp(&msg->met, "OPTIONS") == 0)
        {
            sip_treply(nullptr, impl.m_sip, msg, 200, "OK");
            return true;
        }
        if (pl_strcmp(&msg->met, "MESSAGE") == 0)
        {
            impl.messageIn(msg);
            return true;
        }
        if (pl_strcmp(&msg->met, "NOTIFY") == 0)
        {
            impl.notifyIn(msg);
            return true;
        }
        return false;
    }

    // ---- voice mail ----

    // A notice of waiting messages (RFC 3842, Event: message-summary) the server sends unasked (a
    // PBX: to the contact of a mailbox's user). The mailbox's number: an account's incoming number
    // (as its calls), a trunk's the request URI's user (with "number from To": To's), else the
    // Message-Account's. Answered at once; the owner gives it to the phone the dialplan takes the
    // number to.
    void notifyIn(const struct sip_msg *msg)
    {
        if (!allowed(msg->src))
        {
            event(0, "SIP: a notice from " + saText(msg->src, true) + " refused: not an allowed address");
            sip_treply(nullptr, m_sip, msg, 403, "Forbidden");
            return;
        }
        const struct sip_hdr *eventHeader = sip_msg_hdr(msg, SIP_HDR_EVENT);
        if (!eventHeader || pl_strncasecmp(&eventHeader->val, "message-summary", 15) != 0)
        {
            sip_treply(nullptr, m_sip, msg, 489, "Bad Event");
            return;
        }
        // no network on the air (none, or the owner does not run them): nobody to tell (the work
        // for the owner would wait without end)
        bool networks;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            networks = !m_networks.empty();
        }
        if (m_stopping || !networks || !ownerTakes())
        {
            sip_treply(nullptr, m_sip, msg, 503, "Service Unavailable");
            return;
        }
        sip_treply(nullptr, m_sip, msg, 200, "OK");
        const std::string body(reinterpret_cast<const char *>(mbuf_buf(msg->mb)), mbuf_get_left(msg->mb));
        bool waiting = false;
        int newCount = -1, oldCount = -1;
        std::string account;
        size_t at = 0;
        while (at < body.size())
        {
            size_t end = body.find('\n', at);
            if (end == std::string::npos) {
                end = body.size();
            }
            std::string line = body.substr(at, end - at);
            at = end + 1;
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            const size_t colon = line.find(':');
            if (colon == std::string::npos) {
                continue;
            }
            std::string name = line.substr(0, colon);
            std::string value = line.substr(colon + 1);
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            value.erase(0, value.find_first_not_of(" \t"));
            if (name == "messages-waiting")
            {
                waiting = value.compare(0, 3, "yes") == 0;
            }
            else if (name == "message-account")
            {
                // sip:3726136@host: the user
                const size_t from = value.find(':') == std::string::npos ? 0 : value.find(':') + 1;
                const size_t to = value.find('@', from);
                account = value.substr(from, to == std::string::npos ? std::string::npos : to - from);
            }
            else if (name == "voice-message")
            {
                // "2/8 (0/2)": new/old (urgent new/old)
                int n = 0, o = 0;
                if (std::sscanf(value.c_str(), "%d/%d", &n, &o) == 2)
                {
                    newCount = n;
                    oldCount = o;
                }
            }
        }
        // an account has one number for all that comes in (its calls, its messages)
        const bool isAccount = m_settings.mode == SipSettings::Mode::Account;
        std::string number = isAccount ? (m_settings.incomingNumber.empty() ? m_settings.user : m_settings.incomingNumber)
            : userText(m_settings.numberFromTo ? msg->to.uri.user : msg->uri.user);
        if (number.empty()) {
            number = userText(account);
        }
        if (number.empty())
        {
            event(0, "SIP: a voice mail notice without a number (no user in its request URI, no Message-Account)");
            return;
        }
        const int count = newCount >= 0 ? newCount : (waiting ? 1 : 0);
        event(0, "SIP: voice mail of " + number + ": " + (waiting ? "messages waiting" : "no messages waiting")
            + (newCount >= 0 ? " (" + std::to_string(newCount) + " new, " + std::to_string(oldCount) + " old)" : std::string()));
        toOwner([this, number, waiting, count]() {
            // not when SIP stops: the stop that runs what is left may run in another thread (a
            // gateway retired), or while the owner goes
            if (m_mwiHandler && !m_stopDrain) {
                m_mwiHandler(number, waiting, count);
            }
        });
    }

    // ---- short messages ----

    // A MESSAGE (RFC 3428) for a number: text/plain in UTF-8 (or US-ASCII, its subset). The owner
    // delivers it (its handler: a phone of a network, the text in the phone's character set); the
    // answer waits for it, the server transaction takes the request's repeats meanwhile.
    void messageIn(const struct sip_msg *msg)
    {
        if (!allowed(msg->src))
        {
            event(0, "SIP: a message from " + saText(msg->src, true) + " refused: not an allowed address");
            sip_treply(nullptr, m_sip, msg, 403, "Forbidden");
            return;
        }
        bool networks;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            networks = !m_networks.empty();
        }
        // nobody delivers it now: no network, no handler, or the owner does not run
        if (m_stopping || !networks || !m_messageHandler || !ownerTakes())
        {
            sip_treply(nullptr, m_sip, msg, 503, "Service Unavailable");
            return;
        }
        const bool account = m_settings.mode == SipSettings::Mode::Account;
        const std::string number = account ? (m_settings.incomingNumber.empty() ? m_settings.user : m_settings.incomingNumber)
            : userText(m_settings.numberFromTo ? msg->to.uri.user : msg->uri.user);
        const std::string from = userText(msg->from.uri.user);
        const std::string peer = (from.empty() ? std::string("?") : from) + " -> " + number;
        if (number.empty())
        {
            sip_treply(nullptr, m_sip, msg, 404, "Not Found");
            return;
        }
        struct pl charset;
        const bool text = msg_ctype_cmp(&msg->ctyp, "text", "plain");
        const bool utf8 = msg_param_decode(&msg->ctyp.params, "charset", &charset) != 0
            || pl_strcasecmp(&charset, "utf-8") == 0 || pl_strcasecmp(&charset, "us-ascii") == 0;
        if (!text || !utf8)
        {
            // "is typing" notices (RFC 3994) are refused without a line in the log
            if (!msg_ctype_cmp(&msg->ctyp, "application", "im-iscomposing+xml")) {
                event(0, "SIP: message " + peer + " refused: not plain text in UTF-8");
            }
            sip_replyf(m_sip, msg, 415, "Unsupported Media Type", "Accept: text/plain\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        const std::string body(reinterpret_cast<const char *>(mbuf_buf(msg->mb)), mbuf_get_left(msg->mb));
        InMessage m;
        if (sip_strans_alloc(&m.st, m_sip, msg, nullptr, nullptr) != 0)
        {
            sip_treply(nullptr, m_sip, msg, 500, "Server Internal Error");
            return;
        }
        m.msg = msg;                        // the transaction holds it
        m.peer = peer;
        const int id = m_nextId++;
        m_inMessages[id] = m;
        const std::shared_ptr<std::atomic<int>> state = m.state;
        toOwner([this, id, from, number, body, state]() {
            // refused meanwhile (SIP stopped): not delivered
            int waiting = kWaiting;
            if (!state->compare_exchange_strong(waiting, kTaken)) {
                return;
            }
            Command done;
            done.kind = Command::MessageDone;
            done.call = id;
            done.code = 503;
            done.text = "Service Unavailable";
            if (m_messageHandler) {
                done.code = m_messageHandler(from, number, body, done.text);
            }
            post(done);
        });
    }

    // the owner's answer to a message that came in
    void messageAnswer(int id, int code, const std::string& reason)
    {
        const auto it = m_inMessages.find(id);
        if (it == m_inMessages.end()) {
            return;
        }
        InMessage m = it->second;
        m_inMessages.erase(it);
        event(0, "SIP: message " + m.peer + ": " + std::to_string(code) + " " + reason);
        // a final answer: the transaction keeps itself for the request's repeats, then goes
        if (sip_treplyf(&m.st, nullptr, m_sip, m.msg, false, static_cast<uint16_t>(code), reason.c_str(), nullptr) != 0) {
            mem_deref(m.st);
        }
    }

    // a phone's message out: to the number at the server, from the phone's number (an account: as
    // itself), text/plain in UTF-8; a challenge of the server is answered as for calls
    void messageOut(const Command& command)
    {
        const std::string peer = (command.caller.empty() ? std::string("?") : command.caller) + " -> " + command.dialled;
        if (m_stopping || !m_haveServer || command.dialled.empty())
        {
            event(command.network, "SIP: message " + peer + ": not sent: no server");
            return;
        }
        const bool account = m_settings.mode == SipSettings::Mode::Account;
        const std::string to = "sip:" + uriUser(command.dialled) + "@" + m_settings.server;
        const std::string user = uriUser(account ? m_settings.user : (command.caller.empty() ? std::string("anonymous") : command.caller));
        const std::string domain = account ? m_settings.server : saText(m_laddr, false);
        const std::string from = "sip:" + user + "@" + domain;
        std::unique_ptr<OutMessage> m(new OutMessage());
        m->impl = this;
        m->id = m_nextId++;
        m->network = command.network;
        m->peer = peer;
        m->body = command.text;
        int err = sip_dialog_alloc(&m->dlg, to.c_str(), to.c_str(), nullptr, from.c_str(), nullptr, 0);
        err |= sip_auth_alloc(&m->auth, onAuth, this, false);
        if (err == 0) {
            err = sendOut(*m);
        }
        if (err != 0)
        {
            char e[64];
            event(command.network, "SIP: message " + peer + ": not sent: " + str_error(err, e, sizeof(e)));
            freeOut(*m);
            return;
        }
        event(command.network, "SIP: message " + peer + ": sent to " + to);
        m_outMessages[m->id] = std::move(m);
    }

    int sendOut(OutMessage& m)
    {
        return sip_drequestf(&m.req, m_sip, true, "MESSAGE", m.dlg, 0, m.auth, nullptr, onMessageResponse, &m,
            "Content-Type: text/plain;charset=UTF-8\r\nContent-Length: %zu\r\n\r\n%s", m.body.size(), m.body.c_str());
    }

    static void freeOut(OutMessage& m)
    {
        m.req = static_cast<struct sip_request *>(mem_deref(m.req));
        m.auth = static_cast<struct sip_auth *>(mem_deref(m.auth));
        m.dlg = static_cast<struct sip_dialog *>(mem_deref(m.dlg));
    }

    static void onMessageResponse(int err, const struct sip_msg *msg, void *arg)
    {
        OutMessage& m = *static_cast<OutMessage *>(arg);
        Impl& impl = *m.impl;
        if (!err && msg && msg->scode < 200) {
            return;
        }
        // the request is over (its transaction gone): sendOut() may make a new one
        m.req = nullptr;
        if (!err && msg) {
            impl.peerAnswered("MESSAGE", msg);
        } else {
            impl.peerSilent("MESSAGE");
        }
        if (!err && msg && (msg->scode == 401 || msg->scode == 407) && !sip_request_loops(&m.ls, msg->scode)
            && sip_auth_authenticate(m.auth, msg) == 0 && impl.sendOut(m) == 0) {
            return;
        }
        std::string result;
        if (err)
        {
            char e[64];
            result = std::string("not delivered: ") + str_error(err, e, sizeof(e));
        }
        else if (msg->scode < 300)
        {
            result = "taken: " + std::to_string(msg->scode) + " " + plText(msg->reason);
        }
        else
        {
            result = "not taken: " + std::to_string(msg->scode) + " " + plText(msg->reason);
        }
        impl.event(m.network, "SIP: message " + m.peer + ": " + result);
        const int id = m.id;
        freeOut(m);
        impl.m_outMessages.erase(id);
    }

    // calls are taken from the addresses given, else from the server only (an account's registrar
    // and proxy, a trunk's peer): a phone on the air is not paged for anyone who reaches the port
    bool allowed(const struct sa& source) const
    {
        if (m_settings.allowed.empty()) {
            return m_haveServer && sa_cmp(&source, &m_serverAddress, SA_ADDR);
        }
        for (const std::string& a : m_settings.allowed)
        {
            struct sa s;
            if (sa_set_str(&s, a.c_str(), 0) == 0 && sa_cmp(&source, &s, SA_ADDR)) {
                return true;
            }
        }
        return false;
    }

    static void onInvite(const struct sip_msg *msg, void *arg)
    {
        static_cast<Impl *>(arg)->invite(msg);
    }

    void invite(const struct sip_msg *msg)
    {
        peerSent(msg);
        if (!allowed(msg->src))
        {
            event(0, "SIP: a call from " + saText(msg->src, true) + " refused: not an allowed address");
            sip_treply(nullptr, m_sip, msg, 403, "Forbidden");
            return;
        }
        bool networks;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            networks = !m_networks.empty();
        }
        // nobody places it now: no network, or the owner does not run
        if (m_stopping || !networks || !ownerTakes())
        {
            sip_treply(nullptr, m_sip, msg, 503, "Service Unavailable");
            return;
        }
        const bool account = m_settings.mode == SipSettings::Mode::Account;
        const std::string number = account ? (m_settings.incomingNumber.empty() ? m_settings.user : m_settings.incomingNumber)
            : userText(m_settings.numberFromTo ? msg->to.uri.user : msg->uri.user);
        const std::string caller = userText(msg->from.uri.user);
        if (number.empty())
        {
            sip_treply(nullptr, m_sip, msg, 404, "Not Found");
            return;
        }
        if (!mbuf_get_left(msg->mb))
        {
            // an INVITE without an offer is not taken (the offer would be in our 200)
            sip_treply(nullptr, m_sip, msg, 488, "Not Acceptable Here");
            return;
        }

        std::unique_ptr<Call> call = newCall(0, false, (caller.empty() ? std::string("?") : caller) + " -> " + number);
        Call& c = *call;
        c.signal = msg->src;
        if (!openMedia(c) || sdp_decode(c.sdp, msg->mb, true) != 0 || !negotiate(c))
        {
            event(0, "SIP: " + c.peer + ": refused: no common codec");
            freeCall(c);
            sip_treply(nullptr, m_sip, msg, 488, "Not Acceptable Here");
            return;
        }
        // 183 at once: the transaction is ours (a repeated INVITE is not a new call); 180 when the
        // phone rings, 200 when it answers
        if (sipsess_accept(&c.sess, m_sock, msg, 183, "Session Progress", REL100_DISABLED, uriUser(number).c_str(), "application/sdp",
                nullptr, onAuth, this, false, onReoffer, onAnswer, onEstablished, onInfo, nullptr, onClose, &c, nullptr) != 0)
        {
            freeCall(c);
            sip_treply(nullptr, m_sip, msg, 500, "Server Internal Error");
            return;
        }
        event(0, "SIP: " + c.peer + ": call in (" + sipaudio::codecName(c.txCodec) + ")");
        c.placing = true;
        // the owner dials it into a network, as a phone would: the chosen one, else the first whose
        // dialplan takes the number (the rules may page, ask the book: the owner's thread)
        const int id = c.id;
        const int chosen = m_settings.incomingNetwork;
        const std::shared_ptr<std::atomic<int>> state = c.placingState;
        toOwner([this, id, chosen, caller, number, state]() {
            // refused meanwhile (the owner did not run, SIP stopped): not placed
            int waiting = kWaiting;
            if (!state->compare_exchange_strong(waiting, kTaken)) {
                return;
            }
            Command done;
            done.kind = Command::SetupDone;
            done.call = id;
            done.cause = Cause::InvalidNumber;
            int network = 0;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (chosen != 0)
                {
                    network = m_networks.count(chosen) ? chosen : 0;
                }
                else
                {
                    for (const auto& n : m_networks)
                    {
                        const Dialplan::Result r = n.second.system->route(caller, number);
                        if (r.rule > 0 && r.target != DialRule::Target::Refuse && r.target != DialRule::Target::Sip)
                        {
                            network = n.first;
                            break;
                        }
                    }
                }
            }
            Leg *leg = nullptr;
            CellularSystem *s = network ? systemOf(network, &leg) : nullptr;
            if (s && leg)
            {
                const CallRouter::SetupResult r = s->setup(*leg, caller, number);
                done.network = network;
                done.ref = r.callref;
                done.ok = r.ok();
                done.cause = r.cause;
            }
            // SIP stopped meanwhile (this runs in stop()): the call has no SIP side
            if (!post(done) && done.ok) {
                s->release(done.ref, Cause::TempFail);
            }
        });
        m_calls[c.id] = std::move(call);
    }

    // ---- registration ----

    static int onAuth(char **username, char **password, const char *, void *arg)
    {
        Impl& impl = *static_cast<Impl *>(arg);
        if (impl.m_settings.password.empty()) {
            return EAUTH;
        }
        const std::string& user = impl.m_settings.authUser.empty() ? impl.m_settings.user : impl.m_settings.authUser;
        int err = str_dup(username, user.c_str());
        err |= str_dup(password, impl.m_settings.password.c_str());
        return err;
    }

    static void onRegistered(int err, const struct sip_msg *msg, void *arg)
    {
        Impl& impl = *static_cast<Impl *>(arg);
        if (err != 0)
        {
            char e[64];
            impl.peerSaid(false);
            impl.setStatus(std::string("not registered: ") + str_error(err, e, sizeof(e)));
        }
        else if (msg && msg->scode >= 200 && msg->scode < 300)
        {
            impl.peerSaid(true);
            impl.setStatus("registered at " + impl.m_settings.server + " as " + impl.m_settings.user);
        }
        else if (msg && msg->scode >= 300)
        {
            // a challenge comes here only when the stack gives up answering it: refused too
            impl.peerSaid(false);
            impl.setStatus("not registered: " + std::to_string(msg->scode) + " " + plText(msg->reason));
        }
    }

    // ---- state ----

    SipGateway::EventHandler& m_events;
    SipSettings m_settings;
    std::mutex m_mutex;                 // the networks, the speeches, the status, the counts
    std::map<int, Network> m_networks;
    std::map<int, std::shared_ptr<Speech>> m_speeches;  // by call
    std::string m_status;
    std::string m_peerText;             // the status's addition: the latest word of the peer
    // the last keep-alive: the answer's code (0: none) and reason, when
    int m_keepAliveCode = 0;
    std::string m_keepAliveReason;
    std::chrono::system_clock::time_point m_keepAliveAt;
    std::string m_localText;
    int m_localPort = 0;
    int m_callCount = 0;
    int m_activeCalls = 0;              // calls not ended (ringing or connected)
    // the health: the latest word of the peer (its registration, its keep-alive), the server's
    // name not found, the start failed
    enum class PeerState { Unknown, Ok, Failed };
    PeerState m_peerState = PeerState::Unknown;
    bool m_serverFailed = false;
    std::atomic<bool> m_startFailed{false};

    std::mutex m_opsMutex;              // m_ops
    std::deque<std::function<void()>> m_ops;    // work for the owner's thread
    std::atomic<int64_t> m_pumpedAt{0}; // the last pump (ms, steady clock), 0: none
    bool m_stopDrain = false;           // stop() runs what was left for the owner (in stop()'s thread)

    std::mutex m_postMutex;             // m_mq
    struct mqueue *m_mq = nullptr;
    struct mqueue *m_closing = nullptr;

    std::mutex m_readyMutex;
    std::condition_variable m_readyChanged;
    bool m_ready = false;
    std::string m_startError;

    // the SIP thread only
    bool m_libre = false;
    struct sip *m_sip = nullptr;
    struct sipsess_sock *m_sock = nullptr;
    struct sip_lsnr *m_lsnr = nullptr;
    struct sipreg *m_reg = nullptr;
    struct dnsc *m_dnsc = nullptr;
    struct tmr m_tick;
    struct tmr m_guard;
    struct tmr m_keepAlive;
    struct sip_dialog *m_keepAliveDialog = nullptr;
    struct sip_request *m_keepAliveRequest = nullptr;
    struct sa m_laddr;
    struct sa m_serverAddress;
    bool m_haveServer = false;
    std::string m_serverName;           // a server by name: the name asked for
    int m_serverPort = 5060;
    struct dns_query *m_serverQuery = nullptr;
    bool m_triedAaaa = false;
    bool m_stopping = false;
    std::map<int, std::unique_ptr<Call>> m_calls;
    std::vector<int> m_dead;
    std::vector<Command> m_pending;     // the router's word on calls being placed
    std::map<int, InMessage> m_inMessages;
    std::map<int, std::unique_ptr<OutMessage>> m_outMessages;
    int m_nextId = 1;
    // set before start, called in the owner's thread
    SipGateway::MessageHandler m_messageHandler;
    SipGateway::VoiceMailHandler m_mwiHandler;
    std::chrono::steady_clock::time_point m_tickStart;
    uint64_t m_frames = 0;
};

SipGateway::SipGateway() :
    m_impl(new Impl(m_events))
{
}

SipGateway::~SipGateway()
{
    stop();
    std::vector<int> ids;
    {
        std::lock_guard<std::mutex> lock(m_impl->m_mutex);
        for (const auto& n : m_impl->m_networks) {
            ids.push_back(n.first);
        }
    }
    for (int id : ids) {
        removeNetwork(id);
    }
}

bool SipGateway::start(const SipSettings& settings, std::string& error)
{
    stop();
    Impl& impl = *m_impl;
    impl.m_settings = settings;
    impl.m_stopping = false;
    impl.m_haveServer = false;
    impl.m_serverName.clear();
    impl.m_triedAaaa = false;
    impl.m_ready = false;
    impl.m_startError.clear();
    impl.m_status.clear();
    // a trunk without keep-alive nor registration at the peer: nothing tells how the peer is
    const bool checked = settings.mode == SipSettings::Mode::Account || settings.keepAliveSeconds > 0
        || (settings.registerTrunk && !settings.user.empty());
    impl.m_peerText = checked ? std::string() : std::string(", the peer is not checked");
    impl.m_keepAliveCode = 0;
    impl.m_keepAliveReason.clear();
    impl.m_keepAliveAt = std::chrono::system_clock::time_point();
    {
        std::lock_guard<std::mutex> healthLock(impl.m_mutex);
        impl.m_peerState = Impl::PeerState::Unknown;
        impl.m_serverFailed = false;
    }
    m_thread = std::thread([&impl]() { impl.run(); });
    std::unique_lock<std::mutex> lock(impl.m_readyMutex);
    impl.m_readyChanged.wait(lock, [&impl]() { return impl.m_ready; });
    if (!impl.m_startError.empty())
    {
        error = impl.m_startError;
        lock.unlock();
        m_thread.join();
        impl.m_startFailed = true;
        return false;
    }
    return true;
}

void SipGateway::stop()
{
    m_impl->m_startFailed = false;
    if (!m_thread.joinable()) {
        return;
    }
    Impl::Command stop;
    stop.kind = Impl::Command::Stop;
    m_impl->post(stop);
    m_thread.join();
    // what was left for the owner is done here (this is the owner's thread): the routers' side
    // of the calls the stop ended is released
    std::deque<std::function<void()>> ops;
    {
        std::lock_guard<std::mutex> lock(m_impl->m_opsMutex);
        ops.swap(m_impl->m_ops);
    }
    m_impl->m_stopDrain = true;
    for (std::function<void()>& op : ops) {
        op();
    }
    m_impl->m_stopDrain = false;
}

void SipGateway::pump(int network, int count)
{
    m_impl->pump(network, count);
}

void SipGateway::setMessageHandler(MessageHandler handler)
{
    m_impl->m_messageHandler = std::move(handler);
}

void SipGateway::setVoiceMailHandler(VoiceMailHandler handler)
{
    m_impl->m_mwiHandler = std::move(handler);
}

bool SipGateway::sendMessage(int network, const std::string& from, const std::string& to, const std::string& text)
{
    Impl::Command c;
    c.kind = Impl::Command::Message;
    c.network = network;
    c.caller = from;
    c.dialled = to;
    c.text = text;
    return m_impl->post(c);
}

void SipGateway::addNetwork(int id, CellularSystem& system)
{
    removeNetwork(id);
    Impl::Network n;
    n.system = &system;
    n.leg.reset(new Impl::Leg(*m_impl, id, system));
    system.setSipLeg(n.leg.get());
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    m_impl->m_networks[id] = std::move(n);
}

void SipGateway::removeNetwork(int id)
{
    Impl::Network n;
    {
        std::lock_guard<std::mutex> lock(m_impl->m_mutex);
        const auto it = m_impl->m_networks.find(id);
        if (it == m_impl->m_networks.end()) {
            return;
        }
        n = std::move(it->second);
        m_impl->m_networks.erase(it);
    }
    // the router forgets the leg (its calls end there), then the SIP side of them ends
    n.system->setSipLeg(nullptr);
    n.system->detach(*n.leg);
    Impl::Command remove;
    remove.kind = Impl::Command::RemoveNetwork;
    remove.network = id;
    m_impl->post(remove);
}

std::string SipGateway::status() const
{
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    return m_impl->m_status + m_impl->m_peerText;
}

SipHealth SipGateway::health() const
{
    if (!running()) {
        return m_impl->m_startFailed ? SipHealth::Failed : SipHealth::Off;
    }
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    if (m_impl->m_serverFailed) {
        return SipHealth::Failed;
    }
    switch (m_impl->m_peerState)
    {
    case Impl::PeerState::Ok: return SipHealth::Ok;
    case Impl::PeerState::Failed: return SipHealth::Failed;
    default: return SipHealth::Pending;
    }
}

int SipGateway::activeCalls() const
{
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    return m_impl->m_activeCalls;
}

SipKeepAlive SipGateway::lastKeepAlive() const
{
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    SipKeepAlive k;
    k.done = m_impl->m_keepAliveAt.time_since_epoch().count() != 0;
    k.at = m_impl->m_keepAliveAt;
    k.code = m_impl->m_keepAliveCode;
    k.reason = m_impl->m_keepAliveReason;
    return k;
}

int SipGateway::callCount() const
{
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    return m_impl->m_callCount;
}

std::string SipGateway::localAddress() const
{
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    return m_impl->m_localText;
}

int SipGateway::localPort() const
{
    std::lock_guard<std::mutex> lock(m_impl->m_mutex);
    return m_impl->m_localPort;
}

} // namespace modemcellular
