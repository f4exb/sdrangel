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

#ifndef INCLUDE_FEATURE_CELLULARWORKER_H_
#define INCLUDE_FEATURE_CELLULARWORKER_H_

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <atomic>
#include <thread>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "audio/audioblockwriter.h"
#include "audio/audiofifo.h"
#include "util/message.h"
#include "util/messagequeue.h"

#include "ampsbasestation.h"
#include "ampscellularbridge.h"
#include "calllistener.h"
#include "consoleleg.h"
#include "carrierbatch.h"
#include "cellularfarend.h"
#include "cellularsettings.h"
#include "carrierwire.h"
#include "cellularsystem.h"
#include "nmtbasestation.h"
#include "nmtcellularbridge.h"
#include "dsp/dv/dvdtmf.h"
#include "nmtphoneinfo.h"
#include "nmttracefold.h"
#include "testcaller.h"
#include "cellular.h"
#ifdef CELLULAR_SIP
#include "sipgateway.h"
#endif

class ChannelAPI;

// The networks in the thread of the worker. Each network is one base station with its own
// subscribers, calls and event log, on one receiving and one transmitting radio (a Cellular Rx and
// a Cellular Tx channel); networks may share radios. The worker asks each radio for its span; when
// both radios of a network are known it binds the carriers of the network to them, and each radio
// is given the carriers of all networks on it. Every batch of a receiver runs the networks on it
// one block on (the received audio in, the clock on, the timers, the calls, the audio out), and
// the audio for each transmitter goes to it as one batch. All state of the networks lives here and
// is touched by this thread only.
class CellularWorker : public QObject
{
    Q_OBJECT
public:
    class MsgAddNetwork : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int m_id = 0;
        QString m_name;
        modemnmt::NmtNetworkConfig m_config;
        bool m_ampsFamily = false;              // an AMPS, TACS or JTACS network: m_ampsConfig, else NMT: m_config
        modemamps::AmpsNetworkConfig m_ampsConfig;
        QList<CellularDialRule> m_dialplan;
        int m_callLimitS = 0;
        QString m_smsCodepage;                  // CellularSmsText key of the SMS sent, empty: GSM default
        int m_smsRetryS = 60;                   // a message the phone did not take: tried again after
        int m_smsKeepS = 24 * 3600;             // and kept so long
        bool m_callWaiting = false;
        ChannelAPI *m_rxChannel = nullptr;
        MessageQueue *m_rxPipe = nullptr;       // what the receiver sends us
        ChannelAPI *m_txChannel = nullptr;
        MessageQueue *m_txPipe = nullptr;       // what the transmitter sends us
        static MsgAddNetwork* create() { return new MsgAddNetwork(); }

    private:
        MsgAddNetwork() : Message() { }
    };

    // the dialplan of a network that runs, changed (it goes on: no restart)
    class MsgDialplan : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int m_id = 0;
        QList<CellularDialRule> m_dialplan;
        int m_callLimitS = 0;
        static MsgDialplan* create() { return new MsgDialplan(); }

    private:
        MsgDialplan() : Message() { }
    };

    // the SMS centre of each phone the book knows one of, by system and number
    class MsgSmsCentres : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        std::map<std::pair<int, std::string>, std::string> m_centres;        static MsgSmsCentres* create() { return new MsgSmsCentres(); }

    private:
        MsgSmsCentres() : Message() { }
    };

    // the console's settings (one console for all networks)
    class MsgConsole : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        CellularConsole m_console;
        static MsgConsole* create(const CellularConsole& console) { return new MsgConsole(console); }

    private:
        explicit MsgConsole(const CellularConsole& console) : Message(), m_console(console) { }
    };

    // the SIP connection's settings (one for all networks)
    class MsgSip : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        CellularSip m_sip;
        static MsgSip* create(const CellularSip& sip) { return new MsgSip(sip); }

    private:
        explicit MsgSip(const CellularSip& sip) : Message(), m_sip(sip) { }
    };

    // the names of the networks by id: a rename does not start a network again
    class MsgNames : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        std::map<int, QString> m_names;
        static MsgNames* create() { return new MsgNames(); }

    private:
        MsgNames() : Message() { }
    };

    // reports: the input queue of the feature; producer: the controller as the radios see it (the
    // feature, which outlives the worker): the source of the packets and the producer of the
    // audio pipes; lead: samples of lead of the transmitters
    CellularWorker(MessageQueue *reports, const QObject *producer, uint32_t lead);
    ~CellularWorker() override;
    MessageQueue *getInputMessageQueue() { return &m_inputMessageQueue; }

public Q_SLOTS:
    // blocking calls from the feature: after them the worker does not use the radios of the
    // network (of all networks) any more
    void removeNetwork(int id);
    void removeAll();
    // blocking call from the feature: the channel is being removed, nothing goes to it any more
    void radioGone(qulonglong channel);

private Q_SLOTS:
    void handleInputMessages();

private:
    static constexpr double kSpeakerFifoSeconds = 0.5;     // the FIFOs of the speakers (listen in, console)
    // A strong carrier leaves weak copies of itself on the other carriers of its receiver. Measured
    // with a phone near the antenna and two carriers 200 kHz apart: 47 dB below it on the other
    // carrier and on its mirror about the phone, 66 dB on the channels between; with 10 dB less
    // transmit gain 65 dB on all of them. The discriminator of an empty channel takes them, and
    // the frame sync of the strong carrier is in them. What is received this far below the
    // strongest carrier and is no frame for its channel is logged as such a product.
    static constexpr float kProductRange = 30.0f;          // dB
    static constexpr size_t kStrongestBlocks = 16;         // 160 ms: a frame is 138 ms

    struct Radio
    {
        ChannelAPI *channel = nullptr;
        MessageQueue *pipe = nullptr;
        bool tx = false;
        bool haveSpan = false;
        modemcellular::WireSpan span;
        modemcellular::WireTxStatus txStatus;
        // a receiver: the level of its strongest carrier in each of the last blocks (the time of a
        // frame and a little more), dB of full scale
        std::array<float, kStrongestBlocks> strongest;
        size_t strongestAt = 0;
        Radio() { strongest.fill(-100.0f); }
        float strongestLevel() const { return *std::max_element(strongest.begin(), strongest.end()); }
    };

    struct Network
    {
        int id = 0;
        QString name;
        modemnmt::NmtNetworkConfig config;
        QString smsCodepage;                    // CellularSmsText key of the SMS sent
        Radio *rx = nullptr;
        Radio *tx = nullptr;
        std::unique_ptr<modemnmt::NmtBaseStation> station;
        std::unique_ptr<modemcellular::CellularSystem> cellular;
        std::unique_ptr<modemnmt::NmtCellularBridge> bridge;
        // an AMPS network has these in place of the NMT station and bridge (the rest is shared)
        modemamps::AmpsNetworkConfig ampsConfig;
        std::unique_ptr<modemamps::AmpsBaseStation> ampsStation;
        std::unique_ptr<modemamps::AmpsCellularBridge> ampsBridge;
        modemcellular::WireSpan boundRx;
        modemcellular::WireSpan boundTx;
        QString offReason;                      // why it is not on the air, in plain words; empty when it is
        modemcellular::CarrierBatch txBatch;
        std::vector<float> levels;              // per carrier on air
        // the trace of a channel: each direction folds its own runs of the same frame
        struct Trace
        {
            modemnmt::NmtTraceFold out;         // to the phone
            modemnmt::NmtTraceFold in;          // from the phone
            QString outType;                    // frame type of the run, for its count
            QString inType;
            qint64 outAt = 0;                   // ms of the last frame of the run
            qint64 inAt = 0;
        };
        std::vector<Trace> traces;              // per carrier on air
        // the phones heard: their identity in a frame for the channel it came on
        std::map<std::string, Cellular::MsgReportStatus::Phone> phones;
        std::unique_ptr<modemcellular::TestCaller> caller;     // calls of the tester to a phone
        std::unique_ptr<modemcellular::ConsoleLeg> console;    // the console's number on this network
        QList<CellularDialRule> dialplan;       // as set: its rules make the exchange's (dialplanRules)
        int callLimitS = 0;
        // the audio inputs the music rules play (a call playing one keeps it after the rules change)
        std::vector<std::shared_ptr<CellularMusicInput>> musicInputs;
        std::vector<std::shared_ptr<CellularMusicInput>> retiredInputs;    // of rules changed since, still in a call
        modemcellular::CallRouter::EndpointFactory farEnd;  // the far end of test calls: the last echo or music rule
        bool music = false;                     // that far end is music, else echo
        std::map<std::string, QDateTime> ampsHeard;     // AMPS family: when each phone was last heard (a message of it)
        std::map<std::string, std::pair<float, int>> ampsLevel;     // and at which level (dB), on which channel
        std::map<std::string, QString> ampsSignal;      // AMPS family: the signal of its last message
        // AMPS: the tester's orders the phone was busy for (paged, being assigned), in their order
        struct PendingAmpsOrder
        {
            std::string number;
            Cellular::MsgAction::Action action = Cellular::MsgAction::Audit;
            int value = 0;                     // message waiting: the count
            std::string text;                   // flash with info: the text
            QString what;                       // for the log
        };
        std::vector<PendingAmpsOrder> pendingAmps;
        // message waiting indicators the protocol could not send yet (the phone was busy), by number
        struct PendingMwi
        {
            uint8_t flags = 0;
            modemnmt::MwiWhen when = modemnmt::MwiWhen::InCallAndClearing;
            QDateTime since;
        };
        std::map<std::string, PendingMwi> pendingMwi;
        // NMT: the short messages to the phones, in order: one in flight per phone; one the phone did not
        // take (no answer to the page, no channel, not acknowledged, its memory full) is tried again
        // after smsRetryS, a busy phone's soon, until smsKeepS is over
        struct QueuedSms
        {
            std::string number;
            modemnmt::SmsDeliver message;
            QString what;                       // for the log: "SMS by SIP from 615 to 3726136"
            qint64 expires = 0;                 // ms since the epoch
            qint64 next = 0;                    // when it may go (again)
            qint64 sentAt = 0;                  // when it went (in flight)
            int attempts = 0;
            bool inFlight = false;
        };
        std::deque<QueuedSms> smsQueue;
        int smsRetryS = 60;
        int smsKeepS = 24 * 3600;
        bool callWaiting = false;
        std::set<std::string> smsMemoryFull;    // phones that refused a message for their memory
        // per carrier on air: the call its speech was last reported for, and whether it was on
        struct SpeechSeen
        {
            uint64_t call = 0;
            bool live = false;
        };
        std::vector<SpeechSeen> speechSeen;
        // the call of a phone, by number: "call to 43664558 (echo)", "call from 3726136 (phone)";
        // kept while the phone is on a channel, and since when
        struct CallInfo
        {
            QString text;
            qint64 since = 0;               // ms since the epoch
        };
        std::map<std::string, CallInfo> callInfo;
        uint64_t batches = 0;
        uint64_t gaps = 0;                      // batches of the receiver that did not arrive
        uint64_t nextSample = 0;
        // Whether the receiver keeps up: 2 s of the stream against the wall clock. A receiver
        // too slow for its carriers and rate processes less than real time (the rest overflows
        // at its FIFO). Falling behind for kSlowWindows windows takes the network off; it stays
        // off until a device changes its rate or centre, or the network is set again.
        qint64 keepUpSince = 0;                 // ms since the epoch at the start of the window, 0: none
        qint64 keepUpSamples = 0;               // the stream's audio samples processed in the window
        int keepUpPercent = 100;                // of the last window
        int slowWindows = 0;                    // windows in a row below kKeepUpLimit
        bool tooSlow = false;
        modemcellular::WireSpan slowRx;         // the spans it fell behind with
        modemcellular::WireSpan slowTx;
    };

    struct CarrierView
    {
        int channel;
        double downlink;
        double uplink;
        bool planned;
        bool onAir;
    };
    static std::vector<CarrierView> carrierViews(const Network& n);
    void tryBindAmps(Network& n, const modemcellular::WireSpan& rxSpan, const modemcellular::WireSpan& txSpan);
    void reportAmpsStatus(const Network& n, Cellular::MsgReportStatus *msg);
    void carrierStates(const Network& n, const Cellular::MsgReportStatus& msg);
    std::map<int, std::string> m_carrierStates;    // by carrier id: its state as last reported

    void addNetwork(const MsgAddNetwork& add);
    void remove(int id, bool retryOthers);
    Radio *radioFor(ChannelAPI *channel, MessageQueue *pipe, bool tx);
    void dropUnusedRadios();
    void handlePipe(Radio *radio);
    void handlePacket(Radio& radio, const QByteArray& bytes);
    void tryBind(Network& network);
    void unbind(Network& network);
    // the receiver's pace over the last window; true if it took the network off
    bool keepUp(Network& network);
    bool running(const Network& network) const;
    QString conflict(const Network& network) const;
    QStringList neighbours(const Network& network) const;
    void updateTuning(Radio& radio);
    void sendNames(Radio& radio);
    void rename(const MsgNames& msg);
    void processBatch(Radio& radio);
    void reportStatus(const Network& network);
    // the speech of the calls (live ones, and one that ended since the last time); logLine: also
    // a line per live call in the event log (its last 2 s)
    void reportSpeech(Network& network, bool logLine);
    void reportCallSpeech(Network& n, size_t index, CellularCallSpeech call, int carrierId, bool logLine,
        Cellular::MsgReportSpeech *msg, modemcellular::WireSpeech& toRx, modemcellular::WireSpeech& toTx);
    void finishSpeech(Network& n, Cellular::MsgReportSpeech *msg, const modemcellular::WireSpeech& toRx,
        const modemcellular::WireSpeech& toTx);
    void sendTo(ChannelAPI *channel, const std::vector<uint8_t>& wire);
    void sendAudio(ChannelAPI *channel, const std::vector<uint8_t>& wire);
    void log(int network, const QString& text, Cellular::MsgReportLog::Kind kind = Cellular::MsgReportLog::Event);
    // A short message as a record for the Message Center (protocol nmt, its codes and codepage for recoding):
    // from the phone (RX) or to it (TX)
    void smsRecord(const Network& n, bool fromPhone, const QString& phone, const QString& other, uint8_t dcs,
        const std::vector<uint8_t>& codes);
    void sendPostponed(Network& network);
    // NMT short messages: into the queue (and out at once if the phone can take it); what is due goes
    void queueSms(Network& n, const std::string& number, const modemnmt::SmsDeliver& message, const QString& what);
    void sendQueuedSms(Network& n);
    void ampsAction(Network& n, const Cellular::MsgAction& msg, const QString& what);
    void speechFromPhone(int id, const QString& number, const float *samples, int count);
    void speechToPhone(int id, const QString& number, const float *samples, int count);
    modemamps::AmpsSystem::OrderResult ampsOrder(Network& n, const Network::PendingAmpsOrder& order);
    void sendPostponedAmps(Network& network);
    // the frames of a carrier into the event log of its network
    void traceFrame(Network& n, size_t index, bool toPhone, const modemnmt::Frame& frame, double quality, double level);
    // the count of a run of the same frame; `quiet`: only runs with no frame for a while
    void flushTrace(Network& n, size_t index, bool toPhone, bool quiet = false);
    void traceAmps(Network& n, size_t index, bool toPhone, const std::string& text);
    static int traceChannel(Network& n, size_t index);
    void flushQuietTraces(Network& n);
    // a phone in a frame of a carrier, if the frame was for that carrier and carries an identity
    void notePhone(Network& n, size_t index, const modemnmt::Frame& frame, double quality);
    // what the phones show of themselves, by system and number (NMT-450 and NMT-900 phones may share a
    // number); kept while the worker runs, over restarts of networks
    modemnmt::NmtPhoneInfo& known(const Network& n, const std::string& number) { return m_known[knownKey(n, number)]; }
    static std::pair<int, std::string> knownKey(const Network& n, const std::string& number) {
        return std::make_pair(static_cast<int>(n.config.system), number);
    }
    static void trafficArea(const Network& n, int& y1, int& area);
    void action(const Cellular::MsgAction& action);
    // listening in: mode 0 off, 1 both sides (phone left), 2 from the phone, 3 to the phone
    void listen(int network, const QString& number, int mode);
    void listenOutput();                        // the listened call's audio to the speaker

    // the console: its leg on each network, the microphone and the speaker (its device)
    void setConsole(const CellularConsole& console);
    void makeConsole(Network& n);
    void consoleAction(const Cellular::MsgAction& action);
    Network *consoleNetwork(int network, const QString& number);
    Network *consoleBusy();                     // the network whose console leg has a call, null if none
    void consoleEvent(Network& n, const std::string& text);
    void reportConsole();
    void consoleOutput();
    int consoleOutputDevice() const;
    void applyOutputRates();
    void speakerSink(AudioFifo& fifo, bool& registered, bool on, int device = -1);
    // the SIP connection: started with its settings, each running network on it
    void setSip(const CellularSip& sip);
    void pollSip();                     // the SIP health, calls and state to the feature when they changed
    QTimer *m_sipTimer = nullptr;
    int m_sipHealth = 0;                // as last sent: modemcellular::SipHealth
    int m_sipCalls = 0;
    QString m_sipStatus;
    QString m_sipStartError;            // why the connection did not start, empty: it did (or is off)
    void attachSip(Network& n);
    void retireSip();
    // a short message by SIP for a number: the SIP status of the answer (in the worker's thread)
    int sipMessage(const std::string& from, const std::string& to, const std::string& text, std::string& reason);
    // a notice of waiting voice mail by SIP for a number: the phone's indicator (in the worker's thread)
    void sipVoiceMail(const std::string& number, bool waiting, int newMessages);
    CellularSip m_sip;
#ifdef CELLULAR_SIP
    std::unique_ptr<modemcellular::SipGateway> m_sipGateway;
    struct RetiringSip
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;    // set by the thread as it ends
    };
    std::vector<RetiringSip> m_sipRetiring;     // connections that end their calls and unregister
    void reapSip();                             // joins the retiring threads that ended
    bool m_sipRetried = false;                  // the start waits once for a retiring one's port
#endif
    CellularConsole m_console;
    std::unique_ptr<CellularMusicInput> m_microphone;
    float m_micGain = 1.0f;
    std::unique_ptr<modemcellular::CallListener> m_consoleSpeaker;
    AudioFifo m_consoleFifo;
    AudioBlockWriter m_consoleWriter{&m_consoleFifo, kSpeakerFifoSeconds};  // 20 ms blocks, after its FIFO
    bool m_consoleSink = false;
    std::vector<int16_t> m_consoleFrames;
    QDateTime m_consoleSince;
    QString m_consoleKeys;                      // touch tones the peer sent in the console's call
    int m_consoleState = 0;                     // as reported last
    uint64_t m_consoleTick = 0;

    std::unique_ptr<modemcellular::CallListener> m_listener;
    AudioFifo m_audioFifo;
    AudioBlockWriter m_listenWriter{&m_audioFifo, kSpeakerFifoSeconds};
    bool m_audioSink = false;                   // m_audioFifo is with the audio device
    int m_listenNetwork = 0;
    QString m_listenNumber;
    std::vector<int16_t> m_listenFrames;
    void setHandlers(Network& n);
    // the dialplan of a network to its exchange: the rules, their echo and music, the longest call
    void setDialplan(Network& n, const QList<CellularDialRule>& rules, int callLimitS);
    // what the rules ask of the network: the console's number, NMT's SMS centre, the log of each call
    void setRouting(Network& n);
    // the far end of a test call: the network's last echo or music rule (echo of 1 s without one)
    static std::unique_ptr<modemcellular::AudioEndpoint> testFarEnd(const Network& n);

    MessageQueue m_inputMessageQueue;
    MessageQueue *m_reports;
    const QObject *m_producer;
    uint32_t m_lead;
    bool m_direct;                              // in a blocking call of the feature
    std::map<ChannelAPI*, std::unique_ptr<Radio>> m_radios;
    std::vector<std::unique_ptr<Network>> m_networks;
    std::map<std::pair<int, std::string>, modemnmt::NmtPhoneInfo> m_known;     // by NMT system and number
    std::map<std::pair<int, std::string>, std::string> m_smsCentres;   // of the phones, from the book
    // touch tones in the speech of the phones (DTMF), by network id and number: the keys of a group are
    // logged together when the phone sent no key for a while
    struct ToneListener
    {
        std::unique_ptr<DVDTMF::Detector> detector;
        std::string keys;
        qint64 lastMs = 0;
    };
    std::map<std::pair<int, std::string>, ToneListener> m_tones;
    void flushTones(bool all);
    // short messages the centre keeps for a phone (by its number) until the phone fetches them
    std::map<std::string, std::deque<modemnmt::SmsDeliver>> m_held;
    std::map<int, std::deque<Network::QueuedSms>> m_parkedSms;  // by network id: its queue while it restarts
    std::map<int, std::set<QString>> m_warned;  // by network: the warnings logged since it was last on the air
    std::mutex m_warnedMutex;
    modemcellular::CarrierBatch m_rx;
    std::map<Radio*, modemcellular::CarrierBatch> m_txOut;
};

#endif // INCLUDE_FEATURE_CELLULARWORKER_H_
