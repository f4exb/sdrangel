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

// The account of a provider: a registrar on the loopback (a few lines of libre, in its own
// thread) challenges the first REGISTER (401, digest) and takes the second with the credentials;
// the gateway shows itself registered, and unregisters (Expires 0) when it stops. A wrong
// password is shown as not registered. A trunk takes calls only from its allowed addresses.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <re.h>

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

// The registrar: 401 with a challenge to a REGISTER without credentials, 200 to one with the
// user it knows (the password is not checked here: the digest is the library's), 403 to another.
struct Registrar
{
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::vector<std::string> seen;          // "auth:<user>" / "noauth", "expires:<n>"
    std::thread thread;
    struct sip *sip = nullptr;
    struct sip_lsnr *lsnr = nullptr;
    struct tmr poll;

    static bool onRequest(const struct sip_msg *msg, void *arg)
    {
        Registrar& r = *static_cast<Registrar *>(arg);
        if (pl_strcmp(&msg->met, "REGISTER") != 0) {
            return false;
        }
        const struct sip_hdr *auth = sip_msg_hdr(msg, SIP_HDR_AUTHORIZATION);
        const struct sip_hdr *contact = sip_msg_hdr(msg, SIP_HDR_CONTACT);
        std::string expires = msg->expires.p ? std::string(msg->expires.p, msg->expires.l) : std::string("?");
        if (contact)
        {
            const std::string c(contact->val.p, contact->val.l);
            const size_t e = c.find("expires=");
            if (e != std::string::npos) {
                expires = c.substr(e + 8);
            }
        }
        std::lock_guard<std::mutex> lock(r.mutex);
        if (!auth)
        {
            r.seen.push_back("noauth");
            sip_replyf(r.sip, msg, 401, "Unauthorized",
                "WWW-Authenticate: Digest realm=\"test\", nonce=\"5a1d0c\", algorithm=MD5\r\nContent-Length: 0\r\n\r\n");
            return true;
        }
        const std::string a(auth->val.p, auth->val.l);
        const bool known = a.find("username=\"1000\"") != std::string::npos && a.find("response=\"") != std::string::npos;
        r.seen.push_back((known ? "auth:1000" : "auth:other") + std::string(" expires:") + expires);
        if (!known)
        {
            sip_replyf(r.sip, msg, 403, "Forbidden", "Content-Length: 0\r\n\r\n");
            return true;
        }
        sip_replyf(r.sip, msg, 200, "OK", "Contact: %r;expires=%s\r\nContent-Length: 0\r\n\r\n", &contact->val, expires.c_str());
        return true;
    }

    static void onPoll(void *arg)
    {
        Registrar& r = *static_cast<Registrar *>(arg);
        if (r.stop) {
            re_cancel();
        } else {
            tmr_start(&r.poll, 20, onPoll, arg);
        }
    }

    void start(int port)
    {
        thread = std::thread([this, port]() {
            libre_init();
            sip_alloc(&sip, nullptr, 32, 32, 32, "registrar", nullptr, nullptr);
            struct sa laddr;
            sa_set_str(&laddr, "127.0.0.1", static_cast<uint16_t>(port));
            sip_transp_add(sip, SIP_TRANSP_UDP, &laddr);
            sip_listen(&lsnr, sip, true, onRequest, this);
            tmr_init(&poll);
            tmr_start(&poll, 20, onPoll, this);
            re_main(nullptr);
            tmr_cancel(&poll);
            mem_deref(lsnr);
            sip_close(sip, true);
            mem_deref(sip);
            libre_close();
        });
    }

    std::vector<std::string> copy()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return seen;
    }
};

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

static void testAccount()
{
    Registrar registrar;
    registrar.start(35064);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    SipGateway sip;
    sip.setEventHandler([](int, const std::string& t) { std::printf("  %s\n", t.c_str()); });
    SipSettings s;
    s.mode = SipSettings::Mode::Account;
    s.server = "127.0.0.1:35064";
    s.user = "1000";
    s.password = "secret";
    s.localAddress = "127.0.0.1";
    s.localPort = 35066;
    std::string error;
    CHECK(sip.start(s, error));
    CHECK(waitFor([&]() { return sip.status() == "registered at 127.0.0.1:35064 as 1000"; }, 3000));
    std::printf("account: %s\n", sip.status().c_str());
    sip.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const std::vector<std::string> seen = registrar.copy();
    for (const std::string& line : seen) {
        std::printf("  registrar saw: %s\n", line.c_str());
    }
    // challenged, then with the credentials; unregistered (expires 0) at the stop
    CHECK(seen.size() >= 3 && seen[0] == "noauth" && seen[1] == "auth:1000 expires:600");
    CHECK(!seen.empty() && seen.back().find("expires:0") != std::string::npos);

    // another user: refused, shown so
    SipSettings wrong = s;
    wrong.user = "2000";
    CHECK(sip.start(wrong, error));
    CHECK(waitFor([&]() { return sip.status().find("not registered: 403") == 0; }, 3000));
    std::printf("wrong user: %s\n", sip.status().c_str());
    sip.stop();

    registrar.stop = true;
    registrar.thread.join();
}

// a trunk takes calls from its peer (and the addresses allowed), not from elsewhere: 403
static void testTrunkAllowed()
{
    SteadyClock clock;
    CellularSystem system(clock, ToneSet::Denmark);
    DialRule out;
    out.match = DialRule::Match::Any;
    out.target = DialRule::Target::Sip;
    system.setDialplan({out});

    SipGateway b;
    SipSettings sb;
    sb.server = "127.0.0.1:35070";          // its peer: 127.0.0.1 only
    sb.localAddress = "127.0.0.1";
    sb.localPort = 35068;
    std::string error;
    CHECK(b.start(sb, error));

    // a caller on 127.0.0.2 (another address of the loopback)
    SipGateway c;
    std::vector<std::string> logC;
    std::mutex logMutex;
    c.setEventHandler([&](int, const std::string& t) { std::lock_guard<std::mutex> l(logMutex); logC.push_back(t); });
    SipSettings sc;
    sc.server = "127.0.0.1:35068";
    sc.localAddress = "127.0.0.2";
    sc.localPort = 35072;
    CHECK(c.start(sc, error));
    c.addNetwork(1, system);

    struct Caller : public MobileLeg
    {
        std::atomic<int> releases{0};
        void setup(CallRef, const std::string&, NumberType, const std::string&) override {}
        void proceeding(CallRef) override {}
        void alerting(CallRef) override {}
        void answer(CallRef) override {}
        void release(CallRef, Cause) override { releases++; }
    } phone;
    system.setToneTimeout(0.1);
    CHECK(system.setup(phone, "3111111", "3222222").ok());
    std::atomic<bool> run{true};
    std::thread runner([&]() { while (run) { system.run(); c.pump(1, 80); std::this_thread::sleep_for(std::chrono::milliseconds(10)); } });
    CHECK(waitFor([&]() { return phone.releases == 1; }, 3000));
    bool forbidden = false;
    {
        std::lock_guard<std::mutex> l(logMutex);
        for (const std::string& t : logC)
        {
            std::printf("  %s\n", t.c_str());
            forbidden = forbidden || t.find("403 Forbidden") != std::string::npos;
        }
    }
    CHECK(forbidden);
    run = false;
    runner.join();
    c.stop();
    b.stop();
    c.removeNetwork(1);
}

int main()
{
    testAccount();
    testTrunkAllowed();

    if (g_failures == 0) {
        std::printf("all sip registration tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
