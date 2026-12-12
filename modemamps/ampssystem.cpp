///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016 Andreas Eversberg <jolly@eversberg.eu>                     //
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

#include "ampssystem.h"

#include <algorithm>
#include <cstdio>

#include "ampsfvc.h"
#include "ampsmessages.h"
#include "ampstrace.h"

namespace modemamps
{

const char *ampsModeName(AmpsMode mode)
{
    switch (mode)
    {
    case AmpsMode::Off: return "off";
    case AmpsMode::Control: return "control";
    case AmpsMode::Audio: return "audio";
    case AmpsMode::Silence: return "silence";
    case AmpsMode::Frame: return "frame";
    }
    return "";
}

std::string AmpsSubscriber::number(AmpsVariant variant) const
{
    return ReccAssembler::min2Digits(min2) + ReccAssembler::min1Digits(variant, min1);
}

const char *AmpsSystem::stateName(State state)
{
    switch (state)
    {
    // by the words of TIA/EIA-553-A 3.6 (the base station's call processing); a message waiting to
    // go out and the message on the air are one step
    case State::RegisterAck:
    case State::RegisterAckSend: return "Order confirmation (registration)";
    case State::Reorder:
    case State::ReorderSend: return "Reorder";
    case State::MoAssign:
    case State::MoAssignSend: return "Initial voice channel designation (origination)";
    case State::MoAssignConfirm: return "Initial voice channel confirmation (origination)";
    case State::Page:
    case State::PageSend: return "Page";
    case State::PageReply: return "Page, awaiting Page Response";
    case State::Reject:
    case State::RejectSend: return "Release (page response)";
    case State::MtAssign:
    case State::MtAssignSend: return "Initial voice channel designation (page response)";
    case State::MtAssignConfirm: return "Initial voice channel confirmation (page response)";
    case State::MtAlert:
    case State::MtAlertSend:
    case State::MtAlertConfirm: return "Alerting: Waiting for order";
    case State::MtAnswerWait: return "Alerting: Waiting for answer";
    case State::Call: return "Conversation";
    case State::Release:
    case State::ReleaseSend: return "Release";
    case State::Handoff: return "Conversation: Handoff";
    case State::Order:
    case State::OrderSend: return "Order";
    }
    return "";
}

// What a timer of a transaction waits for
enum class TimerKind
{
    None,
    Sat,            // the SAT of the phone on the new voice channel (SAT_TO1)
    Fade,           // the SAT lost or wrong in a call (SAT_TO2)
    StRelease,      // the signalling tone lasting: the phone releases (ST_RELEASE_TIME)
    Release,        // the phone confirming our release (RELEASE_TIMER)
    Page,           // the page response (PAGE_TO1, PAGE_TO2)
    Alert,          // the phone's tone after the alert order (ALERT_TO)
    Answer,         // the phone ringing, its answer (ANSWER_TO)
    Handoff         // the phone's SAT on the new voice channel after the handoff order
};

struct AmpsSystem::Transaction
{
    Transaction(modemcellular::TimerService& timers, AmpsSystem& system) :
        timer(timers, [this, &system]() { system.timeout(this); }),
        flashTimer(timers, [this, &system]() { system.askCalledAddress(this); }),
        gateTimer(timers, [this, &system]() { system.toneGateTimeout(this); })
    {
    }

    AmpsSubscriber subscriber;
    State state = State::RegisterAck;
    int channel = -1;
    int voiceChannel = -1;
    uint8_t msgType = 0;
    uint8_t ordq = 0;
    uint8_t order = 0;
    modemcellular::Timer timer;
    TimerKind kind = TimerKind::None;
    double stStart = -1.0;              // the signalling tone came on, -1 not on
    bool mt = false;                    // a call to the phone, not answered yet
    int pageTry = 1;
    bool registerAckFirst = false;      // a paged phone registered: its confirmation (order, ordq, msgType) goes before the page
    int alertTry = 1;
    std::string callerId;               // of a call to the phone
    std::string dialled;                // of a call from the phone: the number it dialled
    std::vector<uint64_t> fvcWords;     // the words of an FVC message still to go (alert with info)
    std::vector<uint64_t> fvcOrders;    // orders of the tester to go on the FVC (audit, power, message waiting)
    AmpsMode afterOrders = AmpsMode::Off;   // the mode of the voice channel before them, Off none
    modemcellular::Timer flashTimer;    // a flash: the called address asked for after it (1 s), then its window
    double flashEnd = -1.0;             // when the last flash ended (its tone off), -1 none
    bool calledAddressAsked = false;    // Send Called-Address sent, the phone's answer awaited
    int handoffTo = -1;                 // the voice channel of a handoff, -1 none
    bool toneGate = false;              // the fast detector sees the phone's tone (the conversation)
    modemcellular::Timer gateTimer;     // the slow detector to confirm it
};

AmpsSystem::AmpsSystem(const modemcellular::Clock& clock, const AmpsSystemConfig& config) :
    m_clock(clock),
    m_config(config),
    m_timers(clock)
{
    for (const AmpsChannelConfig& c : config.channels)
    {
        Channel ch;
        ch.config = c;
        ch.mode = (c.type == AmpsChannelType::Voice) ? AmpsMode::Off : AmpsMode::Control;
        m_channels.push_back(ch);
    }
}

AmpsSystem::~AmpsSystem() = default;

void AmpsSystem::log(const std::string& text)
{
    if (m_log) {
        m_log(text);
    }
}

AmpsSystem::Transaction* AmpsSystem::create(const AmpsSubscriber& subscriber, State state, int channel)
{
    m_transactions.push_back(std::make_unique<Transaction>(m_timers, *this));
    Transaction* t = m_transactions.back().get();
    t->subscriber = subscriber;
    t->state = state;
    t->channel = channel;
    log(subscriber.number(m_config.variant) + ": " + stateName(state));
    return t;
}

void AmpsSystem::destroy(Transaction* transaction)
{
    const int vc = transaction->voiceChannel;

    // a voice channel keyed for the designation that the phone never came to
    if (valid(vc) && !m_channels[vc].busy && m_channels[vc].mode == AmpsMode::Silence) {
        m_channels[vc].mode = AmpsMode::Off;
    }
    // the voice channel reserved for a handoff that did not end
    if (valid(transaction->handoffTo) && transaction->handoffTo != transaction->channel) {
        goIdle(transaction->handoffTo);
    }
    m_transactions.remove_if([transaction](const std::unique_ptr<Transaction>& t) { return t.get() == transaction; });
}

void AmpsSystem::goIdle(int channel)
{
    if (!valid(channel)) {
        return;
    }
    Channel& c = m_channels[channel];
    c.busy = false;
    c.sat = -1;
    c.mode = (c.config.type == AmpsChannelType::Voice) ? AmpsMode::Off : AmpsMode::Control;
}

void AmpsSystem::setState(Transaction* transaction, State state)
{
    const char *before = stateName(transaction->state);
    transaction->state = state;
    // the step by its name, once (a message waiting and then on the air is one step)
    if (std::string(before) != stateName(state)) {
        log(transaction->subscriber.number(m_config.variant) + ": " + stateName(state));
    }
}

AmpsSystem::Transaction* AmpsSystem::transactionOf(uint32_t min1, uint16_t min2)
{
    for (auto& t : m_transactions)
    {
        if (t->subscriber.min1 == min1 && t->subscriber.min2 == min2) {
            return t.get();
        }
    }
    return nullptr;
}

AmpsSystem::Transaction* AmpsSystem::transactionOn(int channel)
{
    for (auto& t : m_transactions)
    {
        if (t->channel == channel) {
            return t.get();
        }
    }
    return nullptr;
}

// a voice channel a transaction holds: designated from the moment it is chosen (the designation
// waiting or on the air, the channel not keyed yet), or reserved for a handoff
bool AmpsSystem::held(int channel) const
{
    for (const auto& t : m_transactions)
    {
        if (channel >= 0 && (t->voiceChannel == channel || t->handoffTo == channel)) {
            return true;
        }
    }
    return false;
}

// a free voice channel, else the combined channel (CC/PC/VC) that stops
// being the control channel for the call
int AmpsSystem::freeVoiceChannel() const
{
    int combined = -1;

    for (size_t i = 0; i < m_channels.size(); i++)
    {
        const Channel& c = m_channels[i];
        if (held(static_cast<int>(i))) {
            continue;
        }
        if (c.config.type == AmpsChannelType::Voice && !c.busy && c.mode == AmpsMode::Off) {
            return static_cast<int>(i);
        }
        if (c.config.type == AmpsChannelType::ControlPagingVoice && !c.busy && combined < 0) {
            combined = static_cast<int>(i);
        }
    }
    return combined;
}

// a channel as a voice channel: one of type VC, or the combined one carrying a call
bool AmpsSystem::voiceRole(int channel) const
{
    if (!valid(channel)) {
        return false;
    }
    const Channel& c = m_channels[channel];
    return c.config.type == AmpsChannelType::Voice || (c.config.type == AmpsChannelType::ControlPagingVoice && c.busy);
}

// the paging channel: a control channel not carrying a call (CC/PC/VC), -1 none
int AmpsSystem::pagingChannel() const
{
    for (size_t i = 0; i < m_channels.size(); i++)
    {
        if (m_channels[i].config.type != AmpsChannelType::Voice && !m_channels[i].busy) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void AmpsSystem::reorder(const AmpsSubscriber& subscriber, int channel)
{
    create(subscriber, State::Reorder, channel);
}

void AmpsSystem::receivedRecc(int channel, const ReccMessage& m)
{
    if (!valid(channel)) {
        return;
    }
    AmpsSubscriber subscriber;
    subscriber.min1 = m.min1;
    subscriber.min2 = m.min2;
    subscriber.esn = m.esn;
    subscriber.scm = m.scm;
    if (m_signalHandler && m.deviationHz > 0.0) {
        m_signalHandler(subscriber, m.deviationHz, m.offsetHz, m.spread);
    }

    const bool registration = m.order == kOrderRegistration && ((m.msgType == 0 && m.ordq <= 3) || (m.msgType == 1 && m.ordq == 3));
    const bool origination = m.t == 1 && m.order == kOrderPage && m.ordq == 0 && m.msgType == 0;
    const bool pageResponse = m.t == 0 && m.order == kOrderPage && m.ordq == 0 && m.msgType == 0;

    if (pageResponse)
    {
        Transaction* t = transactionOf(m.min1, m.min2);
        if (!t || (t->state != State::Page && t->state != State::PageSend && t->state != State::PageReply))
        {
            // a page response nobody paged for is rejected
            log(subscriber.number(m_config.variant) + ": page response without a page");
            if (!t) {
                create(subscriber, State::Reject, channel);
            }
            return;
        }
        t->timer.stop();
        t->kind = TimerKind::None;
        t->subscriber.esn = m.esn;
        t->subscriber.scm = m.scm;
        t->channel = channel;
        const int vc = freeVoiceChannel();
        if (vc < 0)
        {
            log(subscriber.number(m_config.variant) + ": page response, no voice channel free");
            callFailed(t, modemcellular::Cause::NoChannel);
            setState(t, State::Reject);
            return;
        }
        t->voiceChannel = vc;
        setState(t, State::MtAssign);
        return;
    }

    if (registration)
    {
        // A transaction of the phone ends (it is destroyed, its channel idle). The phone that
        // registers is in the System Access Task, not on a voice channel nor awaiting a designation
        // (553-A 2.6.3.7, 2.6.3.9): the network is told as for any end of the call (a call to the
        // phone not answered yet fails, a call the network knows is cleared); not for a release
        // already told, nor the orders of an idle phone.
        // A phone being paged that registers (not a power down) has come on line: the call to it
        // stays; its registration is confirmed, then it is paged again with all its tries (after the
        // confirmation it returns to Idle, 2.6.3.9, where a page with its MIN takes it to the System
        // Access Task with a page response, 2.6.2.2).
        Transaction* paged = transactionOf(m.min1, m.min2);
        if (paged && (!paged->mt || m.msgType == 1
            || (paged->state != State::Page && paged->state != State::PageSend && paged->state != State::PageReply))) {
            paged = nullptr;
        }
        if (paged)
        {
            log(subscriber.number(m_config.variant) + ": registers while it is paged, paged again");
            paged->timer.stop();
            paged->kind = TimerKind::None;
            paged->subscriber.esn = m.esn;
            paged->subscriber.scm = m.scm;
            paged->channel = channel;
            paged->pageTry = 1;
            paged->registerAckFirst = true;
            paged->msgType = m.msgType;
            paged->ordq = m.ordq;
            paged->order = m.order;
            if (paged->state == State::PageReply) {
                setState(paged, State::Page);
            }
        }
        else if (Transaction* old = transactionOf(m.min1, m.min2))
        {
            const int on = old->channel;
            const bool voice = voiceRole(on);
            const bool known = old->state == State::MoAssign || old->state == State::MoAssignSend || old->state == State::MoAssignConfirm
                || old->state == State::Call || old->state == State::Handoff;
            log(subscriber.number(m_config.variant) + ": registers, " + stateName(old->state) + " ended");
            if (old->mt) {
                callFailed(old, modemcellular::Cause::TempFail);
            } else if (known && m_clearHandler) {
                m_clearHandler(old->subscriber);
            }
            destroy(old);
            if (voice) {
                goIdle(on);
            }
        }
        if (!paged)
        {
            Transaction* t = create(subscriber, State::RegisterAck, channel);
            t->msgType = m.msgType;
            t->ordq = m.ordq;
            t->order = m.order;
        }
        if (m.msgType == 1) {
            m_registered.erase(subscriber.number(m_config.variant));
        } else {
            m_registered[subscriber.number(m_config.variant)] = subscriber;
        }
        if (m_registrationHandler) {
            m_registrationHandler(subscriber, m.msgType == 1);
        }
        return;
    }

    if (origination)
    {
        if (transactionOf(m.min1, m.min2))
        {
            log(subscriber.number(m_config.variant) + ": origination while a transaction is going on, ignored");
            return;
        }
        const int vc = freeVoiceChannel();
        if (vc < 0)
        {
            log(subscriber.number(m_config.variant) + ": call to " + m.dialled + ", no voice channel free");
            reorder(subscriber, channel);
            return;
        }
        if (!m_callHandler || !m_callHandler(subscriber, m.dialled))
        {
            log(subscriber.number(m_config.variant) + ": call to " + m.dialled + " refused");
            reorder(subscriber, channel);
            return;
        }
        log(subscriber.number(m_config.variant) + ": call to " + m.dialled);
        Transaction* t = create(subscriber, State::MoAssign, channel);
        t->voiceChannel = vc;
        t->dialled = m.dialled;
        return;
    }

    // the order confirmation of an idle phone, through system access with the order's fields (553-A
    // 2.6.2.3): Audit, Message Waiting (ORDQ 0), Abbreviated Alert (1/1/0)
    if (m.t == 0 && (m.order == kOrderAudit || (m.order == kOrderMessageWaiting && m.ordq == 0)
        || (m.order == kOrderAlert && m.ordq == 1 && m.msgType == 0)))
    {
        log(subscriber.number(m_config.variant) + ": " + (m.order == kOrderMessageWaiting ? std::string("Message Waiting") : ampsOrderName(m.order, m.ordq, 0))
            + " confirmed");
        return;
    }
    // 11010/100 with its MPCI (Table 3.7.1-1): with T 0 the confirmation of a Protocol Capability
    // Indicator order (MSG_TYPE 0; that order is not sent yet), with T 1 the phone's protocol
    // capability registration (MSG_TYPE 0, or 1 with Authentication Word C); logged only
    if (m.order == kOrderProtocolCapability && m.ordq == 4 && (m.msgType == 0 || (m.t == 1 && m.msgType == 1)))
    {
        static const char* const kMpci[] = {"553-A, 553 or IS-54A", "627 dual-mode", "IS-95 dual-mode", "IS-136 dual-mode"};
        log(subscriber.number(m_config.variant) + (m.t == 0 ? ": Protocol Capability Indicator confirmed" : ": protocol capability registration")
            + ": MPCI " + std::to_string(m.mpci) + ", " + kMpci[m.mpci & 3] + " mobile station");
        return;
    }

    log(subscriber.number(m_config.variant) + ": unsupported RECC message, ORDER " + std::to_string(m.order) + " ORDQ "
        + std::to_string(m.ordq) + " MSG_TYPE " + std::to_string(m.msgType));
}

// The transmitter asks for its next message when the one before is out: the transaction of that
// one goes on first. Then the transactions on the channel are served in turn: the first with a
// message to send; those waiting for the phone (a page for its response) are passed over and keep
// their place.
bool AmpsSystem::nextFocc(int channel, FoccMessage& message)
{
    if (!valid(channel)) {
        return false;
    }
    const SystemInfo& si = m_config.si;

    // the message on the air before is out (a step may end transactions: the list again)
    for (bool again = true; again;)
    {
        again = false;
        for (auto& p : m_transactions)
        {
            Transaction* t = p.get();
            if (t->channel != channel) {
                continue;
            }
            switch (t->state)
            {
            case State::RegisterAckSend:
            case State::ReorderSend:
            case State::RejectSend:
            case State::OrderSend:
                // sent: done (an order's confirmation on the RECC is only shown)
                destroy(t);
                again = true;
                break;
            case State::PageSend:
                // the phone registered while this page was on the air: its confirmation, then
                // the page again
                if (t->registerAckFirst)
                {
                    setState(t, State::Page);
                    break;
                }
                // sent: the time for the response (8 s, 4 s for the second page), and the
                // round trip of the radio
                setState(t, State::PageReply);
                t->kind = TimerKind::Page;
                t->timer.start((t->pageTry == 1 ? kPageTimeout1 : kPageTimeout2) + m_config.roundTrip);
                break;
            case State::MoAssignSend:
            case State::MtAssignSend:
                assignVoiceChannel(t);
                again = true;
                break;
            default:
                break;
            }
            if (again) {
                break;
            }
        }
    }
    // the combined channel (CC/PC/VC) that carries a call now sends no control channel messages
    if (m_channels[channel].mode != AmpsMode::Control) {
        return false;
    }

    for (auto& p : m_transactions)
    {
        Transaction* t = p.get();
        if (t->channel != channel) {
            continue;
        }
        const AmpsSubscriber& s = t->subscriber;

        switch (t->state)
        {
        case State::RegisterAck:
            setState(t, State::RegisterAckSend);
            message = FoccMessage::order(si.dcc, s.min1, s.min2, t->order, t->ordq, t->msgType);
            return true;
        case State::Reorder:
            setState(t, State::ReorderSend);
            message = FoccMessage::order(si.dcc, s.min1, s.min2, kOrderReorder, 0, 0);
            return true;
        case State::Reject:
            setState(t, State::RejectSend);
            message = FoccMessage::order(si.dcc, s.min1, s.min2, kOrderRelease, 0, 0);
            return true;
        case State::Order:
            // an audit or message waiting order: sent, the transaction is done (the phone's
            // confirmation on the RECC is only shown)
            setState(t, State::OrderSend);
            message = FoccMessage::order(si.dcc, s.min1, s.min2, t->order, t->ordq, t->msgType);
            return true;
        case State::Page:
            if (t->registerAckFirst)
            {
                // the registration's confirmation first (the page stays to go next)
                t->registerAckFirst = false;
                message = FoccMessage::order(si.dcc, s.min1, s.min2, t->order, t->ordq, t->msgType);
                return true;
            }
            setState(t, State::PageSend);
            message = FoccMessage::order(si.dcc, s.min1, s.min2, kOrderPage, 0, 0);
            return true;
        case State::MoAssign:
        case State::MtAssign:
        {
            // the voice channel is keyed (SAT, no speech) while its designation goes out; its SAT
            // detector starts afresh there (the channel's mode changes)
            Channel& vc = m_channels[t->voiceChannel];
            if (!vc.busy && vc.mode == AmpsMode::Off)
            {
                vc.mode = AmpsMode::Silence;
                vc.sat = -1;
            }
            setState(t, t->state == State::MoAssign ? State::MoAssignSend : State::MtAssignSend);
            message = FoccMessage::voiceChannel(si.dcc, s.min1, s.min2, static_cast<uint8_t>(vc.config.scc), si.vmac,
                static_cast<uint16_t>(vc.config.channel));
            return true;
        }
        default:
            // waiting for the phone (a page for its response): the next one
            break;
        }
    }
    return false;
}

// the transaction goes to the voice channel and waits for the SAT
void AmpsSystem::assignVoiceChannel(Transaction* t)
{
    const int vc = t->voiceChannel;

    if (!valid(vc) || m_channels[vc].busy)
    {
        log(t->subscriber.number(m_config.variant) + ": the voice channel is not free any more");
        if (t->mt) {
            callFailed(t, modemcellular::Cause::NoChannel);
        } else if (m_clearHandler) {
            m_clearHandler(t->subscriber);
        }
        destroy(t);
        return;
    }
    Channel& c = m_channels[vc];
    c.busy = true;
    c.mode = AmpsMode::Silence;
    // the combined channel (CC/PC/VC) carries the call: it is no control channel now, what still
    // waited to go out on it ends (a call to a phone for want of a channel, as startCall refuses
    // it then; a designation of an accepted call cleared)
    while (c.config.type != AmpsChannelType::Voice)
    {
        Transaction* o = nullptr;
        for (auto& p : m_transactions)
        {
            if (p.get() != t && p->channel == vc)
            {
                o = p.get();
                break;
            }
        }
        if (!o) {
            break;
        }
        log(o->subscriber.number(m_config.variant) + ": the control channel carries a call now, " + stateName(o->state) + " ended");
        if (o->mt) {
            callFailed(o, modemcellular::Cause::NoChannel);
        } else if ((o->state == State::MoAssign || o->state == State::MoAssignSend) && m_clearHandler) {
            m_clearHandler(o->subscriber);
        }
        destroy(o);
    }
    t->channel = vc;
    t->kind = TimerKind::Sat;
    t->timer.start(kSatTimeout1 + m_config.roundTrip);
    setState(t, t->mt ? State::MtAssignConfirm : State::MoAssignConfirm);
    // the phone takes the first repeat of the designation it decodes: its SAT may be there before
    // the designation is out (the detector reports it once); it confirms the channel now
    if (c.sat >= 0) {
        satChanged(vc, c.sat);
    }
}

// A phone that took the initial voice channel designation of its origination or page response
// registers by it when its R is 1 (553-A 2.6.3.8, the "success" of the autonomous registration
// update 2.6.3.11). R is REGH at home and REGR roaming, which only the phone knows: counted when
// both are 1.
void AmpsSystem::registeredByAccess(const AmpsSubscriber& subscriber)
{
    if (!m_config.si.regh || !m_config.si.regr) {
        return;
    }
    const std::string number = subscriber.number(m_config.variant);
    const bool known = m_registered.count(number) != 0;
    m_registered[number] = subscriber;
    if (!known)
    {
        log(number + ": registered by its call (R 1)");
        if (m_registrationHandler) {
            m_registrationHandler(subscriber, false);
        }
    }
}

void AmpsSystem::callFailed(Transaction* t, modemcellular::Cause cause)
{
    if (t->mt)
    {
        t->mt = false;
        if (m_failed) {
            m_failed(t->subscriber, cause);
        }
    }
}

bool AmpsSystem::startCall(const std::string& number, modemcellular::Cause* cause, const std::string& callerId)
{
    const auto refuse = [cause](modemcellular::Cause c) {
        if (cause) {
            *cause = c;
        }
        return false;
    };

    if (number.size() != 10 || number.find_first_not_of("0123456789") != std::string::npos) {
        return refuse(modemcellular::Cause::InvalidNumber);
    }
    AmpsSubscriber subscriber;
    subscriber.min2 = ReccAssembler::min2Of(number.substr(0, 3));
    subscriber.min1 = ReccAssembler::min1Of(m_config.variant, number.substr(3));
    const auto it = m_registered.find(number);
    if (it != m_registered.end()) {
        subscriber = it->second;
    }

    // the checks in turn: busy, a voice channel, the paging channel
    if (transactionOf(subscriber.min1, subscriber.min2)) {
        return refuse(modemcellular::Cause::Busy);
    }
    if (freeVoiceChannel() < 0) {
        return refuse(modemcellular::Cause::NoChannel);
    }
    const int pc = pagingChannel();     // a combined channel in a call cannot page
    if (pc < 0) {
        return refuse(modemcellular::Cause::NoChannel);
    }
    Transaction* t = create(subscriber, State::Page, pc);
    t->mt = true;
    t->pageTry = 1;
    t->callerId = callerId;
    return true;
}

// the release order on the FVC until the phone confirms it with its tone
void AmpsSystem::release(Transaction* t, bool tellNetwork)
{
    // a call to the phone that was not answered fails with its cause; an answered call is cleared
    if (tellNetwork && t->mt) {
        callFailed(t, modemcellular::Cause::TempFail);
    } else if (tellNetwork && m_clearHandler) {
        m_clearHandler(t->subscriber);
    }
    t->mt = false;
    t->kind = TimerKind::Release;
    t->timer.start(kReleaseTimeout + m_config.roundTrip);
    t->stStart = -1.0;
    setState(t, State::Release);
    if (valid(t->channel)) {
        m_channels[t->channel].mode = AmpsMode::Frame;
    }
}

void AmpsSystem::phoneReleased(Transaction* t)
{
    const int channel = t->channel;

    log(t->subscriber.number(m_config.variant) + ": released by the phone");
    if (m_clearHandler) {
        m_clearHandler(t->subscriber);
    }
    destroy(t);
    goIdle(channel);
}

void AmpsSystem::timeout(Transaction* t)
{
    const TimerKind kind = t->kind;

    t->kind = TimerKind::None;
    switch (kind)
    {
    case TimerKind::Sat:
        log(t->subscriber.number(m_config.variant) + ": no SAT from the phone on the voice channel");
        release(t, true);
        break;
    case TimerKind::Fade:
        // the SAT came back as it should: nothing
        if (valid(t->channel) && m_channels[t->channel].sat == m_channels[t->channel].config.scc) {
            break;
        }
        log(t->subscriber.number(m_config.variant) + ": the SAT of the phone is gone");
        release(t, true);
        break;
    case TimerKind::StRelease:
        phoneReleased(t);
        break;
    case TimerKind::Handoff:
        handoffFailed(t);
        break;
    case TimerKind::Release:
    {
        const int channel = t->channel;
        log(t->subscriber.number(m_config.variant) + ": the phone did not confirm the release");
        destroy(t);
        goIdle(channel);
        break;
    }
    case TimerKind::Page:
        if (t->pageTry++ == kPageTries)
        {
            log(t->subscriber.number(m_config.variant) + ": no page response");
            callFailed(t, modemcellular::Cause::OutOfOrder);
            destroy(t);
        }
        else {
            setState(t, State::Page);           // paged again
        }
        break;
    case TimerKind::Alert:
        if (t->alertTry++ == kAlertTries)
        {
            log(t->subscriber.number(m_config.variant) + ": the phone does not ring");
            release(t, true);
        }
        else
        {
            setState(t, State::MtAlert);        // the alert again
            m_channels[t->channel].mode = AmpsMode::Frame;
        }
        break;
    case TimerKind::Answer:
        log(t->subscriber.number(m_config.variant) + ": no answer");
        release(t, true);
        break;
    case TimerKind::None:
        break;
    }
}

void AmpsSystem::satChanged(int channel, int scc)
{
    if (!valid(channel)) {
        return;
    }
    Channel& c = m_channels[channel];
    c.sat = scc;

    // the phone of a handoff on its new voice channel, with that channel's SAT
    for (auto& h : m_transactions)
    {
        if (h->state == State::Handoff && h->handoffTo == channel && scc == c.config.scc)
        {
            handoffDone(h.get());
            return;
        }
    }

    Transaction* t = transactionOn(channel);
    if (!t || t->state == State::Release || t->state == State::ReleaseSend) {
        return;                     // the SAT does not count in a release
    }

    // the phone on the voice channel it was given transponds that channel's SAT (553-A: the SAT
    // colour code detects the capture of a base station by an interfering mobile station);
    // another SAT is another base station's phone, not ours
    if (scc >= 0 && scc != c.config.scc && (t->state == State::MoAssignConfirm || t->state == State::MtAssignConfirm))
    {
        log(t->subscriber.number(m_config.variant) + ": SAT " + std::to_string(scc) + " on voice channel "
            + std::to_string(c.config.channel) + ", not its SAT " + std::to_string(c.config.scc) + ": another base station's phone, ignored");
        return;
    }
    if (scc == c.config.scc && t->state == State::MoAssignConfirm)
    {
        t->timer.stop();
        t->kind = TimerKind::None;
        setState(t, State::Call);
        c.mode = AmpsMode::Audio;
        registeredByAccess(AmpsSubscriber(t->subscriber));     // last: its listener may end the transaction
        return;
    }
    if (scc == c.config.scc && t->state == State::MtAssignConfirm)
    {
        // the phone is on the voice channel: the alert order
        t->timer.stop();
        t->kind = TimerKind::None;
        t->alertTry = 1;
        setState(t, State::MtAlert);
        c.mode = AmpsMode::Frame;
        registeredByAccess(AmpsSubscriber(t->subscriber));     // last: its listener may end the transaction
        return;
    }
    if (t->state != State::Call) {
        return;
    }
    if (scc == c.config.scc)
    {
        // back: only the timer of the fade stops
        if (t->kind == TimerKind::Fade)
        {
            t->timer.stop();
            t->kind = TimerKind::None;
        }
        return;
    }
    // lost or another colour code: the fade timer, if no other timer runs
    if (t->kind == TimerKind::None)
    {
        t->kind = TimerKind::Fade;
        t->timer.start(kSatTimeout2);
    }
}

void AmpsSystem::signallingTone(int channel, bool on, double length)
{
    if (!valid(channel)) {
        return;
    }
    Transaction* t = transactionOn(channel);
    if (!t) {
        return;
    }
    const double now = m_clock.now();

    if (on && (t->state == State::MtAlert || t->state == State::MtAlertSend || t->state == State::MtAlertConfirm))
    {
        // the phone rings: speech on, the answer awaited
        t->timer.stop();
        if (m_alerting) {
            m_alerting(t->subscriber);
        }
        m_channels[channel].mode = AmpsMode::Audio;
        setState(t, State::MtAnswerWait);
        t->kind = TimerKind::Answer;
        t->timer.start(kAnswerTimeout);
        sendOrders(t);              // orders given while the alert waited go on
        return;
    }
    if (t->state == State::MtAnswerWait)
    {
        // its tone stops with the SAT there: answered
        if (!on && m_channels[channel].sat >= 0)
        {
            t->timer.stop();
            t->kind = TimerKind::None;
            t->mt = false;
            setState(t, State::Call);
            if (m_answered) {
                m_answered(t->subscriber);
            }
        }
        return;
    }

    if (t->state == State::Call || t->state == State::MoAssignConfirm)
    {
        if (on)
        {
            if (m_channels[channel].sat < 0) {
                return;                         // the tone counts with the SAT
            }
            t->stStart = now;
            t->kind = TimerKind::StRelease;
            t->timer.start(kStReleaseTime);
            return;
        }
        if (t->stStart < 0.0) {
            return;
        }
        const double duration = length > 0.0 ? length : now - t->stStart;
        t->stStart = -1.0;
        if (t->kind == TimerKind::StRelease)
        {
            t->timer.stop();
            t->kind = TimerKind::None;
        }
        if (duration >= kReleaseMin)
        {
            phoneReleased(t);
            return;
        }
        char text[96];
        if (duration > kFlashMax)
        {
            std::snprintf(text, sizeof(text), ": tone of %.2f s, neither a flash nor a release: ignored", duration);
            log(t->subscriber.number(m_config.variant) + text);
        }
        else if (duration >= kFlashMin && m_channels[channel].sat < 0)
        {
            std::snprintf(text, sizeof(text), ": tone of %.2f s without the SAT at its end: not a flash, ignored", duration);
            log(t->subscriber.number(m_config.variant) + text);
        }
        else if (duration >= kFlashMin)
        {
            // the flash goes to the network; a second later the called address is asked
            // for (Send Called-Address, ORDER 8): the digits the user dialled before the flash
            log(t->subscriber.number(m_config.variant) + ": flash");
            if (m_flashHandler) {
                m_flashHandler(t->subscriber, std::string());
            }
            if (t->state == State::Call)
            {
                t->flashEnd = now;
                t->calledAddressAsked = false;
                t->flashTimer.start(kCalledAddressDelay);
            }
        }
        sendOrders(t);              // the orders held while the tone was on
        return;
    }

    if (t->state == State::Release || t->state == State::ReleaseSend)
    {
        if (on)
        {
            t->stStart = now;
            return;
        }
        if (t->stStart >= 0.0 && (length > 0.0 ? length : now - t->stStart) >= kReleaseConfirmMin)
        {
            log(t->subscriber.number(m_config.variant) + ": release confirmed by the phone");
            t->timer.stop();
            destroy(t);
            goIdle(channel);
        }
    }
}

void AmpsSystem::receivedRvcOrder(int channel, uint8_t order, uint8_t ordq)
{
    Transaction* t = valid(channel) ? transactionOn(channel) : nullptr;

    if (t && t->state == State::Call && order == kOrderRelease)
    {
        phoneReleased(t);
        return;
    }
    // the confirmation of an order of the tester (shown only)
    if (t && (order == kOrderAudit || order == kOrderChangePower || order == kOrderMessageWaiting || order == kOrderFlashWithInfo
        || order == kOrderDisableDtmf)) {
        log(t->subscriber.number(m_config.variant) + ": " + (order == kOrderMessageWaiting ? std::string("Message Waiting") : ampsOrderName(order, ordq, 0))
            + " confirmed");
    }
}

bool AmpsSystem::nextFvc(int channel, uint64_t& word)
{
    Transaction* t = valid(channel) ? transactionOn(channel) : nullptr;

    if (t && t->state == State::MtAlert)
    {
        const uint8_t pscc = static_cast<uint8_t>(m_channels[channel].config.scc);
        setState(t, State::MtAlertSend);
        // the first alert with the caller's number when the network sends it (ORDER 17 on the
        // first try with a caller id)
        t->fvcWords.clear();
        if (m_config.sendCallerId && t->alertTry == 1 && !t->callerId.empty())
        {
            t->fvcWords = fvc::alertWithInfo(pscc, t->callerId);
            word = t->fvcWords.front();
            t->fvcWords.erase(t->fvcWords.begin());
            return true;
        }
        word = fvc::order(pscc, kOrderAlert, 0, 0);
        return true;
    }
    if (t && t->state == State::MtAlertSend && !t->fvcWords.empty())
    {
        word = t->fvcWords.front();
        t->fvcWords.erase(t->fvcWords.begin());
        return true;
    }
    // the tester's orders, in the call or while it rings (a release goes first); the rest waits when
    // the phone's tone comes on (a flash)
    if (t && t->state != State::Release && t->state != State::ReleaseSend && !t->fvcOrders.empty() && !toneOn(t))
    {
        word = t->fvcOrders.front();
        t->fvcOrders.erase(t->fvcOrders.begin());
        return true;
    }
    if (t && t->state == State::MtAlertSend)
    {
        // sent: the phone's tone awaited with SAT and silence (kAlertTimeout, and the round trip)
        setState(t, State::MtAlertConfirm);
        t->kind = TimerKind::Alert;
        t->timer.start(kAlertTimeout + m_config.roundTrip);
        m_channels[channel].mode = AmpsMode::Silence;
        return false;
    }
    if (t && (t->state == State::Release || t->state == State::ReleaseSend))
    {
        // the release goes out again and again until the phone confirms it
        if (t->state == State::Release) {
            setState(t, State::ReleaseSend);
        }
        word = fvc::order(static_cast<uint8_t>(m_channels[channel].config.scc), kOrderRelease, 0, 0);
        return true;
    }
    // nothing to send: back to the speech (after the tester's orders: to the mode before them, the
    // ringing phone's included)
    if (valid(channel) && m_channels[channel].mode == AmpsMode::Frame)
    {
        if (t && t->afterOrders != AmpsMode::Off)
        {
            m_channels[channel].mode = t->afterOrders;
            t->afterOrders = AmpsMode::Off;
        }
        else
        {
            m_channels[channel].mode = (t && t->state == State::Call) ? AmpsMode::Audio : AmpsMode::Silence;
        }
    }
    return false;
}

void AmpsSystem::audioFromMobile(int channel, const float* samples, int count)
{
    Transaction* t = valid(channel) ? transactionOn(channel) : nullptr;

    // the speech goes on while a handoff waits for the phone
    if (t && (t->state == State::Call || t->state == State::Handoff))
    {
        if (m_tapFromMobile) {
            m_tapFromMobile(t->subscriber, samples, count);
        }
        if (m_audioFromMobile) {
            m_audioFromMobile(t->subscriber, samples, count);
        }
    }
}

void AmpsSystem::audioToMobile(int channel, float* samples, int count)
{
    Transaction* t = valid(channel) ? transactionOn(channel) : nullptr;

    std::fill(samples, samples + count, 0.0f);
    if (t && (t->state == State::Call || t->state == State::Handoff) && m_channels[channel].mode == AmpsMode::Audio
        && m_audioToMobile)
    {
        m_audioToMobile(t->subscriber, samples, count);
        if (m_tapToMobile) {
            m_tapToMobile(t->subscriber, samples, count);
        }
    }
}

AmpsMode AmpsSystem::mode(int channel) const
{
    return valid(channel) ? m_channels[channel].mode : AmpsMode::Off;
}

bool AmpsSystem::releaseCall(const std::string& number)
{
    for (auto& p : m_transactions)
    {
        Transaction* t = p.get();
        if (t->subscriber.number(m_config.variant) != number) {
            continue;
        }
        t->mt = false;                      // the network knows
        const bool onVoice = voiceRole(t->channel);
        if (t->state == State::Release || t->state == State::ReleaseSend) {
            return true;
        }
        if (onVoice) {
            release(t, false);
        } else {
            destroy(t);
        }
        return true;
    }
    return false;
}

AmpsSystem::OrderResult AmpsSystem::order(const std::string& number, uint8_t order, uint8_t ordq, uint8_t msgType, OrderWhere where,
    const std::vector<uint64_t>& message)
{
    if (number.size() != 10 || number.find_first_not_of("0123456789") != std::string::npos) {
        return OrderResult::Invalid;
    }
    const uint32_t min1 = ReccAssembler::min1Of(m_config.variant, number.substr(3));
    const uint16_t min2 = ReccAssembler::min2Of(number.substr(0, 3));
    Transaction* t = transactionOf(min1, min2);
    const std::string name = ampsOrderName(order, ordq, msgType);

    if (!t)
    {
        if (where != OrderWhere::Anywhere) {
            return OrderResult::NoCall;
        }
        const int pc = pagingChannel();
        if (pc < 0) {
            return OrderResult::Busy;
        }
        AmpsSubscriber subscriber;
        subscriber.min1 = min1;
        subscriber.min2 = min2;
        Transaction* o = create(subscriber, State::Order, pc);
        o->order = order;
        o->ordq = ordq;
        o->msgType = msgType;
        log(number + ": " + name + " on the control channel");
        return OrderResult::Sent;
    }
    // on the voice channel, as the phone's tasks take them (553-A 2.6.4.3.1 Waiting for Order: the
    // alert sent, not confirmed yet; 2.6.4.3.2 Waiting for Answer: ringing; 2.6.4.4 Conversation)
    const bool inCall = t->state == State::Call;
    const bool ringing = t->state == State::MtAnswerWait;
    const bool alerting = t->state == State::MtAlert || t->state == State::MtAlertSend || t->state == State::MtAlertConfirm;
    if (alerting && where == OrderWhere::Ringing) {
        return OrderResult::Busy;       // the phone ignores it before it rings: when it rings
    }
    if (!inCall && where == OrderWhere::Conversation) {
        return OrderResult::NoCall;     // the phone ignores it before the conversation
    }
    if (!inCall && !ringing && !alerting) {
        return OrderResult::Busy;       // paging, assignment, registration, release: later
    }
    if (message.empty()) {
        t->fvcOrders.push_back(fvc::order(static_cast<uint8_t>(m_channels[t->channel].config.scc), order, ordq, msgType));
    } else {
        t->fvcOrders.insert(t->fvcOrders.end(), message.begin(), message.end());
    }
    log(number + ": " + name + " on the voice channel" + (toneOn(t) ? " when the phone's signalling tone is off" : ""));
    sendOrders(t);
    return OrderResult::Sent;
}

// The phone in its conversation sends its signalling tone (a flash, or a release beginning). An
// order it takes then cuts a flash short and makes it invalid (553-A 2.6.4.4): orders wait. The slow
// detector sees the tone some 250 ms after it starts, most of a flash: the fast one (the gate) holds
// the orders from some 36 ms. An order already started goes to its end. While
// the phone rings the tone is on all the time; that does not count.
bool AmpsSystem::toneOn(const Transaction* t) const
{
    return t->state == State::Call && (t->stStart >= 0.0 || t->toneGate);
}

bool AmpsSystem::toneGateWanted(int channel) const
{
    for (const auto& t : m_transactions)
    {
        if (t->channel == channel) {
            return t->state == State::Call;
        }
    }
    return false;
}

void AmpsSystem::signallingToneGate(int channel, bool on)
{
    Transaction* t = valid(channel) ? transactionOn(channel) : nullptr;
    if (!t) {
        return;
    }
    if (on)
    {
        if (t->state != State::Call || m_channels[channel].sat < 0) {
            return;                         // no tone without the SAT (553-A 3.6.4), as the slow detector
        }
        t->toneGate = true;
        t->gateTimer.start(kToneGateConfirm);
        return;
    }
    if (!t->toneGate) {
        return;
    }
    t->gateTimer.stop();
    t->toneGate = false;
    sendOrders(t);                          // unless the slow detector still has the tone
}

// The gate the slow detector did not confirm: no tone (a weak 10 kHz tone or noise above the fast
// detector's thresholds, below the slow one's), the orders go
void AmpsSystem::toneGateTimeout(Transaction* t)
{
    if (!t->toneGate || t->stStart >= 0.0) {
        return;
    }
    t->toneGate = false;
    log(t->subscriber.number(m_config.variant) + ": the fast detector's tone not confirmed in 0.5 s: no tone, the orders go");
    sendOrders(t);
}

// The orders waiting on the FVC go out, unless the phone's tone is on
void AmpsSystem::sendOrders(Transaction* t)
{
    if (t->fvcOrders.empty() || toneOn(t) || !valid(t->channel)) {
        return;
    }
    if (m_channels[t->channel].mode != AmpsMode::Frame) {
        t->afterOrders = m_channels[t->channel].mode;
    }
    m_channels[t->channel].mode = AmpsMode::Frame;
}

// After a flash: the Send Called-Address order; the phone answers
// with the digits on the RVC only within 10 s of the end of its last valid flash (553-A 2.6.4.4),
// here and back with the round trip of the radio. The timer then ends that window: no answer, no
// digits (none dialled, or the flash was cut short).
void AmpsSystem::askCalledAddress(Transaction* t)
{
    if (t->state != State::Call || !valid(t->channel)) {
        return;
    }
    if (t->calledAddressAsked)
    {
        t->calledAddressAsked = false;
        log(t->subscriber.number(m_config.variant) + ": flash: no called address from the phone (no digits dialled, or the flash was cut short)");
        return;
    }
    t->fvcOrders.push_back(fvc::order(static_cast<uint8_t>(m_channels[t->channel].config.scc), kOrderSendCalledAddress, 0, 0));
    t->calledAddressAsked = true;
    sendOrders(t);
    const double until = t->flashEnd + kCalledAddressWindow + m_config.roundTrip;
    t->flashTimer.start(std::max(0.0, until - m_clock.now()));
}

void AmpsSystem::receivedRvcCalledAddress(int channel, const std::string& digits)
{
    Transaction* t = valid(channel) ? transactionOn(channel) : nullptr;

    if (!t || t->state != State::Call) {
        return;
    }
    // one not asked for, or after the window: shown with its digits (what real phones send is to
    // be seen on the air), not taken as a flash's
    if (!t->calledAddressAsked || m_clock.now() > t->flashEnd + kCalledAddressWindow + m_config.roundTrip)
    {
        log(t->subscriber.number(m_config.variant) + ": called address " + (digits.empty() ? std::string("without digits") : digits)
            + " not asked for (no Send Called-Address in the 10 s after a flash), not acted on");
        return;
    }
    t->calledAddressAsked = false;
    t->flashTimer.stop();
    // a phone asked after a flash without new digits answers with the number of its call (seen
    // on the air): a flash without digits
    if (!digits.empty() && digits == t->dialled)
    {
        log(t->subscriber.number(m_config.variant) + ": flash: no new digits (the phone answered with the number of its call, "
            + digits + ")");
        return;
    }
    log(t->subscriber.number(m_config.variant) + ": flash with " + (digits.empty() ? std::string("no digits") : digits));
    if (m_flashHandler && !digits.empty()) {
        m_flashHandler(t->subscriber, digits);
    }
}

AmpsSystem::OrderResult AmpsSystem::handoff(const std::string& number, int channel)
{
    if (number.size() != 10 || number.find_first_not_of("0123456789") != std::string::npos) {
        return OrderResult::Invalid;
    }
    Transaction* t = transactionOf(ReccAssembler::min1Of(m_config.variant, number.substr(3)), ReccAssembler::min2Of(number.substr(0, 3)));
    if (!t || t->state != State::Call || !valid(t->channel)) {
        return OrderResult::NoCall;     // in the conversation only
    }
    int target = -1;
    for (size_t i = 0; i < m_channels.size(); i++)
    {
        const Channel& c = m_channels[i];
        if (c.config.type != AmpsChannelType::Voice || c.busy || static_cast<int>(i) == t->channel || held(static_cast<int>(i))) {
            continue;
        }
        if (channel == 0 || c.config.channel == channel)
        {
            target = static_cast<int>(i);
            break;
        }
    }
    if (target < 0) {
        return OrderResult::Invalid;
    }
    Channel& to = m_channels[target];
    const Channel& from = m_channels[t->channel];
    to.busy = true;
    to.sat = -1;
    to.mode = AmpsMode::Silence;    // its SAT on the air before the phone comes
    t->handoffTo = target;
    t->fvcOrders.push_back(fvc::handoff(static_cast<uint8_t>(to.config.scc), static_cast<uint8_t>(from.config.scc), 0,
        m_config.si.vmac, static_cast<uint16_t>(to.config.channel)));
    t->timer.stop();
    t->kind = TimerKind::Handoff;
    t->timer.start(kHandoffTimeout + m_config.roundTrip);
    setState(t, State::Handoff);
    log(number + ": handoff from channel " + std::to_string(from.config.channel) + " to " + std::to_string(to.config.channel));
    sendOrders(t);
    return OrderResult::Sent;
}

// the phone came on the new voice channel: the call is there, the old channel is free
void AmpsSystem::handoffDone(Transaction* t)
{
    const int from = t->channel;
    const int to = t->handoffTo;

    t->timer.stop();
    t->kind = TimerKind::None;
    t->fvcOrders.clear();
    t->afterOrders = AmpsMode::Off;
    t->channel = to;
    t->voiceChannel = to;
    t->handoffTo = -1;
    m_channels[to].mode = AmpsMode::Audio;
    goIdle(from);
    setState(t, State::Call);
    log(t->subscriber.number(m_config.variant) + ": handoff done, on channel " + std::to_string(m_channels[to].config.channel));
}

// the phone did not come: the reserved channel is free again, the call stays where the phone is
// heard; if it is not heard there either, the fade timer of the call releases it
void AmpsSystem::handoffFailed(Transaction* t)
{
    const int to = t->handoffTo;
    Channel& from = m_channels[t->channel];

    t->handoffTo = -1;
    if (valid(to)) {
        goIdle(to);
    }
    setState(t, State::Call);
    if (from.sat == from.config.scc)
    {
        log(t->subscriber.number(m_config.variant) + ": handoff failed, the phone stays on channel " + std::to_string(from.config.channel));
        return;
    }
    log(t->subscriber.number(m_config.variant) + ": handoff failed, the phone is on neither channel");
    t->kind = TimerKind::Fade;
    t->timer.start(kSatTimeout2);
}

AmpsSystem::OrderResult AmpsSystem::disableDtmf(const std::string& number)
{
    return order(number, kOrderDisableDtmf, 0, 0, OrderWhere::Conversation);
}

AmpsSystem::OrderResult AmpsSystem::audit(const std::string& number)
{
    return order(number, kOrderAudit, 0, 0, OrderWhere::Anywhere);
}

AmpsSystem::OrderResult AmpsSystem::messageWaiting(const std::string& number, int count)
{
    if (count < 0 || count > 31) {
        return OrderResult::Invalid;
    }
    return order(number, kOrderMessageWaiting, 0, static_cast<uint8_t>(count), OrderWhere::Anywhere);
}

AmpsSystem::OrderResult AmpsSystem::changePower(const std::string& number, int level)
{
    if (level < 0 || level > 7) {
        return OrderResult::Invalid;
    }
    return order(number, kOrderChangePower, static_cast<uint8_t>(level), 0, OrderWhere::VoiceChannel);
}

AmpsSystem::OrderResult AmpsSystem::flashWithInfo(const std::string& number, const std::string& text)
{
    if (text.empty() || text.size() > fvc::kFlashInfoMax) {
        return OrderResult::Invalid;
    }
    for (char c : text)
    {
        if (c < 0x20 || c > 0x7e) {
            return OrderResult::Invalid;        // ASCII only (ANSI X3.4)
        }
    }
    // the words are made for the voice channel of the call; its SAT colour code is in word 1
    const uint32_t min1 = number.size() == 10 ? ReccAssembler::min1Of(m_config.variant, number.substr(3)) : 0;
    const uint16_t min2 = number.size() == 10 ? ReccAssembler::min2Of(number.substr(0, 3)) : 0;
    const Transaction* t = number.size() == 10 ? transactionOf(min1, min2) : nullptr;
    const uint8_t pscc = (t && valid(t->channel)) ? static_cast<uint8_t>(m_channels[t->channel].config.scc) : 0;
    return order(number, kOrderFlashWithInfo, 0, 0, OrderWhere::Ringing, fvc::flashWithInfo(pscc, text));
}

std::vector<AmpsSystem::TransactionInfo> AmpsSystem::transactions() const
{
    std::vector<TransactionInfo> list;

    for (const auto& t : m_transactions) {
        list.push_back({t->subscriber, t->state, t->channel, t->voiceChannel});
    }
    return list;
}

} // namespace modemamps
