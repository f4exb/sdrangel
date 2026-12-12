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

#ifndef MODEMCELLULAR_SIPGATEWAY_H_
#define MODEMCELLULAR_SIPGATEWAY_H_

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "export.h"
#include "sipaudio.h"

namespace modemcellular
{

class CellularSystem;

// How the networks reach the outside by SIP: as one account of a provider or a PBX (a user that
// registers, with one number), or as a trunk to a PBX (a peer: calls in both ways with any number,
// a registration if the peer wants one).
struct MODEMCELLULAR_API SipSettings
{
    enum class Mode
    {
        Account,
        Trunk
    };

    Mode mode = Mode::Trunk;
    std::string server;             // Account: the registrar (host[:port]); Trunk: the peer (host[:port])
    std::string user;               // Account: its user (its number); Trunk: the user to register (empty: none)
    std::string authUser;           // the user of the digest authentication, empty: user
    std::string password;
    std::string displayName;        // Account: shown with its calls
    bool registerTrunk = false;     // Trunk: register at the peer too
    int registerSeconds = 600;
    std::string localAddress;       // the address to use, empty: the one the system routes to the server by
    int localPort = 5060;           // SIP over UDP; 0: any
    int rtpPortMin = 16384;
    int rtpPortMax = 32767;
    // the addresses calls may come from; empty: the server's only (no phone is paged for anyone)
    std::vector<std::string> allowed;
    bool numberFromTo = false;      // Trunk: the called number from To, else from the request URI
    // Account: the number an incoming call dials in the network (a phone, the console); empty: user
    std::string incomingNumber;
    int incomingNetwork = 0;        // the network incoming calls go to, 0: the first whose dialplan takes the number
    std::vector<sipaudio::Codec> codecs{sipaudio::Codec::L16, sipaudio::Codec::Pcmu, sipaudio::Codec::Pcma};
    int l16PayloadType = 96;        // the dynamic payload types of our offers (the far end's are used to send)
    int eventPayloadType = 101;     // touch tone events (RFC 4733)
    // Trunk: an OPTIONS to the peer this often (s), the first once its address is known; any final
    // answer (an error code too) is "reachable", none (the stack's transaction timeout, or the
    // last one still unanswered when the next is due) "unreachable". 0: off (not every peer
    // answers OPTIONS): the peer is not checked. An account sends none: its registration shows
    // the state.
    int keepAliveSeconds = 0;
};

// The health of the SIP connection at a glance: the latest word of the peer decides, whether its
// registration, its keep-alive or real traffic
enum class SipHealth
{
    Off,        // not started
    Pending,    // started, nothing heard yet: registering; a trunk before its peer's first request
                // or answer (with the keep-alive off, until its first call or message)
    Ok,         // registered; the peer sent a request (an allowed address: INVITE, MESSAGE, NOTIFY,
                // OPTIONS, BYE ...) or answered one of ours (INVITE, MESSAGE, OPTIONS)
    Failed      // the start failed (the port), the server's name does not resolve, the registration
                // was refused or timed out, our INVITE/MESSAGE/OPTIONS got no answer at all
};

// A trunk's last keep-alive (for a tooltip)
struct MODEMCELLULAR_API SipKeepAlive
{
    bool done = false;                          // one was answered or missed
    std::chrono::system_clock::time_point at;   // when
    int code = 0;                               // the answer's status (200, 404 ...), 0: no answer
    std::string reason;                         // the answer's reason phrase
};

// The SIP connection of the networks: one SIP stack (UDP) and its own thread; for each network a
// leg on its call router. A rule of a network's dialplan with the target SIP calls out on that
// network's leg; a call that comes in is dialled into a network as a phone would dial. Speech in
// RTP (L16, PCMU, PCMA, 20 ms), touch tones from the far end (RFC 4733 events, SIP INFO) as tones
// to the phone.
//
// Threads: start(), stop(), addNetwork(), removeNetwork() and pump() from one thread, the owner's:
// the thread that runs the networks. The SIP thread never calls into a network: what it has for a
// router (a call coming in, ringing, answered, ended) and the speech wait for pump(), which the
// owner calls for each network with each block of its audio, as for the console. Without a pump
// for 1 s (the networks stopped) calls, messages and notices that come in are refused (503), as
// are those still waiting for the owner. The legs take the router's calls and pass them to the
// SIP thread. start() returns once the stack listens (a
// server by name is resolved after); stop() takes at most about 0.5 s. The events come from the
// SIP thread.
class MODEMCELLULAR_API SipGateway
{
public:
    // a line for the log: the network (0: the connection itself) and what happened
    using EventHandler = std::function<void(int network, const std::string& text)>;

    SipGateway();
    ~SipGateway();
    SipGateway(const SipGateway&) = delete;
    SipGateway& operator=(const SipGateway&) = delete;

    void setEventHandler(EventHandler handler) { m_events = std::move(handler); }

    // Starts the SIP thread with these settings (a running one stops first). False with why.
    bool start(const SipSettings& settings, std::string& error);
    // Ends the calls (BYE, or the refusal of a call not answered), unregisters, stops the thread;
    // at most about 0.5 s for an unreachable far end. What was left for the routers (their side
    // of the calls it ended) is done before it returns, in the owner's thread; voice mail notices
    // left are dropped.
    void stop();
    bool running() const { return m_thread.joinable(); }

    // A network: its system gets the leg (a rule to SIP calls out on it). The system must outlive
    // removeNetwork(). The same id again replaces the network.
    void addNetwork(int id, CellularSystem& system);
    // Its calls end, its system forgets the leg.
    void removeNetwork(int id);
    // The owner's turn for a network: what the SIP side has for routers is done, and count
    // samples (8 kHz) of speech go each way for each SIP call of this network.
    void pump(int network, int count);

    // A short message that came by SIP (MESSAGE, text/plain, UTF-8) from a number for a number: the
    // owner delivers it (a phone of a network, in the phone's character set) and says how, as the
    // SIP status of the answer and its reason: 202 taken, 404 no such phone, 488 a character the
    // phone's set has not (the message is refused), 503 not now. Called in the owner's thread (in
    // pump()); set before start(). Without a handler messages are refused (503).
    using MessageHandler = std::function<int(const std::string& from, const std::string& to, const std::string& text,
        std::string& reason)>;
    void setMessageHandler(MessageHandler handler);
    // A short message of a network's phone out by SIP: from its number (an account sends as itself)
    // to a number at the server, the text in UTF-8. The result comes as an event. False if the SIP
    // thread does not run.
    bool sendMessage(int network, const std::string& from, const std::string& to, const std::string& text);

    // A notice of waiting voice mail (NOTIFY, Event: message-summary, RFC 3842) the server sends
    // unasked for a number: whether messages wait and how many are new (1 when it does not say).
    // Called in the owner's thread (in pump()); set before start().
    using VoiceMailHandler = std::function<void(const std::string& number, bool waiting, int newMessages)>;
    void setVoiceMailHandler(VoiceMailHandler handler);

    // "registered at host as user", "not registered: 403 Forbidden", "listening on 192.0.2.1:5060";
    // then the latest word of the peer (its requests, its answers to ours, the keep-alive's too):
    // "..., peer 192.0.2.7:5060 answered INVITE (180, 13:50:02)", "..., peer 192.0.2.7:5060 sent
    // MESSAGE (13:51:10)", "..., peer 192.0.2.7:5060 did not answer OPTIONS (13:52:00)"; a trunk
    // without keep-alive nor registration at the peer before any: "..., the peer is not checked"
    std::string status() const;
    int callCount() const;
    // From any thread: the health, the SIP calls in progress (ringing or connected), the last
    // keep-alive of a trunk
    SipHealth health() const;
    int activeCalls() const;
    SipKeepAlive lastKeepAlive() const;
    // the address and port the SIP stack listens on (after start)
    std::string localAddress() const;
    int localPort() const;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
    std::thread m_thread;
    EventHandler m_events;
};

} // namespace modemcellular

#endif // MODEMCELLULAR_SIPGATEWAY_H_
