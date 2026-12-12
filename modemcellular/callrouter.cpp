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
#include <deque>
#include <utility>

#include "callrouter.h"
#include "echoendpoint.h"
#include "musicendpoint.h"

namespace modemcellular
{

namespace
{

// Audio waiting for a mobile in a mobile to mobile call: a mobile that starts to listen late
// (it is still setting up its voice channel) would otherwise stay behind by the time it was
// missing for the rest of the call. Above 200 ms the oldest audio is dropped down to 60 ms.
constexpr size_t kMaxQueuedSamples = kAudioSampleRate / 5;
constexpr size_t kTrimmedQueueSamples = kAudioSampleRate * 3 / 50;

// A tone that announces the end of a call plays for this long, then the call is released.
constexpr double kDefaultToneTimeout = 30.0;
constexpr double kEndpointCheck = 0.2;     // s: a fallback endpoint's end and time limit

void pushAudio(std::deque<float>& queue, const float* samples, int count)
{
    for (int i = 0; i < count; i++) {
        queue.push_back(samples[i]);
    }

    if (queue.size() > kMaxQueuedSamples)
    {
        while (queue.size() > kTrimmedQueueSamples) {
            queue.pop_front();
        }
    }
}

void popAudio(std::deque<float>& queue, float* samples, int count)
{
    for (int i = 0; i < count; i++)
    {
        if (queue.empty()) {
            samples[i] = 0.0f;
        } else {
            samples[i] = queue.front();
            queue.pop_front();
        }
    }
}

Tone toneForCause(Cause cause)
{
    switch (cause)
    {
    case Cause::Normal:
        return Tone::Off;
    case Cause::Busy:
        return Tone::Busy;
    case Cause::NoChannel:
    case Cause::OutOfOrder:
    case Cause::InvalidNumber:
    case Cause::TempFail:
        return Tone::Congestion;
    }

    return Tone::Congestion;
}

} // namespace

// One call. Leg A placed it. Leg B is the called mobile; it is null if a fallback endpoint
// is the far end, or after the called mobile has left the call.
struct CallRouter::Call
{
    explicit Call(ToneSet toneSet) : tone(toneSet) {}

    CallRef refA = 0;
    CallRef refB = 0;
    MobileLeg* legA = nullptr;
    MobileLeg* legB = nullptr;
    std::string numberA;
    std::string numberB;
    std::string dialled;        // as leg A dialled it (rewritten by a rule)
    bool refused = false;       // refused at the setup (a rule, no rule): the caller was told why there
    bool proceeded = false;     // leg A has been told "proceeding"
    bool connected = false;
    // Events from the far end that happened before leg A was told "proceeding". They are
    // passed on right after it, in this order.
    bool alertingPending = false;
    bool answerPending = false;
    bool endPending = false;
    Cause endCause = Cause::Normal;
    std::unique_ptr<AudioEndpoint> endpoint;
    ToneGenerator tone;         // plays to leg A
    std::deque<float> toA;      // mobile to mobile audio waiting for leg A
    std::deque<float> toB;      // mobile to mobile audio waiting for leg B
    std::unique_ptr<Timer> proceedingTimer;
    std::unique_ptr<Timer> answerTimer;
    std::unique_ptr<Timer> toneTimer;
    std::unique_ptr<Timer> checkTimer;      // a fallback endpoint: finished
    std::unique_ptr<Timer> limitTimer;      // a fallback endpoint: the time limit
    // call waiting
    std::string shown;          // the caller's number as the called phone is given it
    CallRef line = 0;           // a call that waits or is held for a phone in another call: the phone's link
                                // (no leg on its side: its speech goes by the link while it is the active one)
    bool waiting = false;       // not taken by the phone yet (the caller hears ringback)
    std::unique_ptr<Timer> waitTimer;
    bool recalling = false;     // the phone hung up with this call held: it is called again for it
    CallRef phoneRef = 0;       // recalling: the phone's new reference
    std::unique_ptr<Timer> recallTimer;     // the phone is called again after its link has cleared
    MobileLeg* recallLeg = nullptr;         // the phone's leg it calls then (detach ends the call)
};

// The phone is called again for its other call this long after its link ended (its radio clears first).
constexpr double kRecallDelay = 3.0;

// The phone's link while it has a second call: the call it had first (on the link's reference) and
// the waiting or held one, which of them it talks in, the call waiting tone.
struct CallRouter::Line
{
    explicit Line(ToneSet toneSet) : tone(toneSet) {}

    MobileLeg* leg = nullptr;
    std::string number;
    CallRef first = 0;          // refA of the call the link belongs to
    CallRef other = 0;          // refA of the waiting or held call
    bool otherActive = false;   // the phone talks in the other call (the first is held)
    ToneGenerator tone;         // call waiting, over the phone's call while the other waits
};

CallRouter::CallRouter(TimerService& timers, ToneSet toneSet) :
    m_timers(timers),
    m_fallback(Fallback::Music),
    m_answerDelay(0.0),
    m_toneTimeout(kDefaultToneTimeout),
    m_toneSet(toneSet),
    m_nextRef(1)
{
}

CallRouter::~CallRouter() = default;

void CallRouter::setFallback(Fallback fallback)
{
    m_fallback = fallback;
    m_factory = nullptr;
}

void CallRouter::setFallbackFactory(EndpointFactory factory)
{
    m_factory = std::move(factory);
}

std::unique_ptr<AudioEndpoint> CallRouter::makeFallbackEndpoint()
{
    if (m_factory) {
        return m_factory();
    }

    if (m_fallback == Fallback::Echo) {
        return std::unique_ptr<AudioEndpoint>(new EchoEndpoint());
    }

    return std::unique_ptr<AudioEndpoint>(new MusicEndpoint());
}

void CallRouter::deliver(const Notification& n)
{
    switch (n.type)
    {
    case Notification::Type::Setup:
        n.leg->setup(n.callref, n.callerId, n.callerType, n.dialed);
        break;
    case Notification::Type::Proceeding:
        n.leg->proceeding(n.callref);
        break;
    case Notification::Type::Alerting:
        n.leg->alerting(n.callref);
        break;
    case Notification::Type::Answer:
        n.leg->answer(n.callref);
        break;
    case Notification::Type::Release:
        n.leg->release(n.callref, n.cause);
        break;
    case Notification::Type::Failed:
        n.leg->failed(n.callref, n.cause);
        break;
    case Notification::Type::Waiting:
        n.leg->callWaiting(n.callref, n.callerId);
        break;
    }
}

void CallRouter::emitNotification(Notification&& notification)
{
    // The end of the call a phone's link belongs to (its far end hung up, the call limit) while it
    // has a second call: talking in that one, the phone keeps the link for it; else the link ends
    // and the phone is called again for the other.
    Line* line = nullptr;
    if ((notification.type == Notification::Type::Release) && !m_lines.empty())
    {
        auto it = m_lines.find(notification.callref);
        if ((it != m_lines.end()) && (it->second->leg == notification.leg)) {
            line = it->second.get();
        }
    }
    if (line)
    {
        std::unique_ptr<Line> ended = std::move(m_lines[notification.callref]);
        m_lines.erase(notification.callref);
        Call* other = findByA(ended->other);
        if (other && ended->otherActive && other->connected)
        {
            other->legB = ended->leg;
            other->refB = notification.callref;
            other->line = 0;
            return;
        }
        const CallRef lineRef = notification.callref;
        if (m_handler) {
            m_handler(std::move(notification));
        } else {
            deliver(notification);
        }
        other = findByA(ended->other);
        if (other) {
            scheduleRecall(other, ended->leg, ended->number, lineRef);
        }
        return;
    }

    if (m_handler) {
        m_handler(std::move(notification));
    } else {
        deliver(notification);
    }
}

void CallRouter::notify(Notification::Type type, MobileLeg* leg, CallRef callref, Cause cause)
{
    Notification n;
    n.type = type;
    n.leg = leg;
    n.callref = callref;
    n.cause = cause;
    emitNotification(std::move(n));
}

bool CallRouter::registerSubscriber(const std::string& number, MobileLeg& leg)
{
    if (number.empty()) {
        return false;
    }

    m_subscribers[number] = &leg;
    return true;
}

bool CallRouter::unregisterSubscriber(const std::string& number, MobileLeg& leg)
{
    auto it = m_subscribers.find(number);

    if ((it != m_subscribers.end()) && (it->second == &leg))
    {
        m_subscribers.erase(it);
        return true;
    }

    return false;
}

bool CallRouter::isRegistered(const std::string& number) const
{
    return m_subscribers.find(number) != m_subscribers.end();
}

std::vector<std::string> CallRouter::detach(MobileLeg& leg)
{
    std::vector<std::string> removed;

    for (auto it = m_subscribers.begin(); it != m_subscribers.end();)
    {
        if (it->second == &leg)
        {
            removed.push_back(it->first);
            it = m_subscribers.erase(it);
        }
        else
        {
            ++it;
        }
    }

    // a call waiting or held for a phone of this leg: its caller is released (not reachable)
    for (auto it = m_lines.begin(); it != m_lines.end();)
    {
        if (it->second->leg != &leg)
        {
            ++it;
            continue;
        }
        const CallRef other = it->second->other;
        it = m_lines.erase(it);
        if (Call* c = findByA(other))
        {
            c->line = 0;
            if (c->waiting)
            {
                c->waiting = false;
                c->waitTimer.reset();
                farEnd(other, Cause::OutOfOrder);
            }
            else
            {
                std::unique_ptr<Call> ended = takeCall(other);
                notify(Notification::Type::Release, ended->legA, ended->refA, Cause::OutOfOrder);
            }
        }
    }

    // a call the phone of this leg was to be called again for: its far end is released
    for (;;)
    {
        auto it = std::find_if(m_calls.begin(), m_calls.end(),
            [&leg](const std::unique_ptr<Call>& c) { return c->recallTimer && c->recallLeg == &leg; });
        if (it == m_calls.end()) {
            break;
        }
        Call& c = **it;
        const bool phoneA = c.legA == &leg;
        MobileLeg* far = phoneA ? c.legB : c.legA;
        const CallRef farRef = phoneA ? c.refB : c.refA;
        std::unique_ptr<Call> ended = takeCall(c.refA);
        if (far && far != &leg) {
            notify(Notification::Type::Release, far, farRef, Cause::OutOfOrder);
        }
    }

    for (;;)
    {
        auto it = std::find_if(m_calls.begin(), m_calls.end(),
            [&leg](const std::unique_ptr<Call>& c) { return (c->legA == &leg) || (c->legB == &leg); });

        if (it == m_calls.end()) {
            break;
        }

        const CallRef refA = (*it)->refA;

        if ((*it)->legA == &leg)
        {
            std::unique_ptr<Call> call = takeCall(refA);

            if (call->legB) {
                notify(Notification::Type::Release, call->legB, call->refB, Cause::OutOfOrder);
            }
        }
        else
        {
            farEnd(refA, Cause::OutOfOrder);    // clears legB, so the loop ends
        }
    }

    return removed;
}

CallRef CallRouter::allocateRef()
{
    CallRef ref = m_nextRef++;

    if (m_nextRef == 0) {
        m_nextRef = 1;
    }

    return ref;
}

CallRouter::Call* CallRouter::findCall(CallRef callref) const
{
    if (callref == 0) {
        return nullptr;
    }

    for (const auto& c : m_calls)
    {
        if ((c->refA == callref) || (c->refB == callref)) {
            return c.get();
        }
    }

    return nullptr;
}

std::unique_ptr<CallRouter::Call> CallRouter::takeCall(CallRef callref)
{
    for (auto it = m_calls.begin(); it != m_calls.end(); ++it)
    {
        if (((*it)->refA == callref) || ((*it)->refB == callref))
        {
            std::unique_ptr<Call> call = std::move(*it);
            m_calls.erase(it);
            forgetBusy(call->numberA);
            forgetBusy(call->numberB);
            // a waiting or held call that ends: the phone has its first call only again (it talks
            // in that one, held or not)
            if (call->line)
            {
                auto line = m_lines.find(call->line);
                if ((line != m_lines.end()) && (line->second->other == call->refA)) {
                    m_lines.erase(line);
                }
            }
            return call;
        }
    }

    return nullptr;
}

CallRouter::Call* CallRouter::findByA(CallRef refA) const
{
    if (refA == 0) {
        return nullptr;
    }
    for (const auto& c : m_calls)
    {
        if (c->refA == refA) {
            return c.get();
        }
    }
    return nullptr;
}

void CallRouter::setCallWaiting(bool on, double timeout, const std::string& except)
{
    m_callWaiting = on;
    m_waitTimeout = timeout;
    m_noWaiting = except;
}

// The phone's side of a connected call it is in, if a call may wait for it there (none waits or is
// held yet, it is not called again for one): 0 if not.
CallRef CallRouter::waitableLine(MobileLeg* leg, const std::string& number) const
{
    if (!m_callWaiting || number.empty() || number == m_noWaiting) {
        return 0;
    }
    for (const auto& c : m_calls)
    {
        if (!c->connected || c->recalling || c->line) {
            continue;
        }
        CallRef side = 0;
        if (c->legB == leg && c->numberB == number) {
            side = c->refB;
        } else if (c->legA == leg && c->numberA == number) {
            side = c->refA;
        }
        if (side)
        {
            // one second call per call: not when the other end already has one waiting or held on it
            const bool taken = std::any_of(m_lines.begin(), m_lines.end(),
                [&c](const std::pair<const CallRef, std::unique_ptr<Line>>& l) { return l.second->first == c->refA; });
            return (taken || m_lines.count(side)) ? 0 : side;
        }
    }
    return 0;
}

void CallRouter::forgetBusy(const std::string& number)
{
    if (number.empty()) {
        return;
    }

    auto it = m_busy.find(number);

    if (it != m_busy.end()) {
        m_busy.erase(it);
    }
}

CallRouter::SetupResult CallRouter::setup(MobileLeg& origin, const std::string& callerId, const std::string& dialed,
                                          MobileLeg* called, std::unique_ptr<AudioEndpoint> endpoint, Cause refuse,
                                          const std::string& shownCaller)
{
    if (dialed.empty()) {
        return SetupResult{0, Cause::InvalidNumber};
    }

    std::unique_ptr<Call> call(new Call(m_toneSet));
    call->legA = &origin;
    call->dialled = dialed;
    call->refused = refuse != Cause::Normal;
    // a caller from the outside (SIP) does not make its number busy
    if (origin.numberBusyInCall()) {
        call->numberA = callerId;
    }

    MobileLeg* target = nullptr;
    bool busy = false;
    CallRef waitOn = 0;         // call waiting: the link of the phone in its call
    MobileLeg* waitLeg = nullptr;
    auto sub = m_subscribers.find(dialed);
    call->shown = shownCaller.empty() ? callerId : shownCaller;

    if (refuse != Cause::Normal)
    {
        // "proceeding" first, then the tone of the cause, as for a busy mobile
        call->endPending = true;
        call->endCause = refuse;
    }
    else if (endpoint)
    {
        call->endpoint = std::move(endpoint);
    }
    else if (called)
    {
        if (called == &origin)
        {
            busy = true;
        }
        else if (called->numberBusyInCall() && m_busy.count(dialed) > 0)
        {
            // the leg a dialplan rule names ("a phone, to the phone") waits like a subscriber
            waitOn = waitableLine(called, dialed);
            waitLeg = called;
            busy = waitOn == 0;
        }
        else
        {
            target = called;
        }
    }
    else if (sub != m_subscribers.end())
    {
        if ((sub->second == &origin) || (m_busy.count(dialed) > 0))
        {
            waitOn = (sub->second == &origin) ? 0 : waitableLine(sub->second, dialed);
            waitLeg = sub->second;
            busy = waitOn == 0;
        }
        else
        {
            target = sub->second;
        }
    }
    else
    {
        call->endpoint = makeFallbackEndpoint();

        if (!call->endpoint) {
            return SetupResult{0, Cause::NoChannel};
        }
    }

    call->refA = allocateRef();

    if (target)
    {
        call->refB = allocateRef();
        call->legB = target;
        // a number of the outside (SIP) is not busy for the next call to it
        if (target->numberBusyInCall())
        {
            call->numberB = dialed;
            m_busy.insert(dialed);
        }
    }

    if (busy)
    {
        // The caller is told "proceeding" first, then hears busy tone.
        call->endPending = true;
        call->endCause = Cause::Busy;
    }

    if (waitOn)
    {
        // it waits for the phone in its call: the caller hears ringback, the phone the call waiting
        // tone; the phone stays busy for a third call
        call->line = waitOn;
        call->waiting = true;
        call->numberB = dialed;
        m_busy.insert(dialed);
        call->alertingPending = true;
        std::unique_ptr<Line> line(new Line(m_toneSet));
        line->leg = waitLeg;
        line->number = dialed;
        line->first = findCall(waitOn)->refA;
        line->other = call->refA;
        line->tone.setTone(Tone::CallWaiting);
        m_lines[waitOn] = std::move(line);
        const CallRef refA = call->refA;
        call->waitTimer.reset(new Timer(m_timers, [this, refA] { onWaitTimeout(refA); }));
        call->waitTimer->start(m_waitTimeout);
    }

    if (!call->numberA.empty()) {
        m_busy.insert(callerId);
    }

    const CallRef refA = call->refA;
    const CallRef refB = call->refB;

    // The origin leg is told "proceeding" from the next timer run, after it has the call reference.
    call->proceedingTimer.reset(new Timer(m_timers, [this, refA] { onProceeding(refA); }));
    call->proceedingTimer->start(0.0);
    m_calls.push_back(std::move(call));

    if (target)
    {
        Notification n;
        n.type = Notification::Type::Setup;
        n.leg = target;
        n.callref = refB;
        n.callerId = shownCaller.empty() ? callerId : shownCaller;
        n.callerType = n.callerId.empty() ? NumberType::NotAvailable : NumberType::Subscriber;
        n.dialed = dialed;
        emitNotification(std::move(n));     // may call back into the router; the call is not touched after this
    }
    else if (waitOn)
    {
        Notification n;
        n.type = Notification::Type::Waiting;
        n.leg = waitLeg;
        n.callref = waitOn;
        n.callerId = shownCaller.empty() ? callerId : shownCaller;
        emitNotification(std::move(n));
    }

    return SetupResult{refA, Cause::Normal};
}

void CallRouter::onProceeding(CallRef refA)
{
    Call* call = findCall(refA);

    if (!call) {
        return;
    }

    call->proceeded = true;

    if (call->endpoint)
    {
        call->answerTimer.reset(new Timer(m_timers, [this, refA] { onEndpointAnswer(refA); }));
        call->answerTimer->start(m_answerDelay);
    }

    notify(Notification::Type::Proceeding, call->legA, refA);

    // With direct delivery the leg may have released the call from inside "proceeding",
    // so the call is looked up again before each step.
    call = findCall(refA);

    if (call && call->alertingPending)
    {
        call->alertingPending = false;
        farAlerting(refA);
        call = findCall(refA);
    }

    if (call && call->answerPending)
    {
        call->answerPending = false;
        farAnswer(refA);
        call = findCall(refA);
    }

    if (call && call->endPending)
    {
        call->endPending = false;
        farEnd(refA, call->endCause);
    }
}

void CallRouter::onEndpointAnswer(CallRef refA)
{
    Call* call = findCall(refA);

    if (!call || call->connected) {
        return;
    }

    call->connected = true;
    notify(Notification::Type::Answer, call->legA, refA);
    if (call->endpoint)
    {
        // the endpoint's end is looked at five times a second
        call->checkTimer.reset(new Timer(m_timers, [this, refA] { onEndpointCheck(refA); }));
        call->checkTimer->start(kEndpointCheck);
    }
    startLimit(refA);
}

void CallRouter::startLimit(CallRef refA, double seconds)
{
    Call* call = findCall(refA);

    if (call && m_callLimit > 0.0)
    {
        call->limitTimer.reset(new Timer(m_timers, [this, refA] { endEndpointCall(refA); }));
        call->limitTimer->start(seconds >= 0.0 ? seconds : m_callLimit);
    }
}

void CallRouter::onEndpointCheck(CallRef refA)
{
    Call* call = findCall(refA);

    if (!call || !call->endpoint) {
        return;
    }
    if (call->endpoint->finished())
    {
        endEndpointCall(refA);
        return;
    }
    call->checkTimer->start(kEndpointCheck);
}

// The call ends normally on both sides (an endpoint that finished, the time limit).
void CallRouter::endEndpointCall(CallRef refA)
{
    if (!findCall(refA)) {
        return;
    }
    std::unique_ptr<Call> ended = takeCall(refA);
    notify(Notification::Type::Release, ended->legA, refA, Cause::Normal);
    if (ended->legB) {
        notify(Notification::Type::Release, ended->legB, ended->refB, Cause::Normal);
    }
}

void CallRouter::farAlerting(CallRef refA)
{
    Call* call = findCall(refA);

    if (!call || call->connected) {
        return;
    }

    call->tone.setTone(Tone::Ringback);
    notify(Notification::Type::Alerting, call->legA, refA);
}

void CallRouter::farAnswer(CallRef refA)
{
    Call* call = findCall(refA);

    if (!call || call->connected) {
        return;
    }

    call->connected = true;
    call->tone.setTone(Tone::Off);
    notify(Notification::Type::Answer, call->legA, refA);
    startLimit(refA);
}

// The called side is gone: the called mobile released the call or its channel vanished,
// or the called mobile was busy from the start.
void CallRouter::farEnd(CallRef refA, Cause cause)
{
    Call* call = findCall(refA);

    if (!call) {
        return;
    }

    call->legB = nullptr;
    call->refB = 0;
    forgetBusy(call->numberB);
    call->numberB.clear();

    if (!call->proceeded)
    {
        call->endPending = true;
        call->endCause = cause;
        return;
    }

    if (call->connected || (cause == Cause::Normal))
    {
        std::unique_ptr<Call> ended = takeCall(refA);
        notify(Notification::Type::Release, ended->legA, refA, cause);
        return;
    }

    call->tone.setTone(toneForCause(cause));
    call->toneTimer.reset(new Timer(m_timers, [this, refA, cause] { onToneTimeout(refA, cause); }));
    call->toneTimer->start(m_toneTimeout);
    // the caller's number and the number it dialled go with it, for the network to show (no caller
    // for one from SIP, nor for a call refused at its setup: the network said why then)
    Notification n;
    n.type = Notification::Type::Failed;
    n.leg = call->legA;
    n.callref = refA;
    n.cause = cause;
    n.callerId = call->refused ? std::string() : call->numberA;
    n.dialed = call->dialled;
    emitNotification(std::move(n));
}

void CallRouter::onToneTimeout(CallRef refA, Cause cause)
{
    std::unique_ptr<Call> ended = takeCall(refA);

    if (ended) {
        notify(Notification::Type::Release, ended->legA, refA, cause);
    }
}

void CallRouter::alerting(CallRef callref)
{
    Call* call = findCall(callref);

    // the phone called again for a held call rings: the far end was answered long ago
    if (call && call->recalling) {
        return;
    }
    if (!call || !call->legB || (call->refB != callref)) {
        return;
    }

    if (!call->proceeded) {
        call->alertingPending = true;
    } else {
        farAlerting(call->refA);
    }
}

void CallRouter::answer(CallRef callref)
{
    Call* call = findCall(callref);

    // the phone called again for a held call answers: they talk again (the far end is not told)
    if (call && call->recalling && call->phoneRef == callref)
    {
        call->recalling = false;
        call->phoneRef = 0;
        call->toA.clear();
        call->toB.clear();
        return;
    }
    if (!call || !call->legB || (call->refB != callref) || call->connected) {
        return;
    }

    if (!call->proceeded) {
        call->answerPending = true;
    } else {
        farAnswer(call->refA);
    }
}

void CallRouter::release(CallRef callref, Cause cause)
{
    // the phone hangs up while it has a second call
    if (m_lines.count(callref))
    {
        phoneHangsUp(callref);
        return;
    }
    releaseCall(callref, cause);
}

void CallRouter::releaseCall(CallRef callref, Cause cause)
{
    Call* call = findCall(callref);

    if (!call) {
        return;
    }

    if (call->refA == callref)
    {
        // The calling mobile hangs up. The called mobile, if still part of the call, is released.
        std::unique_ptr<Call> ended = takeCall(callref);

        if (ended->legB) {
            notify(Notification::Type::Release, ended->legB, ended->refB, cause);
        }
    }
    else
    {
        farEnd(call->refA, cause);
    }
}

void CallRouter::audioFromMobile(CallRef callref, const float* samples, int count)
{
    // a phone with a second call talks in the one that is active
    if (!m_lines.empty())
    {
        auto line = m_lines.find(callref);
        if (line != m_lines.end() && line->second->otherActive)
        {
            if (Call* other = findByA(line->second->other)) {
                pushAudio(other->toA, samples, count);
            }
            return;
        }
    }

    Call* call = findCall(callref);

    if (!call || !call->connected || (call->recalling && call->phoneRef == callref)) {
        return;
    }

    if (call->endpoint) {
        call->endpoint->fromMobile(samples, count);
    } else if (call->refA == callref) {
        pushAudio(call->toB, samples, count);
    } else {
        pushAudio(call->toA, samples, count);
    }
}

void CallRouter::audioToMobile(CallRef callref, float* samples, int count)
{
    // a phone with a second call hears the one that is active, and the call waiting tone over it
    // while the other waits
    if (!m_lines.empty())
    {
        auto it = m_lines.find(callref);
        if (it != m_lines.end())
        {
            Line& line = *it->second;
            Call* other = findByA(line.other);
            if (line.otherActive && other) {
                popAudio(other->toB, samples, count);
            } else {
                audioToMobileOf(callref, samples, count);
            }
            if (other && other->waiting)
            {
                std::vector<float> tone(static_cast<size_t>(count));
                line.tone.generate(tone.data(), count);
                for (int i = 0; i < count; i++) {
                    samples[i] += tone[static_cast<size_t>(i)];
                }
            }
            return;
        }
    }
    audioToMobileOf(callref, samples, count);
}

void CallRouter::audioToMobileOf(CallRef callref, float* samples, int count)
{
    Call* call = findCall(callref);

    // the phone called again for a held call: nothing until it answers
    if (call && call->recalling && call->phoneRef == callref) {
        call = nullptr;
    }
    if (!call)
    {
        std::fill(samples, samples + count, 0.0f);
        return;
    }

    // Progress tones go to the calling mobile only.
    if ((call->refA == callref) && (call->tone.tone() != Tone::Off))
    {
        call->tone.generate(samples, count);
        return;
    }

    if (!call->connected)
    {
        std::fill(samples, samples + count, 0.0f);
        return;
    }

    if (call->endpoint) {
        call->endpoint->toMobile(samples, count);
    } else if (call->refA == callref) {
        popAudio(call->toA, samples, count);
    } else {
        popAudio(call->toB, samples, count);
    }
}

// ---- call waiting ----

bool CallRouter::waitingAction(const std::string& number, WaitingAction action)
{
    auto it = std::find_if(m_lines.begin(), m_lines.end(),
        [&number](const std::pair<const CallRef, std::unique_ptr<Line>>& l) { return l.second->number == number; });
    if (it == m_lines.end()) {
        return false;
    }
    const CallRef lineRef = it->first;
    Line& line = *it->second;
    Call* first = findByA(line.first);
    Call* other = findByA(line.other);
    if (!first || !other) {
        return false;
    }

    switch (action)
    {
    case WaitingAction::Swap:
        if (other->waiting)
        {
            // the waiting call is taken: its caller is answered (after its "proceeding"), the
            // first call is held
            other->waiting = false;
            other->waitTimer.reset();
            line.tone.setTone(Tone::Off);
            if (other->proceeded) {
                farAnswer(other->refA);
            } else {
                other->answerPending = true;
            }
            line.otherActive = true;
        }
        else
        {
            line.otherActive = !line.otherActive;
        }
        // what the held one said meanwhile is not played
        other->toB.clear();
        first->toA.clear();
        first->toB.clear();
        return true;

    case WaitingAction::ReleaseAndTake:
        if (line.otherActive)
        {
            // it ends the other call (it talks in it) and is back in its first one
            m_lines.erase(it);
            std::unique_ptr<Call> ended = takeCall(other->refA);
            notify(Notification::Type::Release, ended->legA, ended->refA, Cause::Normal);
            return true;
        }
        else
        {
            // it ends its first call; the other becomes its call on the link
            const std::unique_ptr<Line> ended(std::move(it->second));
            m_lines.erase(it);
            if (other->waiting)
            {
                other->waiting = false;
                other->waitTimer.reset();
                if (other->proceeded) {
                    farAnswer(other->refA);
                } else {
                    other->answerPending = true;
                }
            }
            std::unique_ptr<Call> gone = takeCall(first->refA);
            if (gone->refA == lineRef)
            {
                if (gone->legB) {
                    notify(Notification::Type::Release, gone->legB, gone->refB, Cause::Normal);
                }
            }
            else
            {
                notify(Notification::Type::Release, gone->legA, gone->refA, Cause::Normal);
            }
            other->legB = ended->leg;
            other->refB = lineRef;
            other->line = 0;
            other->toB.clear();
            return true;
        }

    case WaitingAction::Refuse:
        if (!other->waiting) {
            return false;
        }
        m_lines.erase(it);
        other->waiting = false;
        other->waitTimer.reset();
        other->line = 0;
        farEnd(other->refA, Cause::Busy);
        return true;
    }
    return false;
}

// The phone hangs up while it has a second call: the call it talks in ends (its far end is released);
// it is called again for the other one.
void CallRouter::phoneHangsUp(CallRef lineRef)
{
    const std::unique_ptr<Line> line(std::move(m_lines[lineRef]));
    m_lines.erase(lineRef);
    Call* other = findByA(line->other);

    if (line->otherActive && other)
    {
        std::unique_ptr<Call> ended = takeCall(other->refA);
        notify(Notification::Type::Release, ended->legA, ended->refA, Cause::Normal);
        if (Call* first = findByA(line->first)) {
            scheduleRecall(first, line->leg, line->number, lineRef);
        }
        return;
    }
    releaseCall(lineRef, Cause::Normal);
    if ((other = findByA(line->other)) != nullptr) {
        scheduleRecall(other, line->leg, line->number, lineRef);
    }
}

// The call stays (its far end on hold or hearing ringback) until the phone is called again for it.
void CallRouter::scheduleRecall(Call* call, MobileLeg* leg, const std::string& number, CallRef oldRef)
{
    const CallRef refA = call->refA;
    call->waitTimer.reset();
    // no call waits on its old reference meanwhile
    if (!call->line) {
        call->recalling = true;
    }
    call->recallLeg = leg;
    call->recallTimer.reset(new Timer(m_timers, [this, refA, leg, number, oldRef] {
        if (Call* c = findByA(refA)) {
            recallPhone(c, leg, number, oldRef);
        }
    }));
    call->recallTimer->start(kRecallDelay);
}

// The phone is called again for a call that waited or was held (its link ended): it rings; a call that
// waited is answered by its answer as any call, a held one goes on without telling the far end again.
void CallRouter::recallPhone(Call* call, MobileLeg* leg, const std::string& number, CallRef oldRef)
{
    const CallRef ref = allocateRef();
    std::string shown;

    if (call->line)
    {
        // the waiting or held call: the phone's side gets a leg now
        call->line = 0;
        call->legB = leg;
        call->refB = ref;
        call->waitTimer.reset();
        shown = call->shown;
        if (call->waiting) {
            call->waiting = false;
        } else {
            call->recalling = true;
            call->phoneRef = ref;
        }
    }
    else
    {
        // the call the link belonged to, held: the phone's side gets a new reference
        if (call->refA == oldRef)
        {
            call->refA = ref;
            shown = call->dialled;
            // its timers run on the calling side's reference
            if (call->checkTimer)
            {
                call->checkTimer.reset(new Timer(m_timers, [this, ref] { onEndpointCheck(ref); }));
                call->checkTimer->start(kEndpointCheck);
            }
            if (call->limitTimer) {
                startLimit(ref, call->limitTimer->remaining());     // the time left, not the whole limit again
            }
        }
        else
        {
            call->refB = ref;
            shown = call->shown;
        }
        call->recalling = true;
        call->phoneRef = ref;
    }

    Notification n;
    n.type = Notification::Type::Setup;
    n.leg = leg;
    n.callref = ref;
    n.callerId = shown;
    n.callerType = shown.empty() ? NumberType::NotAvailable : NumberType::Subscriber;
    n.dialed = number;
    emitNotification(std::move(n));
}

void CallRouter::onWaitTimeout(CallRef refA)
{
    Call* call = findByA(refA);

    if (!call || !call->waiting) {
        return;
    }
    // nobody took it: its caller is released (not reachable)
    m_lines.erase(call->line);
    call->waiting = false;
    call->line = 0;
    farEnd(refA, Cause::OutOfOrder);
}

} // namespace modemcellular
