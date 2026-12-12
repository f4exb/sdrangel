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

#include <algorithm>
#include <utility>

#include "cellularsystem.h"

namespace modemcellular
{

CellularSystem::CellularSystem(const Clock& clock, ToneSet toneSet) :
    m_timers(clock),
    m_router(m_timers, toneSet),
    m_flushing(false),
    m_delivering(nullptr)
{
    // Runs inside router calls, which are always made with the mutex held.
    m_router.setNotificationHandler([this](CallRouter::Notification&& n) {
        Event ev;
        ev.notification = std::move(n);
        m_events.push_back(std::move(ev));
    });
}

CellularSystem::~CellularSystem() = default;

void CellularSystem::setFallback(CallRouter::Fallback fallback)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.setFallback(fallback);
}

void CellularSystem::setFallbackFactory(CallRouter::EndpointFactory factory)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.setFallbackFactory(std::move(factory));
}

void CellularSystem::setAnswerDelay(double seconds)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.setAnswerDelay(seconds);
}

void CellularSystem::setToneTimeout(double seconds)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.setToneTimeout(seconds);
}

void CellularSystem::setCallLimit(double seconds)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.setCallLimit(seconds);
}

void CellularSystem::setCallWaiting(bool on, double timeout)
{
    std::string console;
    {
        std::lock_guard<std::mutex> lock(m_planMutex);
        console = m_consoleNumber;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_waitingOn = on;
    m_waitingTimeout = timeout;
    m_router.setCallWaiting(on, timeout, console);
}

bool CellularSystem::waitingAction(const std::string& number, CallRouter::WaitingAction action)
{
    bool done;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        done = m_router.waitingAction(number, action);
    }
    flush();
    return done;
}

void CellularSystem::setSubscriberListener(SubscriberListener listener)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_listener = std::move(listener);
}

void CellularSystem::setFlashListener(FlashListener listener)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_flashListener = std::move(listener);
}

bool CellularSystem::registerSubscriber(const std::string& number, MobileLeg& leg)
{
    bool ok;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ok = m_router.registerSubscriber(number, leg);

        if (ok)
        {
            Event ev;
            ev.subscriber = true;
            ev.number = number;
            ev.registered = true;
            m_events.push_back(std::move(ev));
        }
    }

    flush();
    return ok;
}

void CellularSystem::unregisterSubscriber(const std::string& number, MobileLeg& leg)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        if (m_router.unregisterSubscriber(number, leg))
        {
            Event ev;
            ev.subscriber = true;
            ev.number = number;
            ev.registered = false;
            m_events.push_back(std::move(ev));
        }
    }

    flush();
}

bool CellularSystem::isRegistered(const std::string& number) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_router.isRegistered(number);
}

void CellularSystem::detach(MobileLeg& leg)
{
    {
        std::unique_lock<std::mutex> lock(m_mutex);

        for (const std::string& number : m_router.detach(leg))
        {
            Event ev;
            ev.subscriber = true;
            ev.number = number;
            ev.registered = false;
            m_events.push_back(std::move(ev));
        }

        // Nothing queued for the leg may be delivered after this function returns.
        m_events.erase(std::remove_if(m_events.begin(), m_events.end(),
            [&leg](const Event& e) { return !e.subscriber && (e.notification.leg == &leg); }),
            m_events.end());

        // A callback to the leg that is running on another thread must finish first.
        m_idle.wait(lock, [this, &leg] {
            return (m_delivering != &leg) || (m_deliveringThread == std::this_thread::get_id());
        });
    }

    flush();
}

void CellularSystem::setDialplan(std::vector<DialRule> rules)
{
    std::lock_guard<std::mutex> lock(m_planMutex);
    m_dialplan.setRules(std::move(rules));
    m_hasDialplan = true;
}

void CellularSystem::setPager(Pager pager)
{
    std::lock_guard<std::mutex> lock(m_planMutex);
    m_pager = std::move(pager);
}

void CellularSystem::setConsoleNumber(const std::string& number)
{
    {
        std::lock_guard<std::mutex> lock(m_planMutex);
        m_consoleNumber = number;
    }
    // the console takes no waiting call
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.setCallWaiting(m_waitingOn, m_waitingTimeout, number);
}

void CellularSystem::setSmsCentreCheck(SmsCentreCheck check)
{
    std::lock_guard<std::mutex> lock(m_planMutex);
    m_smsCentreCheck = std::move(check);
}

void CellularSystem::setRouteListener(RouteListener listener)
{
    std::lock_guard<std::mutex> lock(m_planMutex);
    m_routeListener = std::move(listener);
}

void CellularSystem::setFailureListener(FailureListener listener)
{
    std::lock_guard<std::mutex> lock(m_planMutex);
    m_failureListener = std::move(listener);
}

void CellularSystem::setSipLeg(MobileLeg* leg)
{
    std::lock_guard<std::mutex> lock(m_planMutex);
    m_sipLeg = leg;
}

Dialplan::Result CellularSystem::route(const std::string& caller, const std::string& dialled) const
{
    Dialplan dialplan;
    Pager pager;
    Dialplan::Context context;

    {
        std::lock_guard<std::mutex> lock(m_planMutex);
        dialplan = m_dialplan;
        pager = m_pager;
        context.console = m_consoleNumber;
        context.isSmsCentre = m_smsCentreCheck;
    }

    // asked outside the locks: the pager is the protocol's, isRegistered takes m_mutex
    context.isPhone = [this, &pager](const std::string& number) {
        return isRegistered(number) || (pager && pager(number) != nullptr);
    };

    Dialplan::Result result = dialplan.route(caller, dialled, context);
    result.matched = nullptr;           // it points into the copy: the rule is result.rule
    return result;
}

CallRouter::SetupResult CellularSystem::setup(MobileLeg& origin, const std::string& callerId, const std::string& dialed,
                                              MobileLeg* called)
{
    CallRouter::SetupResult result{0, Cause::InvalidNumber};
    bool planned;

    {
        std::lock_guard<std::mutex> lock(m_planMutex);
        planned = m_hasDialplan && !called;
    }

    if (!planned)
    {
        // no dialplan: a phone that is not registered is paged, other numbers go to the fallback
        if (!called && !isRegistered(dialed))
        {
            Pager pager;
            {
                std::lock_guard<std::mutex> lock(m_planMutex);
                pager = m_pager;
            }
            called = pager ? pager(dialed) : nullptr;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            result = m_router.setup(origin, callerId, dialed, called);
        }

        flush();
        return result;
    }

    Dialplan::Result r = route(callerId, dialed);
    DialRule rule;
    RouteListener listener;
    Pager pager;
    std::string console;
    MobileLeg* sip = nullptr;

    {
        std::lock_guard<std::mutex> lock(m_planMutex);
        if (r.rule > 0 && static_cast<size_t>(r.rule) <= m_dialplan.rules().size()) {
            rule = m_dialplan.rules()[static_cast<size_t>(r.rule) - 1];
        }
        listener = m_routeListener;
        pager = m_pager;
        console = m_consoleNumber;
        sip = m_sipLeg;
    }

    if (listener) {
        listener(r.trace);
    }

    MobileLeg* leg = nullptr;
    std::unique_ptr<AudioEndpoint> endpoint;
    Cause refuse = Cause::Normal;
    std::string number = r.dialled;

    // a number no rule takes, a phone that cannot be paged, a console that is not there: refused as
    // unknown, the caller hears its tone
    switch (r.rule == 0 ? DialRule::Target::Refuse : rule.target)
    {
    case DialRule::Target::Phone:
        // a phone that is not registered is paged all the same (one that kept its area makes no
        // roaming update after the network starts)
        if (!isRegistered(number))
        {
            leg = pager ? pager(number) : nullptr;
            if (!leg) {
                refuse = Cause::InvalidNumber;
            }
        }
        break;
    case DialRule::Target::Console:
        if (console.empty() || !isRegistered(console)) {
            refuse = Cause::InvalidNumber;
        } else {
            number = console;
        }
        break;
    case DialRule::Target::Endpoint:
        endpoint = rule.endpoint ? rule.endpoint() : nullptr;
        if (!endpoint) {
            return CallRouter::SetupResult{0, Cause::NoChannel};
        }
        break;
    case DialRule::Target::SmsCentre:      // an SMS call is the protocol's (NMT), not a voice call
        refuse = Cause::InvalidNumber;
        break;
    case DialRule::Target::Sip:
        // no SIP here, or a call that came by SIP (it is not sent back): refused as unknown
        if (!sip || sip == &origin) {
            refuse = Cause::InvalidNumber;
        } else {
            leg = sip;
        }
        break;
    case DialRule::Target::Refuse:
        refuse = r.rule == 0 || rule.cause == Cause::Normal ? Cause::InvalidNumber : rule.cause;
        break;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        result = m_router.setup(origin, callerId, number, leg, std::move(endpoint), refuse, r.caller);
    }

    flush();
    return result;
}

void CellularSystem::alerting(CallRef callref)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_router.alerting(callref);
    }

    flush();
}

void CellularSystem::answer(CallRef callref)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_router.answer(callref);
    }

    flush();
}

void CellularSystem::release(CallRef callref, Cause cause)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_router.release(callref, cause);
    }

    flush();
}

void CellularSystem::audioFromMobile(CallRef callref, const float* samples, int count)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.audioFromMobile(callref, samples, count);
}

void CellularSystem::audioToMobile(CallRef callref, float* samples, int count)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_router.audioToMobile(callref, samples, count);
}

bool CellularSystem::flash(CallRef callref, const std::string& from)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        if (!m_router.hasCall(callref)) {
            return false;
        }

        Event ev;
        ev.flash = true;
        ev.callref = callref;
        ev.number = from;
        m_events.push_back(std::move(ev));
    }

    flush();
    return true;
}

void CellularSystem::run()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_timers.run();
    }

    flush();
}

size_t CellularSystem::callCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_router.callCount();
}

// Delivers queued events one at a time, outside the mutex, in the order they were queued.
// Only one thread delivers at a time. A thread that finds delivery in progress returns;
// the delivering thread picks up its events before it stops.
void CellularSystem::flush()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        if (m_flushing) {
            return;
        }

        m_flushing = true;
    }

    // Leaves the system in a consistent state even if a callback throws.
    struct Guard
    {
        CellularSystem& system;
        bool finished = false;

        explicit Guard(CellularSystem& s) : system(s) {}

        ~Guard()
        {
            if (!finished)
            {
                std::lock_guard<std::mutex> lock(system.m_mutex);
                system.m_flushing = false;
                system.m_delivering = nullptr;
                system.m_idle.notify_all();
            }
        }
    } guard(*this);

    for (;;)
    {
        Event ev;
        SubscriberListener listener;
        FlashListener flashListener;

        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (m_events.empty())
            {
                m_flushing = false;
                m_idle.notify_all();
                guard.finished = true;
                return;
            }

            ev = std::move(m_events.front());
            m_events.pop_front();

            if (ev.subscriber) {
                listener = m_listener;
            } else if (ev.flash) {
                flashListener = m_flashListener;
            } else {
                m_delivering = ev.notification.leg;
                m_deliveringThread = std::this_thread::get_id();
            }
        }

        if (ev.subscriber)
        {
            if (listener) {
                listener(ev.number, ev.registered);
            }
        }
        else if (ev.flash)
        {
            if (flashListener) {
                flashListener(ev.callref, ev.number);
            }
        }
        else
        {
            CallRouter::deliver(ev.notification);

            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_delivering = nullptr;
                m_idle.notify_all();
            }

            // a call that failed at the far end before the answer: the network shows it with its
            // cause (the caller hears the tone of it; a phone has no other way to show it)
            if (ev.notification.type == CallRouter::Notification::Type::Failed && !ev.notification.callerId.empty())
            {
                FailureListener failure;
                {
                    std::lock_guard<std::mutex> lock(m_planMutex);
                    failure = m_failureListener;
                }
                if (failure) {
                    failure(ev.notification.callerId, ev.notification.dialed, ev.notification.cause);
                }
            }
        }
    }
}

} // namespace modemcellular
