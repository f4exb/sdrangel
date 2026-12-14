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

#ifndef MODEMAMPS_AMPSSYSTEM_H_
#define MODEMAMPS_AMPSSYSTEM_H_

#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ampsfocc.h"
#include "ampsplan.h"
#include "ampsrecc.h"
#include "ampssysinfo.h"
#include "ampsvariant.h"
#include "calltypes.h"
#include "clock.h"
#include "timer.h"
#include "export.h"

// The call processing of an AMPS base station, as it works with the phones. It only takes events
// (the messages of the phones, SAT and signalling tone, the transmitters asking for their next
// message, timers, the network) and says what each channel does (its mode) and sends; the channels
// do the signal processing.
namespace modemamps
{

// What a channel sends and receives (its signal processing mode)
enum class AmpsMode
{
    Off,            // a voice channel that is idle
    Control,        // FOCC out, RECC in
    Audio,          // speech and SAT out, speech, SAT, signalling tone and RVC in
    Silence,        // SAT out (and no speech), the same in
    Frame           // FVC orders out in place of the speech, the same in
};

MODEMAMPS_API const char *ampsModeName(AmpsMode mode);

struct MODEMAMPS_API AmpsSubscriber
{
    uint32_t min1 = 0;
    uint16_t min2 = 0;
    uint32_t esn = 0;
    uint8_t scm = 0;

    // the 10 digits of the MIN: area code (MIN2) and number (MIN1), as the system codes them
    std::string number(AmpsVariant variant) const;
};

struct AmpsChannelConfig
{
    int channel = 0;
    AmpsChannelType type = AmpsChannelType::Voice;
    int scc = 0;                // SAT colour code 0..2 of a voice channel
};

struct AmpsSystemConfig
{
    AmpsVariant variant = AmpsVariant::Amps;
    SystemInfo si;
    std::vector<AmpsChannelConfig> channels;
    // the round trip of the radio (s): what the phone sends in answer to us arrives this much later
    double roundTrip = 0.0;
    // the number of the caller with the first alert of a call to a phone (alert with info)
    bool sendCallerId = false;
};

class MODEMAMPS_API AmpsSystem
{
public:
    static constexpr double kSatTimeout1 = 5.0;         // the SAT of the phone on the new voice channel
    static constexpr double kSatTimeout2 = 5.0;         // the SAT lost in a call
    static constexpr double kReleaseTimeout = 5.0;      // the phone confirming our release
    // The phone's tone in the conversation, by its length from the detector's windows (+-1 of 66.7 ms;
    // a 400 ms flash reads 0.333-0.467 s): 553-A gives 400 ms for the flash (2.6.4.4) and 1.8 s for
    // the release (2.6.4.5), no tolerance. A flash 0.25-0.65 s with the SAT at both ends, a release
    // from 1.5 s; between, neither (a release that cut a flash short is the SAT's loss after it).
    static constexpr double kFlashMin = 0.25;
    static constexpr double kFlashMax = 0.65;
    static constexpr double kReleaseMin = 1.5;
    static constexpr double kReleaseConfirmMin = 0.9;   // the phone confirming our release with its tone
    static constexpr double kCalledAddressDelay = 1.0;  // after a flash, Send Called-Address
    static constexpr double kHandoffTimeout = 3.0;      // the phone's SAT on the new voice channel (3 s, and the round trip)
    static constexpr double kCalledAddressWindow = 10.0;    // the phone answers it within 10 s of the flash (553-A 2.6.4.4)
    static constexpr double kStReleaseTime = 3.0;       // a release of the phone if the tone lasts
    // a gate the slow detector does not confirm in this time is no tone: the orders go. The slow one
    // sees a tone at most 333 ms after it starts (4 windows and the first partly), the gate 20 ms
    // after at the earliest: at most 313 ms after the gate
    static constexpr double kToneGateConfirm = 0.5;
    static constexpr int kPageTries = 2;
    static constexpr double kPageTimeout1 = 8.0;        // the page response, first page
    static constexpr double kPageTimeout2 = 4.0;        // and the second
    static constexpr int kAlertTries = 3;
    static constexpr double kAlertTimeout = 0.9;        // the phone's tone after the alert order (and the round trip)
    static constexpr double kAnswerTimeout = 60.0;

    enum class State
    {
        RegisterAck, RegisterAckSend,       // the registration acknowledged on the FOCC
        Reorder, ReorderSend,               // the call refused on the FOCC
        MoAssign, MoAssignSend,             // the voice channel designated on the FOCC
        MoAssignConfirm,                    // on the voice channel, waiting for the SAT of the phone
        Page, PageSend, PageReply,          // a call to the phone: paged on the FOCC, waiting for its response
        Reject, RejectSend,                 // the page response refused on the FOCC (release order)
        MtAssign, MtAssignSend,             // the voice channel designated on the FOCC
        MtAssignConfirm,                    // on the voice channel, waiting for the SAT of the phone
        MtAlert, MtAlertSend, MtAlertConfirm,   // the alert order on the FVC, waiting for the phone's tone
        MtAnswerWait,                       // the phone rings (its tone), waiting for the answer
        Call,
        Handoff,                            // the handoff order on the voice channel, the phone awaited on the new one
        Release, ReleaseSend,               // our release on the FVC, waiting for the phone's tone
        Order, OrderSend                    // an order to an idle phone on the FOCC (audit, message waiting)
    };

    // what an order to a phone did
    enum class OrderResult
    {
        Sent,           // it goes out: on the FVC in the phone's call, else on the FOCC
        NoCall,         // the order is one of a call and the phone has none
        Busy,           // the phone is in a procedure the order cannot go into now (paging, assignment)
        Invalid         // not a number of 10 digits, or a value out of range
    };

    // the phone's call: true if it goes on (a voice channel is assigned), false refuses it (reorder)
    using CallHandler = std::function<bool(const AmpsSubscriber& subscriber, const std::string& dialled)>;
    // the phone's call ended other than by releaseCall()
    using ClearHandler = std::function<void(const AmpsSubscriber& subscriber)>;
    // a registration; powerDown: the phone switches off
    using RegistrationHandler = std::function<void(const AmpsSubscriber& subscriber, bool powerDown)>;
    using AudioFromMobile = std::function<void(const AmpsSubscriber& subscriber, const float* samples, int count)>;
    using AudioToMobile = std::function<void(const AmpsSubscriber& subscriber, float* samples, int count)>;
    using LogHandler = std::function<void(const std::string& text)>;
    // a call to the phone (startCall): it rings, it answered, it failed (the cause for the network)
    using CallEventHandler = std::function<void(const AmpsSubscriber& subscriber)>;
    using CallFailedHandler = std::function<void(const AmpsSubscriber& subscriber, modemcellular::Cause cause)>;

    AmpsSystem(const modemcellular::Clock& clock, const AmpsSystemConfig& config);
    ~AmpsSystem();
    AmpsSystem(const AmpsSystem&) = delete;
    AmpsSystem& operator=(const AmpsSystem&) = delete;

    const AmpsSystemConfig& config() const { return m_config; }
    void setCallHandler(CallHandler handler) { m_callHandler = std::move(handler); }
    void setClearHandler(ClearHandler handler) { m_clearHandler = std::move(handler); }
    void setRegistrationHandler(RegistrationHandler handler) { m_registrationHandler = std::move(handler); }
    void setAudioHandlers(AudioFromMobile fromMobile, AudioToMobile toMobile)
    {
        m_audioFromMobile = std::move(fromMobile);
        m_audioToMobile = std::move(toMobile);
    }
    void setLogHandler(LogHandler handler) { m_log = std::move(handler); }
    void setCallToPhoneHandlers(CallEventHandler alerting, CallEventHandler answered, CallFailedHandler failed)
    {
        m_alerting = std::move(alerting);
        m_answered = std::move(answered);
        m_failed = std::move(failed);
    }
    // a flash of the phone in its call (digits empty), and the digits it sent when asked after it
    using FlashHandler = std::function<void(const AmpsSubscriber& subscriber, const std::string& digits)>;
    void setFlashHandler(FlashHandler handler) { m_flashHandler = std::move(handler); }
    // every message a phone sent on a control channel: its signal (deviation and offset in Hz,
    // spread of its bits)
    using SignalHandler = std::function<void(const AmpsSubscriber& subscriber, double deviationHz, double offsetHz, double spread)>;
    void setSignalHandler(SignalHandler handler) { m_signalHandler = std::move(handler); }
    // the speech of a call as it is (8 kHz), from the phone and to it, for listening in and its
    // touch tones (as NMT's audio taps); the handlers of the far end are not changed
    using AudioTap = std::function<void(const AmpsSubscriber& subscriber, const float* samples, int count)>;
    void setAudioTaps(AudioTap fromMobile, AudioTap toMobile)
    {
        m_tapFromMobile = std::move(fromMobile);
        m_tapToMobile = std::move(toMobile);
    }
    // A call to the phone with this number (10 digits): paged on the control channel. False with the
    // cause if it cannot be: the phone in a transaction (busy), no voice channel free or no control
    // channel to page on (the combined one in a call): no channel.
    bool startCall(const std::string& number, modemcellular::Cause* cause = nullptr, const std::string& callerId = std::string());

    // the events of the channels (index into config().channels)
    void receivedRecc(int channel, const ReccMessage& message);
    // an order confirmation of the phone on the RVC (T 1)
    void receivedRvcOrder(int channel, uint8_t order, uint8_t ordq);
    // the called address the phone sent on the RVC (T 0), the answer to Send Called-Address
    void receivedRvcCalledAddress(int channel, const std::string& digits);
    // the SAT of the phone: its colour code, -1 lost
    void satChanged(int channel, int scc);
    // the phone's signalling tone on or lost; length: at its loss its length from the detector's
    // windows (s), 0 to time it on the clock from its detection (tests that call this directly)
    void signallingTone(int channel, bool on, double length = 0.0);
    // the fast detector's tone (the gate): in the conversation, with the SAT, orders not started yet
    // wait while it is on; wanted only in the conversation (the channel runs the detector then)
    void signallingToneGate(int channel, bool on);
    bool toneGateWanted(int channel) const;
    // the transmitters asking for their next message (FoccTransmitter / FvcTransmitter sources)
    bool nextFocc(int channel, FoccMessage& message);
    bool nextFvc(int channel, uint64_t& word);
    // the speech of a channel in a call
    void audioFromMobile(int channel, const float* samples, int count);
    void audioToMobile(int channel, float* samples, int count);

    AmpsMode mode(int channel) const;
    // the SAT of the phone as the system knows it (satChanged), -1 none: set to none when the
    // channel is keyed for a new call
    int sat(int channel) const { return valid(channel) ? m_channels[channel].sat : -1; }
    // the network releases the call of the phone with this number (10 digits)
    bool releaseCall(const std::string& number);
    // The orders to a phone: audit, message waiting, change power. Audit and
    // message waiting go to an idle phone on the FOCC (553-A 2.6.2.3), to a phone on a voice channel
    // (alerted, ringing, in the conversation) on the FVC; the phone confirms on the RECC or the RVC.
    // Change power (level 0..7) goes to a phone on a voice channel, the flash with info to one that
    // rings or talks (before, it is busy). After the orders the voice channel goes back to what it
    // sent before.
    OrderResult audit(const std::string& number);
    // ORDQ 0, MSG_TYPE the count 0..31, 0 clears (553-A Table 3.7.1-1: other ORDQ codes are reserved)
    OrderResult messageWaiting(const std::string& number, int count);
    OrderResult changePower(const std::string& number, int level);
    // a text to the display of the phone that rings or talks (flash with info: the caller of a
    // waiting call, a second caller text, a notice), 1..33 ASCII characters
    OrderResult flashWithInfo(const std::string& number, const std::string& text);
    // the phone in its conversation mutes its touch tones until it has sent the called address
    // for the next Send Called-Address (553-A 2.6.4.4; an order of authentication)
    OrderResult disableDtmf(const std::string& number);
    // The call of the phone to another voice channel (handoff): channel the number of a
    // free voice channel of the network, 0 any free one. The new channel is keyed with its SAT, the
    // handoff order goes on the old one (553-A 3.7.2.1: CHAN, SCC, VMAC); the phone confirms with
    // 50 ms of its tone (too short for the tone detector here) and comes with the new SAT: its SAT
    // on the new channel moves the call there. If it does not come in kHandoffTimeout and the round
    // trip the call stays on the old channel (and is released there if that one lost the phone too).
    // Invalid: no such free voice channel.
    OrderResult handoff(const std::string& number, int channel);
    // fires the timers that are due
    void run() { m_timers.run(); }

    struct TransactionInfo
    {
        AmpsSubscriber subscriber;
        State state;
        int channel;            // where it is: the control channel or the voice channel
        int voiceChannel;       // the assigned voice channel, -1 none
    };
    std::vector<TransactionInfo> transactions() const;
    static const char *stateName(State state);
    // the phones that registered, or registered by a call (R 1, 553-A 2.6.3.8), and did not power down since, by number
    size_t registeredCount() const { return m_registered.size(); }
    void forEachRegistered(const std::function<void(const AmpsSubscriber&)>& function) const
    {
        for (const auto& r : m_registered) {
            function(r.second);
        }
    }

private:
    struct Transaction;
    struct Channel
    {
        AmpsChannelConfig config;
        AmpsMode mode = AmpsMode::Off;
        bool busy = false;
        int sat = -1;               // the SAT of the phone, -1 none
    };

    Transaction* create(const AmpsSubscriber& subscriber, State state, int channel);
    void destroy(Transaction* transaction);
    void goIdle(int channel);
    Transaction* transactionOf(uint32_t min1, uint16_t min2);
    Transaction* transactionOn(int channel);
    bool held(int channel) const;
    int freeVoiceChannel() const;
    int pagingChannel() const;
    bool voiceRole(int channel) const;
    void reorder(const AmpsSubscriber& subscriber, int channel);
    void assignVoiceChannel(Transaction* transaction);
    void release(Transaction* transaction, bool tellNetwork);
    void callFailed(Transaction* transaction, modemcellular::Cause cause);
    void registeredByAccess(const AmpsSubscriber& subscriber);
    void phoneReleased(Transaction* transaction);
    // message: the words of a longer one (flash with info), else the order word is made
    void askCalledAddress(Transaction* transaction);
    void toneGateTimeout(Transaction* transaction);
    void handoffDone(Transaction* transaction);
    void handoffFailed(Transaction* transaction);
    bool toneOn(const Transaction* transaction) const;
    void sendOrders(Transaction* transaction);
    // where an order is taken (553-A 2.6.2.3, 2.6.4.3.1, 2.6.4.3.2, 2.6.4.4)
    enum class OrderWhere
    {
        Anywhere,       // also an idle phone on the FOCC: audit, message waiting
        VoiceChannel,   // on the voice channel from the alert on: change power
        Ringing,        // when it rings and in the conversation: flash with info
        Conversation    // in the conversation only: disable DTMF
    };
    // message: the words of a longer one (flash with info), else the order word is made
    OrderResult order(const std::string& number, uint8_t order, uint8_t ordq, uint8_t msgType, OrderWhere where,
        const std::vector<uint64_t>& message = std::vector<uint64_t>());
    void timeout(Transaction* transaction);
    void setState(Transaction* transaction, State state);
    void log(const std::string& text);
    bool valid(int channel) const { return channel >= 0 && channel < static_cast<int>(m_channels.size()); }

    const modemcellular::Clock& m_clock;
    AmpsSystemConfig m_config;
    modemcellular::TimerService m_timers;
    std::vector<Channel> m_channels;
    std::list<std::unique_ptr<Transaction>> m_transactions;
    std::map<std::string, AmpsSubscriber> m_registered;
    CallHandler m_callHandler;
    ClearHandler m_clearHandler;
    RegistrationHandler m_registrationHandler;
    AudioFromMobile m_audioFromMobile;
    AudioToMobile m_audioToMobile;
    LogHandler m_log;
    CallEventHandler m_alerting;
    CallEventHandler m_answered;
    CallFailedHandler m_failed;
    FlashHandler m_flashHandler;
    SignalHandler m_signalHandler;
    AudioTap m_tapFromMobile;
    AudioTap m_tapToMobile;
};

} // namespace modemamps

#endif // MODEMAMPS_AMPSSYSTEM_H_
