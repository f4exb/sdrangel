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

#ifndef MODEMCELLULAR_CELLULARSYSTEM_H_
#define MODEMCELLULAR_CELLULARSYSTEM_H_

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "callrouter.h"
#include "clock.h"
#include "dialplan.h"
#include "export.h"
#include "timer.h"

namespace modemcellular
{

// The state shared by all channels of one base station: timers, registered subscribers
// and calls. Every function may be called from any thread; one mutex serialises them.
//
// The mutex is never held while a MobileLeg or the subscriber listener is called. Calls to
// them are queued and made, in order, by the thread that is inside the system at the time,
// after it has released the mutex. Consequences:
//  - a callback may call back into the system;
//  - a callback can arrive on any thread that calls into the system (including run()), and
//    after the call that caused it has returned, so a leg must hand the work over to its
//    own thread or lock;
//  - detach() returns only when no callback to that leg is running on another thread, so the
//    leg can be destroyed afterwards. Do not hold a lock that a callback of that leg takes
//    while calling detach().
//
// The clock must be readable from any thread (SampleClock and SteadyClock are). run() has
// to be called regularly, for example once per audio block of one channel or from a
// timer; it fires the timers that are due.
class MODEMCELLULAR_API CellularSystem
{
public:
    // Called when a subscriber number becomes reachable (registered = true) or is removed.
    using SubscriberListener = std::function<void(const std::string& number, bool registered)>;
    // Called when a leg sends the flash (register recall) in its call: the call and the
    // number of the leg that sent it.
    using FlashListener = std::function<void(CallRef callref, const std::string& from)>;
    // Called for every call the dialplan routes: the rule and what it did, as text.
    using RouteListener = std::function<void(const std::string& trace)>;
    // Called for a call that failed at the far end before the answer (busy, unknown, no channel):
    // the caller (a phone, the console) hears the tone of the cause. Not for a call refused at its
    // setup (the route listener had why), nor for a caller from SIP.
    using FailureListener = std::function<void(const std::string& caller, const std::string& dialled, Cause cause)>;
    // The leg that pages a phone of this network by its number (registered or not), null if the
    // number is not of the network's form.
    using Pager = std::function<MobileLeg*(const std::string& number)>;
    // The caller's SMS centre (its own, else the network's) is the dialled number.
    using SmsCentreCheck = std::function<bool(const std::string& caller, const std::string& dialled)>;

    // One system is one base station of one standard; toneSet is the tone region of that
    // standard (NMT: Denmark, AMPS: American, TACS: Uk, JTACS: Japan).
    CellularSystem(const Clock& clock, ToneSet toneSet);
    ~CellularSystem();
    CellularSystem(const CellularSystem&) = delete;
    CellularSystem& operator=(const CellularSystem&) = delete;

    // Configuration (see CallRouter).
    void setFallback(CallRouter::Fallback fallback);
    void setFallbackFactory(CallRouter::EndpointFactory factory);
    void setAnswerDelay(double seconds);
    void setToneTimeout(double seconds);
    void setCallLimit(double seconds);
    // Call waiting (see CallRouter): on or off, the time a call waits; the console takes none.
    void setCallWaiting(bool on, double timeout = 30.0);
    // The phone with this number acts on its waiting or held call (its flash, its register recall
    // and digit). False if it has none.
    bool waitingAction(const std::string& number, CallRouter::WaitingAction action);
    void setSubscriberListener(SubscriberListener listener);
    void setFlashListener(FlashListener listener);

    // The dialplan: once rules are set, every call without a called leg goes through them (see
    // setup). The pager, the console's number and the SMS centre check are what the rules ask.
    void setDialplan(std::vector<DialRule> rules);
    void setPager(Pager pager);
    void setConsoleNumber(const std::string& number);
    void setSmsCentreCheck(SmsCentreCheck check);
    void setRouteListener(RouteListener listener);
    void setFailureListener(FailureListener listener);
    // The leg of the SIP calls (null: none): a rule to SIP calls out on it; a call it places itself
    // (from SIP) is not sent back to SIP.
    void setSipLeg(MobileLeg* leg);
    // The rules for a call, without making it (NMT asks whether a number is its SMS centre).
    Dialplan::Result route(const std::string& caller, const std::string& dialled) const;

    // Subscriber hooks for the protocol layers: call when a mobile registers, de-registers
    // or times out. A number registered again moves to the new leg.
    bool registerSubscriber(const std::string& number, MobileLeg& leg);
    void unregisterSubscriber(const std::string& number, MobileLeg& leg);
    bool isRegistered(const std::string& number) const;
    // For a channel that goes away: unregisters its numbers and ends its calls.
    void detach(MobileLeg& leg);

    // Calls, as in CallRouter. With a dialplan and no called leg, the rules decide: the number and
    // the caller as rewritten, to a phone (paged if not registered), the console, a far end, or
    // refused with the tone of its cause; a number no rule takes is refused as unknown.
    CallRouter::SetupResult setup(MobileLeg& origin, const std::string& callerId, const std::string& dialed,
                                  MobileLeg* called = nullptr);
    void alerting(CallRef callref);
    void answer(CallRef callref);
    void release(CallRef callref, Cause cause);
    void audioFromMobile(CallRef callref, const float* samples, int count);
    void audioToMobile(CallRef callref, float* samples, int count);
    // The flash (register recall) a leg sends in its call, to the network: the flash listener
    // gets it, the call is not changed. False (nothing sent) if there is no such call.
    bool flash(CallRef callref, const std::string& from);

    // Fires due timers, then delivers queued notifications.
    void run();

    size_t callCount() const;

private:
    struct Event
    {
        bool subscriber = false;
        CallRouter::Notification notification;
        std::string number;
        bool registered = false;
        bool flash = false;                 // a flash in the call callref from number
        CallRef callref = 0;
    };

    void flush();

    mutable std::mutex m_mutex;
    std::condition_variable m_idle;
    TimerService m_timers;
    CallRouter m_router;
    SubscriberListener m_listener;
    FlashListener m_flashListener;
    mutable std::mutex m_planMutex;     // the dialplan and what it asks (taken without m_mutex)
    Dialplan m_dialplan;
    bool m_hasDialplan = false;
    Pager m_pager;
    std::string m_consoleNumber;
    SmsCentreCheck m_smsCentreCheck;
    RouteListener m_routeListener;
    FailureListener m_failureListener;
    bool m_waitingOn = false;               // call waiting (m_mutex)
    double m_waitingTimeout = 30.0;
    MobileLeg* m_sipLeg = nullptr;
    std::deque<Event> m_events;
    bool m_flushing;
    MobileLeg* m_delivering;                // leg whose callback is running
    std::thread::id m_deliveringThread;
};

} // namespace modemcellular

#endif // MODEMCELLULAR_CELLULARSYSTEM_H_
