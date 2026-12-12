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
#include <cmath>
#include <cstring>
#include <string>

#include <QDebug>
#include <QRegularExpression>
#include <QTimer>

#include "audio/audiodeviceinfo.h"
#include "audio/audiodevicemanager.h"
#include "channel/channelapi.h"
#include "dsp/dspcommands.h"
#include "dsp/dspengine.h"
#include "maincore.h"
#include "radiopagingpage.h"
#include "util/messagerecord.h"

#include <QUuid>
#include "pipes/messagepipes.h"
#include "pipes/objectpipe.h"

#include "carrierradio.h"
#include "echoendpoint.h"
#include "musicendpoint.h"
#include "tonegenerator.h"

#include "cellular.h"
#include "cellularsmstext.h"
#include "cellularworker.h"

MESSAGE_CLASS_DEFINITION(CellularWorker::MsgAddNetwork, Message)
MESSAGE_CLASS_DEFINITION(CellularWorker::MsgSmsCentres, Message)
MESSAGE_CLASS_DEFINITION(CellularWorker::MsgDialplan, Message)
MESSAGE_CLASS_DEFINITION(CellularWorker::MsgNames, Message)
MESSAGE_CLASS_DEFINITION(CellularWorker::MsgConsole, Message)
MESSAGE_CLASS_DEFINITION(CellularWorker::MsgSip, Message)

using modemnmt::ChannelType;
using modemnmt::NmtChannel;

namespace
{

const int kBlocksPerReport = 100;      // 1 s of 10 ms blocks
const int kBlocksPerLog = 1000;        // a line in the event log every 10 s
const int kBlocksPerKeepUp = 200;      // the receiver's pace over 2 s of the stream
const int kKeepUpLimit = 90;           // % of real time below which a window is slow
const int kSlowWindows = 3;            // slow windows in a row that take the network off (6 s)
const int kBlocksPerSpeech = 20;       // the call meters: 200 ms, the step of their 2 s window
// carriers of two networks closer than this on one stream are on the same channel
const double kMinSeparation = 12500.0;

QString typeName(ChannelType type)
{
    switch (type)
    {
    case ChannelType::Cc: return "CC";
    case ChannelType::Cca: return "CC A";
    case ChannelType::Ccb: return "CC B";
    case ChannelType::Tc: return "TC";
    case ChannelType::AcTc: return "AC/TC";
    case ChannelType::CcTc: return "CC/TC";
    case ChannelType::Test: return "test";
    }
    return "?";
}

QString stateName(NmtChannel::State state)
{
    switch (state)
    {
    // the signalling states of NMT Doc 450-1 (1997) 4.4.1: scheme A call from the MS, B call to
    // the MS, C switching call in progress, D roaming updating, 4.4.1.3 clearing
    case NmtChannel::State::Idle: return "idle";
    case NmtChannel::State::RoamingIdent: return "D4 MTX requests identity";
    case NmtChannel::State::RoamingConfirm: return "D6 roaming updating confirmation";
    case NmtChannel::State::MoIdent: return "A4 MTX requests identity";
    case NmtChannel::State::MoConfirm: return "A6 MTX ready to receive digits";
    case NmtChannel::State::MoDialling: return "A7 transmission of digits";
    case NmtChannel::State::MoComplete: return "A8 address complete";
    case NmtChannel::State::Active: return "speech";
    case NmtChannel::State::MtIdent: return "B7 MTX requests identity";
    case NmtChannel::State::MtRinging: return "B10 MTX sends ringing order";
    case NmtChannel::State::MtComplete: return "B13 answer";
    case NmtChannel::State::MoRelease: return "MS clearing";
    case NmtChannel::State::MtRelease: return "MTX clearing";
    case NmtChannel::State::ScipOrder: return "C switching: channel order";
    case NmtChannel::State::ScipIdent: return "C switching: MS to the new TC";
    case NmtChannel::State::ScipIdentReq: return "C switching: MTX requests identity";
    case NmtChannel::State::ScipRelease: return "C switching: forced release";
    case NmtChannel::State::MftIn: return "MFT converter in";
    case NmtChannel::State::Mft: return "MFT converter";
    case NmtChannel::State::MftOut: return "MFT converter out";
    case NmtChannel::State::PowerChange: return "MS output power change";
    case NmtChannel::State::RecallProceed: return "register recall";
    case NmtChannel::State::RecallDigits: return "register recall: digits";
    case NmtChannel::State::RecallEnd: return "register recall: end";
    case NmtChannel::State::MtAutoanswer: return "SMS call: MTX sends SMS mode order (automatic answer)";
    case NmtChannel::State::MwiClear: return "MTX clearing with message waiting";
    case NmtChannel::State::MwiInCall: return "message waiting indication";
    case NmtChannel::State::Sms: return "short message";
    }
    return "?";
}

QString spanText(const modemcellular::WireSpan& span)
{
    return QString("%1 MHz, %2 kS/s").arg(span.centre / 1e6, 0, 'f', 4).arg(span.sampleRate / 1e3, 0, 'f', 1);
}

// Why a device does not take the carriers of a network, in plain words with the fix: the carriers
// it leaves out (their frequencies) and the centre that takes all the carriers of the network.
// Empty if it takes them all.
struct Uncovered
{
    double low = 0.0;
    double high = 0.0;
    std::vector<double> all;
    double half = 0.0;
    bool any = false;

    void add(double frequency, bool covered)
    {
        all.push_back(frequency);
        if (!covered)
        {
            low = any ? std::min(low, frequency) : frequency;
            high = any ? std::max(high, frequency) : frequency;
            any = true;
        }
    }
    QString text(const char *device, const char *link, const modemcellular::WireSpan& span) const
    {
        if (!any) {
            return QString();
        }
        // the problem first (a narrow cell shows that much), then one way out: any centre that takes
        // the carriers will do; a rate too low for their span is fixed by no centre
        const double needed = modemcellular::CarrierRadio::rateFor(all, half);
        if (span.sampleRate > 0.0 && span.sampleRate < needed)
        {
            const double allLow = *std::min_element(all.begin(), all.end());
            const double allHigh = *std::max_element(all.begin(), all.end());
            return QString("the %1 rate is too low: the %2 spans %3 MHz, %4 kS/s takes %5 MHz; %6 kS/s at least")
                .arg(device).arg(link).arg((allHigh - allLow + 2.0 * half) / 1e6, 0, 'f', 3)
                .arg(span.sampleRate / 1e3, 0, 'f', 0)
                .arg(modemcellular::CarrierRadio::kUsableFraction * span.sampleRate / 1e6, 0, 'f', 3)
                .arg(needed / 1e3, 0, 'f', 0);
        }
        return QString("the %1 at %2 MHz misses the %3 %4 MHz (e.g. %5 MHz takes it)")
            .arg(device).arg(span.centre / 1e6, 0, 'f', 4).arg(link)
            .arg(low == high ? QString::number(low / 1e6, 'f', 4) : QString("%1 - %2").arg(low / 1e6, 0, 'f', 4).arg(high / 1e6, 0, 'f', 4))
            .arg(modemcellular::CarrierRadio::centreFor(all, half, span.sampleRate) / 1e6, 0, 'f', 4);
    }
};

template <typename Carriers>
QString coverReason(const Carriers& carriers, double half, const modemcellular::WireSpan& rxSpan, const modemcellular::WireSpan& txSpan)
{
    Uncovered down, up;
    down.half = half;
    up.half = half;
    for (const auto& c : carriers)
    {
        if (!c.planned) {
            continue;
        }
        down.add(c.frequency.downlink, c.txStream >= 0);
        up.add(c.frequency.uplink, c.rxStream >= 0);
    }
    QStringList parts;
    const QString tx = down.text("transmitter", "downlink", txSpan);
    const QString rx = up.text("receiver", "uplink", rxSpan);
    if (!tx.isEmpty()) {
        parts.append(tx);
    }
    if (!rx.isEmpty()) {
        parts.append(rx);
    }
    return parts.join("; ");
}

bool sameSpan(const modemcellular::WireSpan& a, const modemcellular::WireSpan& b)
{
    return a.centre == b.centre && a.sampleRate == b.sampleRate;
}

QString issueText(const modemnmt::NmtPlanIssue& issue)
{
    return QString("%1: %2").arg(issue.error ? "error" : "warning").arg(QString::fromStdString(issue.text));
}

} // namespace

CellularWorker::CellularWorker(MessageQueue *reports, const QObject *producer, uint32_t lead) :
    m_reports(reports),
    m_producer(producer),
    m_lead(lead),
    m_direct(false)
{
    connect(&m_inputMessageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));
    // the SIP connection's health, calls and state, looked at once a second (a child: it moves to
    // the worker's thread with it)
    m_sipTimer = new QTimer(this);
    m_sipTimer->setInterval(1000);
    connect(m_sipTimer, &QTimer::timeout, this, &CellularWorker::pollSip);
}

// The SIP connection to the feature (the button, the report): its health, its calls and its state
// text, when one of them changed
void CellularWorker::pollSip()
{
    int health = 0;
    int calls = 0;
    QString status;
#ifdef CELLULAR_SIP
    if (m_sipGateway)
    {
        health = static_cast<int>(m_sipGateway->health());
        calls = m_sipGateway->activeCalls();
        status = QString::fromStdString(m_sipGateway->status());
    }
    else if (m_sip.m_enabled && !m_sipStartError.isEmpty())
    {
        // on, but it could not start (its port taken, its server's name not found)
        health = static_cast<int>(modemcellular::SipHealth::Failed);
        status = "does not start: " + m_sipStartError;
    }
#endif
    if (health == m_sipHealth && calls == m_sipCalls && status == m_sipStatus) {
        return;
    }
    m_sipHealth = health;
    m_sipCalls = calls;
    m_sipStatus = status;
    m_reports->push(Cellular::MsgReportSip::create(health, calls, status));
}

CellularWorker::~CellularWorker()
{
    speakerSink(m_audioFifo, m_audioSink, false);
    speakerSink(m_consoleFifo, m_consoleSink, false);
#ifdef CELLULAR_SIP
    // the SIP calls end and the legs leave the systems before these go
    m_sipGateway.reset();
    for (RetiringSip& r : m_sipRetiring) {
        r.thread.join();
    }
#endif
    for (std::unique_ptr<Network>& n : m_networks) {
        n->console.reset();
    }
    // the bridges go before the systems they connect
    for (std::unique_ptr<Network>& n : m_networks)
    {
        n->bridge.reset();
        n->ampsBridge.reset();
        n->cellular.reset();
        n->station.reset();
        n->ampsStation.reset();
    }
}

void CellularWorker::handleInputMessages()
{
    Message* message;

    while ((message = m_inputMessageQueue.pop()))
    {
        if (MsgAddNetwork::match(*message)) {
            addNetwork(static_cast<const MsgAddNetwork&>(*message));
        } else if (MsgDialplan::match(*message)) {
            const MsgDialplan& plan = static_cast<const MsgDialplan&>(*message);
            for (const std::unique_ptr<Network>& n : m_networks)
            {
                if (n->id == plan.m_id && n->cellular) {
                    setDialplan(*n, plan.m_dialplan, plan.m_callLimitS);
                }
            }
        } else if (Cellular::MsgAction::match(*message)) {
            action(static_cast<const Cellular::MsgAction&>(*message));
        } else if (MsgSmsCentres::match(*message)) {
            m_smsCentres = static_cast<const MsgSmsCentres&>(*message).m_centres;
        } else if (MsgNames::match(*message)) {
            rename(static_cast<const MsgNames&>(*message));
        } else if (MsgConsole::match(*message)) {
            setConsole(static_cast<const MsgConsole&>(*message).m_console);
        } else if (MsgSip::match(*message)) {
            setSip(static_cast<const MsgSip&>(*message).m_sip);
        } else if (DSPConfigureAudio::match(*message)
            && static_cast<const DSPConfigureAudio&>(*message).getAudioType() == DSPConfigureAudio::AudioOutput) {
            applyOutputRates();
        }
        delete message;
    }
}

void CellularWorker::log(int network, const QString& text, Cellular::MsgReportLog::Kind kind)
{
    using K = Cellular::MsgReportLog;
    // the lines of the actions start with the name of the action; errors and warnings say so
    if (kind == K::Event)
    {
        const QString first = text.section(' ', 0, 0);
        if (first == "call" || first == "hangup" || first == "release" || first == "move" || first == "flashinfo") {
            kind = K::Call;
        } else if (first == "sms" || first == "hold") {
            kind = K::Sms;
        } else if (first == "mwi") {
            kind = K::Mwi;
        } else if (first == "power") {
            kind = K::Power;
        } else if (first == "error:" || first == "warning:") {
            kind = K::Warning;
        } else if (text.startsWith("the network is off") || first == "started" || first == "started," || first == "stopped"
            || text.contains(" s on the air, ")) {
            kind = K::Network;
        } else {
            // what a system says of a phone: "2162177526: register ack", "2162177526: call"
            static const QRegularExpression ofPhone("^[0-9]{7,10}: ");
            if (ofPhone.match(text).hasMatch()) {
                kind = text.contains("regist") ? K::Phone : text.contains("Message Waiting") ? K::Mwi : K::Call;
            }
        }
    }
    // why a network is off is said once: the same line again (each try to bind it) is left out until
    // the network is on the air or stopped
    if (kind == K::Warning || text.startsWith("the network is off") || text.startsWith("waiting for "))
    {
        std::lock_guard<std::mutex> lock(m_warnedMutex);    // lines come from the SIP thread too
        if (!m_warned[network].insert(text).second) {
            return;
        }
    }
    else if (kind == K::Network && (text.startsWith("on the air") || text == "stopped"))
    {
        std::lock_guard<std::mutex> lock(m_warnedMutex);
        m_warned.erase(network);
    }
    qInfo().noquote() << QString("CellularWorker: network %1: %2").arg(network).arg(text);
    if (m_reports) {
        m_reports->push(Cellular::MsgReportLog::create(network, text, kind));
    }
}

// The frames a channel sends on its own all the time: the indications of its type.
static bool indicationFrame(modemnmt::MessageType type)
{
    using MT = modemnmt::MessageType;
    return type == MT::Frame1a || type == MT::Frame1aA || type == MT::Frame1aB || type == MT::Frame1b
        || type == MT::Frame4 || type == MT::Frame4b || type == MT::Frame30;
}

// A frame from a phone that this channel can take: a frame of the standard, with the number of
// this channel in it if its type has one.
static bool frameOfChannel(const modemnmt::NmtChannel& channel, const modemnmt::Frame& frame)
{
    if (frame.mt == modemnmt::MessageType::FrameUnknownMtx || frame.mt == modemnmt::MessageType::FrameUnknownBsMs) {
        return false;
    }
    if (!std::strchr(modemnmt::frameDef(frame.mt).digits, 'N')) {
        return true;
    }

    int number = 0;
    int power = 0;

    return modemnmt::decodeChannel(channel.config().system, frame.channelNo, number, power)
        && (number % 1024) == (channel.config().channel % 1024);
}

// Every frame from the phones; the frames to the phones but the indications of the channel (pages
// and orders of a calling channel are there), a frame sent again and again once with its count.
void CellularWorker::traceFrame(Network& n, size_t index, bool toPhone, const modemnmt::Frame& frame, double quality, double level)
{
    if (!n.station || !n.station->system() || index >= n.traces.size()) {
        return;
    }

    const modemnmt::NmtChannel& channel = n.station->system()->channel(index);
    Network::Trace& trace = n.traces[index];
    const int number = channel.config().channel;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    // the indications between them do not break a run of the same frame (pages of a calling channel)
    if (toPhone && indicationFrame(frame.mt)) {
        return;
    }
    if (!toPhone) {
        notePhone(n, index, frame, quality);        // every frame, also the repeats that are not shown
    }

    // each direction folds its own runs: the phone's idle frames do not break the network's run
    const bool nmt900 = n.config.system == modemnmt::System::Nmt900;
    modemnmt::NmtTraceFold& fold = toPhone ? trace.out : trace.in;
    (toPhone ? trace.outAt : trace.inAt) = now;

    // far below the strongest carrier of the receiver and no frame for this channel (no frame at
    // all, or the channel number of another): a product of that carrier, which the channel ignores
    const float below = (!toPhone && n.rx && index < n.levels.size()) ? n.rx->strongestLevel() - n.levels[index] : 0.0f;

    if (below >= kProductRange && !frameOfChannel(channel, frame))
    {
        static const char * const kProduct = "product of a stronger carrier, no frame";

        if (fold.repeat(kProduct)) {
            return;
        }
        flushTrace(n, index, toPhone);
        trace.inType = kProduct;
        log(n.id, QString("ch %1 < %2: %3 dB below the strongest carrier of the receiver (quality %4, level %5 dB)")
            .arg(number)
            .arg(kProduct)
            .arg(below, 0, 'f', 0)
            .arg(quality, 0, 'f', 2)
            .arg(20.0 * std::log10(std::max(level, 1e-6)), 0, 'f', 1), Cellular::MsgReportLog::Frame);
        return;
    }

    const std::string text = modemnmt::describeFrame(frame, nmt900);

    if (fold.repeat(text)) {
        return;
    }
    flushTrace(n, index, toPhone);
    (toPhone ? trace.outType : trace.inType) = QString::fromStdString(modemnmt::frameTitle(frame.mt, nmt900));
    if (toPhone)
    {
        log(n.id, QString("ch %1 > %2").arg(number).arg(QString::fromStdString(text)), Cellular::MsgReportLog::Frame);
        return;
    }
    log(n.id, QString("ch %1 < %2 (quality %3, level %4 dB)")
        .arg(number)
        .arg(QString::fromStdString(text))
        .arg(quality, 0, 'f', 2)
        .arg(20.0 * std::log10(std::max(level, 1e-6)), 0, 'f', 1), Cellular::MsgReportLog::Frame);
}

static const char* serviceEndName(modemnmt::NmtServiceEnd result)
{
    switch (result)
    {
    case modemnmt::NmtServiceEnd::Ok: return "delivered";
    case modemnmt::NmtServiceEnd::NoAck: return "sent, not acknowledged";
    case modemnmt::NmtServiceEnd::Undelivered: return "not delivered";
    case modemnmt::NmtServiceEnd::Unreachable: return "the phone did not answer the page";
    case modemnmt::NmtServiceEnd::NoChannel: return "no traffic channel became free";
    case modemnmt::NmtServiceEnd::Rejected: return "refused by the phone";
    }
    return "?";
}

// why a phone refused a short message, in words (the RP cause of its RP-ERROR, GSM 04.11 8.2.5.4)
static QString rpCauseText(uint8_t cause)
{
    switch (cause)
    {
    case modemnmt::SmsCauseMemoryFull: return QString("its memory for messages is full (RP cause %1)").arg(cause);
    case modemnmt::SmsCauseProtocolError: return QString("a protocol error (RP cause %1)").arg(cause);
    case 0: return QString();
    default: return QString("RP cause %1").arg(cause);
    }
}

static QString numberText(const modemnmt::NmtSubscriber& subscriber)
{
    return QString::fromStdString(modemnmt::NmtCellularBridge::numberOf(subscriber));
}

// where the dialplan sends a call, in words: "SMS centre", "phone", "phone, not registered here:
// paged", "console", "echo, 1.0 s, 0 dB", "refused (busy)"
static QString routeType(const modemcellular::CellularSystem& cellular, const std::string& caller, const std::string& dialled)
{
    const modemcellular::Dialplan::Result r = cellular.route(caller, dialled);

    if (r.rule == 0) {
        return "refused (unknown number)";
    }
    switch (r.target)
    {
    case modemcellular::DialRule::Target::SmsCentre: return "SMS centre";
    case modemcellular::DialRule::Target::Phone:
        return cellular.isRegistered(r.dialled) ? QString("phone") : QString("phone, not registered here: paged");
    case modemcellular::DialRule::Target::Console: return "console";
    default: break;
    }
    // the rule's own words are at the end of the trace: "..., to echo, 1.0 s, 0 dB"
    const QString trace = QString::fromStdString(r.trace);
    return trace.mid(trace.lastIndexOf(", to ") + 5);
}

// The DCS a message to a phone goes with (as smsBuildDeliver): 0x30 + set if a code is 80h or above
static uint8_t sentDcs(const modemnmt::SmsDeliver& message)
{
    for (uint8_t c : CellularSmsText::codesOf(message.text))
    {
        if (c & 0x80) {
            return static_cast<uint8_t>(0x30 | (message.set & 0x0f));
        }
    }
    return 0x00;
}

void CellularWorker::smsRecord(const Network& n, bool fromPhone, const QString& phone, const QString& other, uint8_t dcs,
    const std::vector<uint8_t>& codes)
{
    MessageRecord record;
    const RadioPagingCharset::Codepage& codepage = CellularSmsText::forDcs(dcs);

    record.m_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    record.m_timestamp = QDateTime::currentMSecsSinceEpoch();
    record.m_direction = fromPhone ? MessageRecord::DirectionRX : MessageRecord::DirectionTX;
    record.m_protocol = "nmt";
    record.m_mode = "SMS";
    record.m_kind = MessageRecord::KindMessage;
    record.m_msgType = "alphanumeric";
    record.m_address = phone;
    record.m_text = CellularSmsText::decode(dcs, codes);
    record.m_rawData = QByteArray(reinterpret_cast<const char*>(codes.data()), static_cast<int>(codes.size()));
    record.m_rawBits = static_cast<int>(codes.size()) * ((dcs & 0xf0) == 0x30 ? 8 : 7);
    record.m_channel = QString("Cellular %1").arg(n.name);
    record.m_quality = MessageRecord::QualityClean;     // the data link delivered it whole (its check sums)
    // the codes and their codepage, so the text can be shown with another one (recode)
    record.m_protocolData.insert("alpha_codes", QString(record.m_rawData.toHex()));
    record.m_protocolData.insert("charset", RadioPagingPage::charsetData(codepage.key()));
    record.m_protocolData.insert("dcs", dcs);
    record.m_protocolData.insert(fromPhone ? "destination" : "originator", other);
    if (m_reports) {
        m_reports->push(MainCore::MsgMessageRecord::create(nullptr, record));
    }
}

// A short message of the tester to a phone: from the number of the centre, sent now, the text in the codes of
// the codepage of the network (7-bit GSM, or 8-bit with the DCS of its NMT Character Set). A character
// without a code there: bad is it (the message is not to be sent).
static modemnmt::SmsDeliver deliverMessage(const QString& codepage, const std::string& centre, const QString& text,
    QString& bad)
{
    modemnmt::SmsDeliver message;
    const QDateTime now = QDateTime::currentDateTime();
    const RadioPagingCharset::Key key = CellularSmsText::keyOf(codepage);
    const RadioPagingCharset::Codepage& cp = CellularSmsText::codepage(key);
    std::string codes;

    bad.clear();
    message.originator = centre.empty() ? "0" : centre;
    if (CellularSmsText::encode(cp, text, codes, bad))
    {
        message.text = codes;
        message.set = CellularSmsText::set(cp);
    }
    else {
        message.text = text.toStdString();
    }
    message.time.year = now.date().year() % 100;
    message.time.month = now.date().month();
    message.time.day = now.date().day();
    message.time.hour = now.time().hour();
    message.time.minute = now.time().minute();
    message.time.second = now.time().second();
    message.time.zoneQuarters = now.offsetFromUtc() / 900;
    return message;
}

// What the protocol tells about the services the tester started, and messages from the phones.
void CellularWorker::setHandlers(Network& n)
{
    const int id = n.id;
    modemnmt::NmtSystem& system = *n.station->system();

    // what a phone shows of itself: the numbers it dials, its SMS centre when it really speaks to it
    auto learnCentre = [this, &n](const modemnmt::NmtSubscriber& subscriber) {
        int y1, area;
        trafficArea(n, y1, area);
        const std::string number = numberText(subscriber).toStdString();
        // the number of this call: the dial observer noted it just before the call became a
        // short message call (the network's centre or the phone's own)
        modemnmt::NmtPhoneInfo& info = known(n, number);
        const std::string centre = info.dialled().empty() ? n.config.smscNumber : info.dialled().front().number;
        info.noteSmsCentre(centre, y1, area);
        if (m_reports) {
            m_reports->push(Cellular::MsgBookLearn::create(Cellular::MsgBookLearn::SmsCentre, modemnmt::standardOf(n.config.system), number,
                centre, y1, area));
        }
    };
    // touch tones the phone sends in a call (keys pressed, or a code the phone sends by itself)
    // listening in: both directions of the listened call
    system.setAudioTapToMobile([this, id](const modemnmt::NmtSubscriber& subscriber, const float *samples, int count) {
        speechToPhone(id, numberText(subscriber), samples, count);
    });
    system.setAudioTap([this, id](const modemnmt::NmtSubscriber& subscriber, const float *samples, int count) {
        speechFromPhone(id, numberText(subscriber), samples, count);
    });
    // a phone's own SMS centre (learned or picked in its record) reaches the centre too
    system.setSmsCentreOf([this, &n](const modemnmt::NmtSubscriber& subscriber) {
        const auto it = m_smsCentres.find(std::make_pair(static_cast<int>(n.config.system), numberText(subscriber).toStdString()));
        return it != m_smsCentres.end() ? it->second : std::string();
    });
    // the dialplan decides what is an SMS call; its rule "the caller's SMS centre" asks the system
    modemcellular::CellularSystem *cellular = n.cellular.get();
    cellular->setSmsCentreCheck([&system](const std::string& caller, const std::string& dialled) {
        if (caller.size() != 7) {
            return false;
        }
        modemnmt::NmtSubscriber subscriber;
        subscriber.country = caller[0];
        subscriber.number = caller.substr(1);
        return system.isSmsCentreNumber(subscriber, dialled);
    });
    system.setSmsCallFilter([cellular](const modemnmt::NmtSubscriber& subscriber, const std::string& dialled) {
        return cellular->route(numberText(subscriber).toStdString(), dialled).target == modemcellular::DialRule::Target::SmsCentre;
    });
    system.setDialObserver([this, &n](const modemnmt::NmtSubscriber& subscriber, const std::string& dialled) {
        int y1, area;
        trafficArea(n, y1, area);
        const std::string number = numberText(subscriber).toStdString();
        known(n, number).noteDialled(dialled, y1, area);
        // where the call goes, by the dialplan: the number and what answers it
        const QString type = n.cellular ? routeType(*n.cellular, number, dialled) : QString("refused");
        const QString to = QString::fromStdString(dialled);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        n.callInfo[number] = {QString("call to %1 (%2)").arg(to).arg(type.section(',', 0, 0)), now};
        // the called phone by its number as the rule makes it (a rule may strip or add digits)
        if (type.startsWith("phone") && n.cellular)
        {
            const modemcellular::Dialplan::Result r = n.cellular->route(number, dialled);
            n.callInfo[r.dialled.empty() ? dialled : r.dialled] = {QString("call from %1 (phone)").arg(QString::fromStdString(number)), now};
        }
        log(n.id, QString("%1 calls %2: %3").arg(QString::fromStdString(number)).arg(to).arg(type), Cellular::MsgReportLog::Call);
        if (m_reports) {
            m_reports->push(Cellular::MsgBookLearn::create(Cellular::MsgBookLearn::Dialled, modemnmt::standardOf(n.config.system), number, dialled, y1, area));
        }
    });
    system.setSmsHandlers(
        [this, id, learnCentre, &n](const modemnmt::NmtSubscriber& subscriber, const modemnmt::SmsSubmit& message) -> uint8_t {
            learnCentre(subscriber);
            smsRecord(n, true, numberText(subscriber), QString::fromStdString(message.destination), message.dcs, message.codes);
            // the text with the codepage of its DCS (GSM, or the NMT Character Set of an 8-bit message)
            const QString text = CellularSmsText::decode(message.dcs, message.codes);
            log(id, QString("SMS from %1 to %2: %3").arg(numberText(subscriber))
                .arg(QString::fromStdString(message.destination)).arg(text),
                Cellular::MsgReportLog::Sms);
#ifdef CELLULAR_SIP
            // a number the network's dialplan sends to SIP: the message goes on there, in UTF-8 (the
            // centre takes it either way: the result of SIP is in the log)
            if (m_sipGateway && n.cellular)
            {
                const std::string caller = numberText(subscriber).toStdString();
                const modemcellular::Dialplan::Result r = n.cellular->route(caller, message.destination);
                if (r.rule > 0 && r.target == modemcellular::DialRule::Target::Sip) {
                    m_sipGateway->sendMessage(id, r.caller.empty() ? caller : r.caller, r.dialled, text.toUtf8().toStdString());
                }
            }
#endif
            return 0;
        },
        [this, id, &n](const modemnmt::NmtSubscriber& subscriber, modemnmt::NmtServiceEnd result, uint8_t cause) {
            const std::string number = numberText(subscriber).toStdString();
            const QString why = cause ? ": " + rpCauseText(cause) : QString();
            const bool memoryFull = result == modemnmt::NmtServiceEnd::Rejected && cause == modemnmt::SmsCauseMemoryFull;
            if (memoryFull) {
                n.smsMemoryFull.insert(number);
            } else if (result == modemnmt::NmtServiceEnd::Ok) {
                n.smsMemoryFull.erase(number);
            }
            auto it = std::find_if(n.smsQueue.begin(), n.smsQueue.end(),
                [&number](const Network::QueuedSms& q) { return q.inFlight && q.number == number; });
            if (it == n.smsQueue.end())
            {
                log(id, QString("SMS to %1: %2%3").arg(numberText(subscriber)).arg(serviceEndName(result)).arg(why), Cellular::MsgReportLog::Sms);
                return;
            }
            // delivered, or refused for good: out of the queue; else it waits for its next try
            const bool retry = memoryFull || (result != modemnmt::NmtServiceEnd::Ok && result != modemnmt::NmtServiceEnd::Rejected);
            if (!retry)
            {
                log(id, QString("%1: %2%3%4").arg(it->what).arg(serviceEndName(result)).arg(why)
                    .arg(result == modemnmt::NmtServiceEnd::Ok ? QString(it->attempts > 1 ? " (attempt %1)" : "").arg(it->attempts)
                        : QString(", dropped")), Cellular::MsgReportLog::Sms);
                n.smsQueue.erase(it);
                return;
            }
            it->inFlight = false;
            it->next = QDateTime::currentMSecsSinceEpoch() + 1000LL * n.smsRetryS;
            log(id, QString("%1: %2%3; tried again in %4 s (kept until %5)").arg(it->what).arg(serviceEndName(result)).arg(why)
                .arg(n.smsRetryS).arg(QDateTime::fromMSecsSinceEpoch(it->expires).toString("HH:mm:ss")), Cellular::MsgReportLog::Sms);
        });
    system.setSmsRequestHandler([this, &n, learnCentre](const modemnmt::NmtSubscriber& subscriber, modemnmt::SmsRpKind kind,
            modemnmt::SmsDeliver& message) {
        const QString who = numberText(subscriber);
        learnCentre(subscriber);

        if (kind != modemnmt::SmsRpKind::ReadyToReceive)
        {
            // its queued messages go now (one after the other)
            const std::string number = who.toStdString();
            n.smsMemoryFull.erase(number);
            int waiting = 0;
            for (Network::QueuedSms& q : n.smsQueue)
            {
                if (q.number == number && !q.inFlight)
                {
                    q.next = 0;
                    waiting++;
                }
            }
            log(n.id, QString("%1 called the SMS centre: it has memory for messages again%2").arg(who)
                .arg(waiting ? QString(", its %1 queued message(s) go now").arg(waiting) : QString()), Cellular::MsgReportLog::Sms);
            return false;
        }
        auto it = m_held.find(who.toStdString());
        if (it == m_held.end() || it->second.empty())
        {
            log(n.id, QString("%1 called the SMS centre: it asks for its waiting messages, none wait").arg(who), Cellular::MsgReportLog::Sms);
            return false;
        }
        message = it->second.front();
        it->second.pop_front();
        log(n.id, QString("%1 called the SMS centre: it asks for its waiting messages, it gets \"%2\" (%3 more waiting)")
            .arg(who).arg(CellularSmsText::decode(message.set ? static_cast<uint8_t>(0x30 | message.set) : 0x00,
                CellularSmsText::codesOf(message.text))).arg(it->second.size()), Cellular::MsgReportLog::Sms);
        return true;
    });
    // Register recall (the R key, 13a L(5), NMT Doc 450-1 4.4.1.10): the phone asks for a register in a
    // call and sends digits. The standard leaves their meaning to the exchange (hold for enquiry,
    // conference ...); this tester has no such service yet: the digits are logged, the phone gets
    // "address complete" after the timeout (STUB: a service map would go here).
    // Call waiting by the recall: R0 refuses the waiting call, R1 ends the current call and takes the
    // other, R2 holds it and takes the other (again: swaps); R alone (Send without a digit) as R2.
    system.setRecallHandlers(
        [this, id, &n](const modemnmt::NmtSubscriber& subscriber, char digit) {
            const QString who = numberText(subscriber);
            if ((digit == '0' || digit == '1' || digit == '2') && n.cellular)
            {
                const modemcellular::CallRouter::WaitingAction action = digit == '0' ? modemcellular::CallRouter::WaitingAction::Refuse
                    : digit == '1' ? modemcellular::CallRouter::WaitingAction::ReleaseAndTake : modemcellular::CallRouter::WaitingAction::Swap;
                if (n.cellular->waitingAction(who.toStdString(), action))
                {
                    log(id, QString("call waiting: %1 R%2: %3").arg(who).arg(QChar(digit)).arg(digit == '0' ? "refuses the waiting call"
                        : digit == '1' ? "ends its call and takes the other" : "holds its call and takes the other"), Cellular::MsgReportLog::Call);
                    return true;
                }
            }
            log(id, QString("register recall from %1: digit %2").arg(who).arg(QChar(digit)), Cellular::MsgReportLog::Call);
            return false;       // not for call waiting: the recall ends by its timeout
        },
        [this, id, &n](const modemnmt::NmtSubscriber& subscriber, const std::string& digits) {
            const QString who = numberText(subscriber);
            if (digits.empty() && n.cellular && n.cellular->waitingAction(who.toStdString(), modemcellular::CallRouter::WaitingAction::Swap))
            {
                log(id, QString("call waiting: %1 R: holds its call and takes the other").arg(who), Cellular::MsgReportLog::Call);
                return;
            }
            if (digits.size() == 1 && (digits[0] == '0' || digits[0] == '1' || digits[0] == '2')) {
                return;         // done at the digit (or nothing waited: logged there)
            }
            log(id, QString("register recall from %1 over: \"%2\" (no exchange service for it yet)")
                .arg(who).arg(QString::fromStdString(digits)), Cellular::MsgReportLog::Call);
        });
    system.setMwiHandler([this, id](const modemnmt::NmtSubscriber& subscriber, uint8_t flags, modemnmt::NmtServiceEnd result) {
        log(id, QString("message waiting indicators 0x%1 to %2: %3").arg(flags, 2, 16, QChar('0'))
            .arg(numberText(subscriber)).arg(serviceEndName(result)), Cellular::MsgReportLog::Mwi);
    });
    system.setPowerHandler([this, id](const modemnmt::NmtSubscriber& subscriber, int level, bool done) {
        log(id, QString("power of %1 to level %2: %3").arg(numberText(subscriber)).arg(level)
            .arg(done ? "the phone took it" : "the phone did not take it"), Cellular::MsgReportLog::Power);
    });
    n.caller->setEventHandler([this, id](const std::string& text) {
        log(id, QString::fromStdString(text), Cellular::MsgReportLog::Call);
    });
}

// The speech of a phone's call (8 kHz) of either system: the listener of that call hears it; the
// touch tones the phone sends (keys pressed, or a code the phone sends by itself) are collected
// for the log, and the console shows those of the phone it talks to at once
void CellularWorker::speechFromPhone(int id, const QString& number, const float *samples, int count)
{
    if (m_listener && id == m_listenNetwork && number == m_listenNumber) {
        m_listener->fromPhone(samples, count);
    }
    ToneListener& t = m_tones[std::make_pair(id, number.toStdString())];
    if (!t.detector) {
        // the call audio of the tap is at the call rate (8 kHz), not the channel's
        t.detector = std::make_unique<DVDTMF::Detector>(modemcellular::kAudioSampleRate);
    }
    std::vector<DVDTMF::Detector::Key> keys;
    t.detector->process(samples, count, keys);
    for (const DVDTMF::Detector::Key& k : keys)
    {
        t.keys += k.m_key;
        t.lastMs = QDateTime::currentMSecsSinceEpoch();
        Network *busy = consoleBusy();
        if (busy && busy->id == id && busy->console->peer() == number.toStdString())
        {
            m_consoleKeys += QChar(k.m_key);
            m_consoleState = -1;
        }
    }
}

void CellularWorker::speechToPhone(int id, const QString& number, const float *samples, int count)
{
    if (m_listener && id == m_listenNetwork && number == m_listenNumber) {
        m_listener->toPhone(samples, count);
    }
}

void CellularWorker::action(const Cellular::MsgAction& msg)
{
    if (Cellular::MsgAction::isConsole(msg.getAction()))
    {
        consoleAction(msg);
        return;
    }
    Network *found = nullptr;
    for (const std::unique_ptr<Network>& network : m_networks)
    {
        if (network->id == msg.getNetwork()) {
            found = network.get();
        }
    }

    const QString what = QString("%1 %2").arg(Cellular::MsgAction::name(msg.getAction())).arg(msg.getNumber());
    if (!found || !running(*found))
    {
        log(msg.getNetwork(), what + ": the network is not on the air");
        return;
    }

    Network& n = *found;
    if (n.ampsStation)
    {
        ampsAction(n, msg, what);
        return;
    }
    if (msg.getAction() == Cellular::MsgAction::Audit || msg.getAction() == Cellular::MsgAction::DisableDtmf
        || msg.getAction() == Cellular::MsgAction::FlashInfo)
    {
        log(n.id, what + ": refused: an order of AMPS");
        return;
    }
    modemnmt::NmtSystem& system = *n.station->system();
    const std::string number = msg.getNumber().toStdString();
    const bool valid = number.size() == 7 && number.find_first_not_of("0123456789") == std::string::npos;

    if (!valid)
    {
        log(n.id, what + ": the number is the country digit and six digits, e.g. 3726136");
        return;
    }

    const char country = number[0];
    const std::string digits = number.substr(1);
    bool ok = false;
    QString refused;        // why the protocol may refuse it

    switch (msg.getAction())
    {
    case Cellular::MsgAction::Call:
    {
        modemcellular::Cause cause = modemcellular::Cause::Normal;
        std::unique_ptr<modemcellular::AudioEndpoint> endpoint = testFarEnd(n);
        const bool registered = system.isRegistered(country, digits);
        ok = n.caller->call(number, "", n.bridge->legOf(number), std::move(endpoint), &cause);
        if (ok) {
            n.callInfo[number] = {QString("call from the tester (%1)").arg(n.music ? "music" : "echo"), QDateTime::currentMSecsSinceEpoch()};
        }
        log(n.id, ok
            ? QString("%1: paging the phone (%2), the far end is %3").arg(what).arg(registered ? "registered" : "not registered")
                .arg(n.music ? "music" : "echo")
            : QString("%1: refused (%2)").arg(what).arg(modemcellular::TestCaller::causeName(cause)));
        return;
    }
    case Cellular::MsgAction::HangUp:
        n.caller->hangUp();
        log(n.id, what + ": hung up");
        return;
    case Cellular::MsgAction::Release:
        // the test call of this phone: its caller hangs up; any other call: the network releases it
        if (n.caller->state() != modemcellular::TestCaller::State::Idle && n.caller->number() == msg.getNumber().toStdString())
        {
            n.caller->hangUp();
            log(n.id, what + ": the test call hung up");
            return;
        }
        ok = system.releaseCall(country, digits);
        refused = "the phone has no call that can be released";
        break;
    case Cellular::MsgAction::Sms:
    {
        QString bad;
        const modemnmt::SmsDeliver message = deliverMessage(n.smsCodepage, n.config.smscNumber, msg.getText(), bad);
        if (!bad.isEmpty())
        {
            log(n.id, what + QString(": refused: '%1' has no code in the SMS codepage of the network").arg(bad));
            return;
        }
        std::vector<uint8_t> coded;
        if (!modemnmt::smsBuildDeliver(message, 0, coded))
        {
            log(n.id, what + ": refused: the text cannot be coded (more than 160 characters)");
            return;
        }
        // the queue tries it until the phone takes it or its time is over
        queueSms(n, number, message, what);
        return;
    }
    case Cellular::MsgAction::Hold:
    {
        QString bad;
        const modemnmt::SmsDeliver message = deliverMessage(n.smsCodepage, n.config.smscNumber, msg.getText(), bad);
        std::vector<uint8_t> rp;

        if (!bad.isEmpty())
        {
            log(n.id, what + QString(": refused: '%1' has no code in the SMS codepage of the network").arg(bad));
            return;
        }
        if (!modemnmt::smsBuildDeliver(message, 0, rp))
        {
            log(n.id, what + ": refused: the text cannot be coded");
            return;
        }
        std::deque<modemnmt::SmsDeliver>& queue = m_held[number];
        queue.push_back(message);
        log(n.id, QString("%1: the centre keeps it until the phone fetches it (%2 waiting)").arg(what).arg(queue.size()));
        return;
    }
    case Cellular::MsgAction::Mwi:
    {
        // for a phone in a call: when they go out (text incall, clearing; empty: both)
        const QString when = msg.getText().trimmed().toLower();
        modemnmt::MwiWhen mwiWhen = modemnmt::MwiWhen::InCallAndClearing;

        if (when == "incall") {
            mwiWhen = modemnmt::MwiWhen::InCall;
        } else if (when == "clearing") {
            mwiWhen = modemnmt::MwiWhen::Clearing;
        } else if (!when.isEmpty())
        {
            log(n.id, what + ": refused: when is incall, clearing or empty (both)");
            return;
        }
        const int flags = msg.getValue();

        if (flags <= 0 || flags > modemnmt::MwiAll)
        {
            log(n.id, what + ": refused: " + (flags == 0 ? "the network cannot switch an indicator off"
                : "the indicators are 1 (SMS) to 31"));
            return;
        }
        if (!when.isEmpty()) {
            log(n.id, QString("%1: %2").arg(what).arg(mwiWhen == modemnmt::MwiWhen::InCall
                ? "in the conversation only, not at the clearing" : "at the clearing only (in a call)"));
        }
        // what the protocol cannot send in the phone's state now waits until it can
        auto pending = n.pendingMwi.find(number);
        if (pending == n.pendingMwi.end() && system.sendMwi(country, digits, static_cast<uint8_t>(flags), mwiWhen))
        {
            log(n.id, what + ": started");
            return;
        }
        Network::PendingMwi& p = n.pendingMwi[number];
        if (!p.since.isValid()) {
            p.since = QDateTime::currentDateTime();
        }
        p.flags |= static_cast<uint8_t>(flags);
        p.when = mwiWhen;
        log(n.id, QString("%1: postponed: the phone is busy (%2), it goes out when the phone is free")
            .arg(what).arg(mwiWhen == modemnmt::MwiWhen::InCall ? "not in a conversation now"
                : "in another procedure, or the calling channels have no room"));
        return;
    }
    case Cellular::MsgAction::Power:
        ok = system.changePower(country, digits, msg.getValue());
        refused = "the phone has no connected call, or it has that level already";
        break;
    case Cellular::MsgAction::Move:
        ok = system.moveCall(country, digits, msg.getValue());
        refused = "the phone has no connected call on one channel, a switch is going on, or there is no such free traffic channel";
        break;
    case Cellular::MsgAction::Forget:
        return;         // the book is the feature's: it does it
    case Cellular::MsgAction::Listen:
        listen(n.id, msg.getNumber(), msg.getValue());
        return;
    case Cellular::MsgAction::Audit:            // AMPS only: refused above
    case Cellular::MsgAction::DisableDtmf:
    case Cellular::MsgAction::FlashInfo:
    case Cellular::MsgAction::ConsoleDial:      // the console's: consoleAction()
    case Cellular::MsgAction::ConsoleAnswer:
    case Cellular::MsgAction::ConsoleHangUp:
    case Cellular::MsgAction::ConsoleDigit:
    case Cellular::MsgAction::ConsoleFlash:
    case Cellular::MsgAction::ConsoleSms:
        return;
    }
    log(n.id, what + (ok ? ": started" : ": refused: " + refused));
}

// The tester on an AMPS network: the phone by its 10 digits; the call and its release as NMT's, the
// orders of AMPS, an order the phone is busy for waits until it can go
void CellularWorker::ampsAction(Network& n, const Cellular::MsgAction& msg, const QString& what)
{
    modemamps::AmpsSystem& system = *n.ampsStation->system();
    const std::string number = msg.getNumber().toStdString();

    if (number.size() != 10 || number.find_first_not_of("0123456789") != std::string::npos)
    {
        log(n.id, what + ": the number is the 10 digits of the phone, e.g. 2162177526");
        return;
    }

    switch (msg.getAction())
    {
    case Cellular::MsgAction::Call:
    {
        modemcellular::Cause cause = modemcellular::Cause::Normal;
        std::unique_ptr<modemcellular::AudioEndpoint> endpoint = testFarEnd(n);
        bool registered = false;
        system.forEachRegistered([&registered, &number, &system](const modemamps::AmpsSubscriber& s) {
            registered = registered || s.number(system.config().variant) == number;
        });
        const bool ok = n.caller->call(number, "", n.ampsBridge->legOf(number), std::move(endpoint), &cause);
        if (ok) {
            n.callInfo[number] = {QString("call from the tester (%1)").arg(n.music ? "music" : "echo"), QDateTime::currentMSecsSinceEpoch()};
        }
        log(n.id, ok
            ? QString("%1: paging the phone (%2), the far end is %3").arg(what).arg(registered ? "registered" : "not registered")
                .arg(n.music ? "music" : "echo")
            : QString("%1: refused (%2)").arg(what).arg(modemcellular::TestCaller::causeName(cause)));
        return;
    }
    case Cellular::MsgAction::HangUp:
        n.caller->hangUp();
        log(n.id, what + ": hung up");
        return;
    case Cellular::MsgAction::Release:
        if (n.caller->state() != modemcellular::TestCaller::State::Idle && n.caller->number() == number)
        {
            n.caller->hangUp();
            log(n.id, what + ": the test call hung up");
            return;
        }
        log(n.id, what + (system.releaseCall(number) ? ": started" : ": refused: the phone has no call that can be released"));
        return;
    case Cellular::MsgAction::Power:
    case Cellular::MsgAction::Audit:
    case Cellular::MsgAction::DisableDtmf:
    case Cellular::MsgAction::Mwi:
    case Cellular::MsgAction::FlashInfo:    // a text to the display of the phone in its call
    {
        Network::PendingAmpsOrder order;
        order.number = number;
        order.action = msg.getAction();
        order.value = msg.getValue();
        order.text = msg.getText().toStdString();
        order.what = what;
        const modemamps::AmpsSystem::OrderResult result = ampsOrder(n, order);
        switch (result)
        {
        case modemamps::AmpsSystem::OrderResult::Sent:
            log(n.id, what + ": started");
            return;
        case modemamps::AmpsSystem::OrderResult::NoCall:
            log(n.id, what + (order.action == Cellular::MsgAction::FlashInfo
                ? ": refused: AMPS shows a text only to a phone that rings or talks (flash with info)"
                : order.action == Cellular::MsgAction::DisableDtmf ? ": refused: the phone takes it only in a conversation"
                : ": refused: the phone has no call on a voice channel"));
            return;
        case modemamps::AmpsSystem::OrderResult::Invalid:
            log(n.id, what + (order.action == Cellular::MsgAction::Power ? ": refused: the level is 0 to 7"
                : order.action == Cellular::MsgAction::FlashInfo ? ": refused: the text is 1 to 33 ASCII characters"
                : ": refused: the count is 0 (clears) to 31"));
            return;
        case modemamps::AmpsSystem::OrderResult::Busy:
            n.pendingAmps.push_back(order);
            log(n.id, what + ": postponed: the phone is in another procedure (paging, assignment, an order not sent yet,"
                " an alert not confirmed for a text), it goes out when the phone can take it");
            return;
        }
        return;
    }
    case Cellular::MsgAction::Listen:
        listen(n.id, msg.getNumber(), msg.getValue());
        return;
    case Cellular::MsgAction::Forget:
        return;         // the book is the feature's: it does it
    case Cellular::MsgAction::Sms:
    case Cellular::MsgAction::Hold:
        log(n.id, what + ": refused: AMPS has no short messages (flashinfo shows a text on the phone in its call)");
        return;
    case Cellular::MsgAction::Move:
    {
        // the handoff (value: the voice channel, 0 any free one)
        const modemamps::AmpsSystem::OrderResult result = system.handoff(number, msg.getValue());
        log(n.id, what + (result == modemamps::AmpsSystem::OrderResult::Sent ? ": started (handoff)"
            : result == modemamps::AmpsSystem::OrderResult::NoCall ? ": refused: the phone is not in a conversation"
            : ": refused: no such free voice channel of the network"));
        return;
    }
    case Cellular::MsgAction::ConsoleDial:      // the console's: consoleAction()
    case Cellular::MsgAction::ConsoleAnswer:
    case Cellular::MsgAction::ConsoleHangUp:
    case Cellular::MsgAction::ConsoleDigit:
    case Cellular::MsgAction::ConsoleFlash:
    case Cellular::MsgAction::ConsoleSms:
        return;
    }
}

modemamps::AmpsSystem::OrderResult CellularWorker::ampsOrder(Network& n, const Network::PendingAmpsOrder& order)
{
    modemamps::AmpsSystem& system = *n.ampsStation->system();

    switch (order.action)
    {
    case Cellular::MsgAction::Power:
        return system.changePower(order.number, order.value);
    case Cellular::MsgAction::Mwi:
        return system.messageWaiting(order.number, order.value);
    case Cellular::MsgAction::FlashInfo:
        return system.flashWithInfo(order.number, order.text);
    case Cellular::MsgAction::DisableDtmf:
        return system.disableDtmf(order.number);
    default:
        return system.audit(order.number);
    }
}

// The orders that waited for the phone: each goes when the phone is free, in their order; one that
// cannot go any more (the phone in a call ended) is dropped with a line
void CellularWorker::sendPostponedAmps(Network& n)
{
    if (!n.ampsStation || !n.ampsStation->system()) {
        return;
    }
    for (auto it = n.pendingAmps.begin(); it != n.pendingAmps.end();)
    {
        const modemamps::AmpsSystem::OrderResult result = ampsOrder(n, *it);
        if (result == modemamps::AmpsSystem::OrderResult::Busy)
        {
            ++it;
            continue;
        }
        log(n.id, it->what + (result == modemamps::AmpsSystem::OrderResult::Sent ? ": the postponed order went out"
            : ": the postponed order was dropped (the phone has no conversation any more)"));
        it = n.pendingAmps.erase(it);
    }
    // why a call failed goes with the call: at once when the phone has no call any more (it is noted
    // in the call only, so a call right after starts without it)
    if (n.callInfo.empty()) {
        return;
    }
    const modemamps::AmpsSystem& system = *n.ampsStation->system();
    const std::vector<modemamps::AmpsSystem::TransactionInfo> transactions = system.transactions();
    for (auto it = n.callInfo.begin(); it != n.callInfo.end();)
    {
        const bool inCall = std::any_of(transactions.begin(), transactions.end(), [&](const modemamps::AmpsSystem::TransactionInfo& t) {
            return t.subscriber.number(system.config().variant) == it->first;
        });
        if (!inCall) {
            it = n.callInfo.erase(it);
        } else {
            ++it;
        }
    }
}

std::unique_ptr<modemcellular::AudioEndpoint> CellularWorker::testFarEnd(const Network& n)
{
    if (n.farEnd) {
        return n.farEnd();
    }
    if (n.music) {
        return std::make_unique<modemcellular::MusicEndpoint>();
    }
    return std::make_unique<modemcellular::EchoEndpoint>(1.0);
}

void CellularWorker::setRouting(Network& n)
{
    const int id = n.id;
    n.cellular->setConsoleNumber(m_console.m_number.toStdString());
    n.cellular->setCallWaiting(n.callWaiting);
    n.cellular->setRouteListener([this, id](const std::string& trace) {
        log(id, QString::fromStdString(trace), Cellular::MsgReportLog::Call);
    });
    // a call that failed at the far end (busy, unknown, no channel): the line has both numbers (the
    // Call section follows either), the phone's record the cause; the console says it itself
    n.cellular->setFailureListener([this, &n](const std::string& caller, const std::string& dialled, modemcellular::Cause cause) {
        if (caller == m_console.m_number.toStdString()) {
            return;
        }
        const QString why = QString::fromLatin1(modemcellular::Dialplan::causeText(cause));
        log(n.id, QString("%1 -> %2: the call failed: %3, %4 tone until the caller hangs up").arg(QString::fromStdString(caller))
            .arg(QString::fromStdString(dialled)).arg(why).arg(cause == modemcellular::Cause::Busy ? "busy" : "congestion"),
            Cellular::MsgReportLog::Call);
        const auto info = n.callInfo.find(caller);
        if (info != n.callInfo.end()) {
            info->second.text += ": " + why;
        } else {
            n.callInfo[caller] = {QString("call to %1: %2").arg(QString::fromStdString(dialled)).arg(why), QDateTime::currentMSecsSinceEpoch()};
        }
    });
}

void CellularWorker::setDialplan(Network& n, const QList<CellularDialRule>& rules, int callLimitS)
{
    const int id = n.id;
    std::vector<modemcellular::DialRule> plan;
    std::vector<std::shared_ptr<CellularMusicInput>> inputs;
    modemcellular::CallRouter::EndpointFactory lastFarEnd;
    bool lastMusic = false;

    n.dialplan = rules;
    n.callLimitS = callLimitS;
    n.cellular->setCallLimit(callLimitS);

    for (const CellularDialRule& r : rules)
    {
        modemcellular::DialRule rule;
        static const modemcellular::DialRule::Match matches[] = {modemcellular::DialRule::Match::Exact,
            modemcellular::DialRule::Match::Prefix, modemcellular::DialRule::Match::Any, modemcellular::DialRule::Match::Console,
            modemcellular::DialRule::Match::Phone, modemcellular::DialRule::Match::SmsCentre};
        static const modemcellular::Cause causes[] = {modemcellular::Cause::InvalidNumber, modemcellular::Cause::Busy,
            modemcellular::Cause::NoChannel, modemcellular::Cause::OutOfOrder};
        rule.match = matches[std::max(0, std::min(5, r.m_match))];
        rule.pattern = r.m_pattern.toStdString();
        rule.minLength = r.m_minLength;
        rule.maxLength = r.m_maxLength;
        rule.dialStrip = r.m_dialStrip;
        rule.dialAdd = r.m_dialAdd.toStdString();
        rule.callerStrip = r.m_callerStrip;
        rule.callerAdd = r.m_callerAdd.toStdString();
        rule.callerSet = r.m_callerSet.toStdString();
        rule.cause = causes[std::max(0, std::min(3, r.m_cause))];
        const CellularFarEnd& farEnd = r.m_farEnd;

        switch (r.m_target)
        {
        case CellularDialRule::TargetPhone: rule.target = modemcellular::DialRule::Target::Phone; break;
        case CellularDialRule::TargetConsole: rule.target = modemcellular::DialRule::Target::Console; break;
        case CellularDialRule::TargetSmsCentre: rule.target = modemcellular::DialRule::Target::SmsCentre; break;
        case CellularDialRule::TargetSip: rule.target = modemcellular::DialRule::Target::Sip; break;
        case CellularDialRule::TargetEcho:
        {
            const double delay = std::max(0.2, std::min(3.0, farEnd.m_echoDelayMs / 1000.0));
            const double level = std::min(0, farEnd.m_echoLevelDb);
            const bool announce = farEnd.m_echoAnnounce;
            rule.target = modemcellular::DialRule::Target::Endpoint;
            rule.endpoint = [delay, level, announce]() {
                return std::unique_ptr<modemcellular::AudioEndpoint>(new modemcellular::EchoEndpoint(delay, level, announce));
            };
            rule.name = QString("echo, %1 s, %2 dB%3").arg(delay, 0, 'f', 1).arg(level, 0, 'f', 0)
                .arg(announce ? ", a tone when it answers" : "").toStdString();
            lastFarEnd = rule.endpoint;
            lastMusic = false;
            break;
        }
        case CellularDialRule::TargetMusic:
        {
            modemcellular::MusicOptions options;
            options.levelDb = std::min(0, farEnd.m_musicLevelDb);
            options.loop = farEnd.m_musicLoop;
            QString what = "the built-in melody";
            if (farEnd.m_musicSource == CellularFarEnd::MusicFile)
            {
                QString error;
                options.clip = CellularFarEndAudio::loadClip(farEnd.m_musicFile, error);
                if (options.clip) {
                    what = QString("%1 (%2 s)").arg(farEnd.m_musicFile).arg(options.clip->size() / 8000.0, 0, 'f', 1);
                } else {
                    log(id, "warning: music: " + error + "; the built-in melody plays", Cellular::MsgReportLog::Warning);
                }
            }
            std::shared_ptr<CellularMusicInput> input;
            if (farEnd.m_musicSource == CellularFarEnd::MusicInput)
            {
                input = std::make_shared<CellularMusicInput>(farEnd.m_musicInput);
                inputs.push_back(input);
                what = QString("the audio input %1 (%2 Hz)").arg(farEnd.m_musicInput.isEmpty() ? "by default" : farEnd.m_musicInput)
                    .arg(input->rate());
            }
            rule.target = modemcellular::DialRule::Target::Endpoint;
            rule.endpoint = [options, input]() {
                modemcellular::MusicOptions o = options;
                if (input)
                {
                    // each call its own reader of the input (calls at once hear the same audio, the
                    // input is read once); the reader goes with the call's endpoint
                    std::shared_ptr<int> reader(new int(input->addReader()), [input](int *id) {
                        input->removeReader(*id);
                        delete id;
                    });
                    o.input = [input, reader](float* samples, int count) { input->fill(*reader, samples, count); };
                }
                return std::unique_ptr<modemcellular::AudioEndpoint>(new modemcellular::MusicEndpoint(o));
            };
            rule.name = QString("music, %1, %2 dB, %3").arg(what).arg(options.levelDb, 0, 'f', 0)
                .arg(options.loop || input ? "looped" : "once").toStdString();
            lastFarEnd = rule.endpoint;
            lastMusic = true;
            break;
        }
        default:
            rule.target = modemcellular::DialRule::Target::Refuse;
            break;
        }
        plan.push_back(rule);
    }

    // an input of the rules of before that a call still plays goes on being drained until the call ends
    for (const std::shared_ptr<CellularMusicInput>& input : n.musicInputs)
    {
        if (input.use_count() > 1) {
            n.retiredInputs.push_back(input);
        }
    }
    n.musicInputs = std::move(inputs);
    n.farEnd = lastFarEnd;
    n.music = lastMusic;

    for (size_t i = 0; i < plan.size(); i++) {
        log(id, QString("dialplan rule %1: %2, to %3").arg(i + 1).arg(QString::fromStdString(plan[i].matchText()))
            .arg(QString::fromStdString(plan[i].targetText())), Cellular::MsgReportLog::Network);
    }
    if (plan.empty()) {
        log(id, "dialplan: no rules, every call is refused", Cellular::MsgReportLog::Warning);
    }
    if (callLimitS > 0) {
        log(id, QString("every call ends after %1 s").arg(callLimitS), Cellular::MsgReportLog::Network);
    }
    n.cellular->setDialplan(std::move(plan));
}

// Listening in to one call at a time, on the console's speaker (its output device).
void CellularWorker::listen(int network, const QString& number, int mode)
{
    static const char * const names[] = {"off", "both sides (the phone left, the far end right)",
        "the phone only", "the far end only"};
    using M = modemcellular::CallListener::Mode;
    const M modes[] = {M::Off, M::Both, M::FromPhone, M::ToPhone};
    mode = std::max(0, std::min(3, mode));
    AudioDeviceManager *audio = DSPEngine::instance()->getAudioDeviceManager();

    if (modes[mode] == M::Off)
    {
        if (m_listener) {
            m_listener->setMode(M::Off);
        }
        m_listenWriter.discard();
        speakerSink(m_audioFifo, m_audioSink, false);
        if (!m_listenNumber.isEmpty()) {
            log(m_listenNetwork, QString("listening to %1: off").arg(m_listenNumber), Cellular::MsgReportLog::Call);
        }
        m_listenNumber.clear();
        m_listenNetwork = 0;
        return;
    }
    const int device = consoleOutputDevice();
    const int rate = audio->getOutputSampleRate(device);
    if (!m_listener || m_listener->mode() == M::Off) {
        m_listener = std::make_unique<modemcellular::CallListener>(rate > 0 ? rate : 48000);
    }
    if (!m_audioSink)
    {
        m_listenWriter.setSampleRate(rate > 0 ? rate : 48000);     // the FIFO resized only when the rate changed
        speakerSink(m_audioFifo, m_audioSink, true, device);
    }
    // another call: the speaker moves there
    if (network != m_listenNetwork || number != m_listenNumber) {
        m_listener->reset();
    }
    m_listener->setMode(modes[mode]);
    m_listenNetwork = network;
    m_listenNumber = number;
    log(network, QString("listening to %1: %2").arg(number).arg(names[mode]), Cellular::MsgReportLog::Call);
}

// A speaker's FIFO with an output device: the one place that adds and removes it. Allowed while
// the device runs; a FIFO moves to another device by off, then on there.
void CellularWorker::speakerSink(AudioFifo& fifo, bool& registered, bool on, int device)
{
    AudioDeviceManager *audio = DSPEngine::instance()->getAudioDeviceManager();

    if (registered)
    {
        audio->removeAudioSink(&fifo);
        registered = false;
    }
    if (on)
    {
        audio->addAudioSink(&fifo, &m_inputMessageQueue, device);
        registered = true;
    }
}

// An output device reports its rate (it may differ from the one asked). The report names no
// device and may be from another one: each speaker takes the rate stored for its own device, and
// only a real change is applied.
void CellularWorker::applyOutputRates()
{
    AudioDeviceManager *audio = DSPEngine::instance()->getAudioDeviceManager();

    if (m_listener && m_audioSink)
    {
        const int rate = audio->getOutputSampleRate(consoleOutputDevice());
        if (rate > 0 && rate != m_listenWriter.getSampleRate())
        {
            m_listenWriter.discard();
            m_listener->setOutputRate(rate);
            m_listenWriter.setSampleRate(rate);
        }
    }
    if (m_consoleSpeaker && m_consoleSink)
    {
        const int rate = audio->getOutputSampleRate(consoleOutputDevice());
        if (rate > 0 && rate != m_consoleWriter.getSampleRate())
        {
            m_consoleWriter.discard();
            m_consoleSpeaker->setOutputRate(rate);
            m_consoleWriter.setSampleRate(rate);
        }
    }
}

// ---- the console ----

int CellularWorker::consoleOutputDevice() const
{
    return m_console.m_speaker.isEmpty() ? -1
        : DSPEngine::instance()->getAudioDeviceManager()->getOutputDeviceIndex(m_console.m_speaker);
}

void CellularWorker::setConsole(const CellularConsole& console)
{
    const bool renumbered = console.m_number != m_console.m_number;
    const bool newMic = console.m_microphone != m_console.m_microphone || !m_microphone;
    const bool newSpeaker = console.m_speaker != m_console.m_speaker || !m_consoleSpeaker;
    m_console = console;
    AudioDeviceManager *audio = DSPEngine::instance()->getAudioDeviceManager();

    if (newMic)
    {
        m_microphone = std::make_unique<CellularMusicInput>(m_console.m_microphone);
        // an input that is the monitor of an output (PipeWire/PulseAudio "....monitor") records what
        // the speaker plays: the phone hears itself. A warning only: the operator decides.
        const QString input = m_console.m_microphone.isEmpty() || m_console.m_microphone == AudioDeviceManager::m_defaultDeviceName
            ? AudioDeviceInfo::defaultInputDevice().deviceName() : m_console.m_microphone;
        if (input.contains("monitor", Qt::CaseInsensitive)) {
            log(0, QString("warning: the microphone %1 of the console is the monitor of an audio output: the phone hears "
                "itself as an echo (mute the microphone or choose a real input)").arg(input));
        }
    }
    m_micGain = static_cast<float>(std::pow(10.0, std::max(-20, std::min(20, m_console.m_micGainDb)) / 20.0));
    if (newSpeaker)
    {
        speakerSink(m_consoleFifo, m_consoleSink, false);
        const int device = consoleOutputDevice();
        const int rate = audio->getOutputSampleRate(device);
        m_consoleSpeaker = std::make_unique<modemcellular::CallListener>(rate > 0 ? rate : 48000);
        m_consoleSpeaker->setMode(modemcellular::CallListener::Mode::FromPhone);
        m_consoleWriter.discard();
        m_consoleWriter.setSampleRate(rate > 0 ? rate : 48000);
        speakerSink(m_consoleFifo, m_consoleSink, true, device);
        // listening in moves with the speaker
        if (m_audioSink && m_listener)
        {
            m_listenWriter.discard();
            m_listener->setOutputRate(rate > 0 ? rate : 48000);
            m_listenWriter.setSampleRate(rate > 0 ? rate : 48000);
            speakerSink(m_audioFifo, m_audioSink, true, device);
        }
    }
    m_consoleSpeaker->setVolumeDb(m_console.m_volumeDb);
    for (const std::unique_ptr<Network>& n : m_networks)
    {
        if (!n->console) {
            continue;
        }
        if (renumbered) {
            makeConsole(*n);
        } else {
            n->console->setAutoAnswer(m_console.m_autoAnswer);
        }
    }
}

// The SIP connection: off, or (started again on a change) with the networks on the air on it.
void CellularWorker::setSip(const CellularSip& sip)
{
    const bool changed = sip != m_sip;
    m_sip = sip;
#ifdef CELLULAR_SIP
    if (!m_sip.m_enabled)
    {
        if (m_sipGateway)
        {
            retireSip();
            log(0, "SIP: off", Cellular::MsgReportLog::Network);
        }
        m_sipStartError.clear();
        m_sipTimer->stop();
        pollSip();
        return;
    }
    if (m_sipGateway && !changed) {
        return;
    }
    retireSip();
    modemcellular::SipSettings s;
    s.mode = m_sip.m_mode == CellularSip::ModeAccount ? modemcellular::SipSettings::Mode::Account : modemcellular::SipSettings::Mode::Trunk;
    s.server = m_sip.m_server.trimmed().toStdString();
    s.user = m_sip.m_user.trimmed().toStdString();
    s.authUser = m_sip.m_authUser.trimmed().toStdString();
    s.password = m_sip.m_password.toStdString();
    s.displayName = m_sip.m_displayName.toStdString();
    s.registerTrunk = m_sip.m_registerTrunk;
    s.registerSeconds = m_sip.m_registerSeconds;
    s.keepAliveSeconds = m_sip.m_keepAliveSeconds;
    s.localAddress = m_sip.m_localAddress.trimmed().toStdString();
    s.localPort = m_sip.m_localPort;
    // the stack takes a port pair from the range: at least two ports, the first even
    s.rtpPortMin = m_sip.m_rtpPortMin & ~1;
    s.rtpPortMax = std::max(s.rtpPortMin + 2, m_sip.m_rtpPortMax);
    for (const QString& a : m_sip.m_allowed.split(QRegularExpression("[\\s,;]+"), Qt::SkipEmptyParts)) {
        s.allowed.push_back(a.toStdString());
    }
    s.numberFromTo = m_sip.m_numberFromTo;
    s.incomingNumber = m_sip.m_incomingNumber.trimmed().toStdString();
    s.incomingNetwork = m_sip.m_incomingNetwork;
    s.codecs.clear();
    for (const QString& c : m_sip.m_codecs.split(QRegularExpression("[\\s,;]+"), Qt::SkipEmptyParts))
    {
        modemcellular::sipaudio::Codec codec;
        if (modemcellular::sipaudio::codecFromName(c.toStdString(), codec)
            && std::find(s.codecs.begin(), s.codecs.end(), codec) == s.codecs.end()) {
            s.codecs.push_back(codec);
        }
    }
    if (s.codecs.empty()) {
        s.codecs = modemcellular::SipSettings().codecs;
    }
    m_sipGateway = std::make_unique<modemcellular::SipGateway>();
    // from the SIP thread: the log takes lines from any thread
    m_sipGateway->setEventHandler([this](int network, const std::string& text) {
        log(network, QString::fromStdString(text), Cellular::MsgReportLog::Network);
    });
    // in the pump of a network: the worker's thread
    m_sipGateway->setMessageHandler([this](const std::string& from, const std::string& to, const std::string& text, std::string& reason) {
        return sipMessage(from, to, text, reason);
    });
    m_sipGateway->setVoiceMailHandler([this](const std::string& number, bool waiting, int newMessages) {
        sipVoiceMail(number, waiting, newMessages);
    });
    std::string error;
    // whether a connection before was still ending as this one starts (it may hold the port)
    reapSip();
    const bool retiring = !m_sipRetiring.empty();
    if (!m_sipGateway->start(s, error))
    {
        m_sipGateway.reset();
        // the connection before may have held the port while it ended: once more a little later
        if (retiring && !m_sipRetried)
        {
            m_sipRetried = true;
            QTimer::singleShot(700, this, [this]() { setSip(m_sip); });
            return;
        }
        log(0, QString("warning: SIP does not start: %1").arg(QString::fromStdString(error)), Cellular::MsgReportLog::Warning);
        m_sipRetried = false;
        m_sipStartError = QString::fromStdString(error);
        m_sipTimer->stop();
        pollSip();
        return;
    }
    m_sipRetried = false;
    m_sipStartError.clear();
    m_sipTimer->start();
    pollSip();
    for (std::unique_ptr<Network>& n : m_networks) {
        attachSip(*n);
    }
#else
    if (m_sip.m_enabled && changed) {
        log(0, "warning: this build has no SIP (libre was not found)", Cellular::MsgReportLog::Warning);
    }
#endif
}

// The connection goes: the networks forget it at once (their SIP calls end there), and it ends
// its calls and unregisters in a thread of its own (up to 2 s), not in this one, which feeds
// the transmitters.
void CellularWorker::retireSip()
{
#ifdef CELLULAR_SIP
    if (!m_sipGateway) {
        return;
    }
    for (std::unique_ptr<Network>& n : m_networks) {
        m_sipGateway->removeNetwork(n->id);
    }
    reapSip();
    std::shared_ptr<modemcellular::SipGateway> retiring(m_sipGateway.release());
    std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
    m_sipRetiring.push_back({std::thread([retiring, done]() mutable {
        retiring.reset();
        done->store(true);
    }), done});
#endif
}

#ifdef CELLULAR_SIP
void CellularWorker::reapSip()
{
    for (auto it = m_sipRetiring.begin(); it != m_sipRetiring.end();)
    {
        if (it->done->load())
        {
            it->thread.join();
            it = m_sipRetiring.erase(it);
        }
        else
        {
            ++it;
        }
    }
}
#endif

void CellularWorker::attachSip(Network& n)
{
#ifdef CELLULAR_SIP
    if (m_sipGateway && n.cellular && n.caller) {
        m_sipGateway->addNetwork(n.id, *n.cellular);
    }
#else
    (void) n;
#endif
}

// The console's number on the network: a leg of its router.
void CellularWorker::makeConsole(Network& n)
{
    n.console.reset();
    if (!n.cellular) {
        return;
    }
    // a flash sent in a call reaches the network: it is logged, nothing more
    const int id = n.id;
    n.cellular->setFlashListener([this, id](modemcellular::CallRef callref, const std::string& from) {
        log(id, QString("flash from %1 in call %2").arg(QString::fromStdString(from)).arg(callref), Cellular::MsgReportLog::Event);
    });
    n.cellular->setConsoleNumber(m_console.m_number.toStdString());     // the dialplan's "console's number"
    if (m_console.m_number.isEmpty()) {
        return;
    }
    n.console = std::make_unique<modemcellular::ConsoleLeg>(*n.cellular, m_console.m_number.toStdString());
    n.console->setAutoAnswer(m_console.m_autoAnswer);
    Network *network = &n;
    n.console->setEventHandler([this, network](const std::string& text) { consoleEvent(*network, text); });
    n.console->setMicrophone([this](float* samples, int count) {
        if (m_microphone)
        {
            m_microphone->fill(samples, count);
            const float gain = m_console.m_micMute ? 0.0f : m_micGain;
            for (int i = 0; i < count; i++) {
                samples[i] *= gain;
            }
        }
    });
    n.console->setSpeaker([this](const float* samples, int count) {
        if (m_consoleSpeaker)
        {
            m_consoleSpeaker->fromPhone(samples, count);
            // the speaker's other side stays silent (mono of the far end)
            static const std::vector<float> silence(1024, 0.0f);
            m_consoleSpeaker->toPhone(silence.data(), std::min(count, 1024));
        }
    });
}

CellularWorker::Network *CellularWorker::consoleBusy()
{
    for (const std::unique_ptr<Network>& n : m_networks)
    {
        if (n->console && n->console->state() != modemcellular::ConsoleLeg::State::Idle) {
            return n.get();
        }
    }
    return nullptr;
}

// The network of a console call: given, the one the number was heard on, the first on the air whose
// phones have numbers like it (NMT 7 digits, AMPS 10), else the first on the air (its dialplan
// decides where the number goes).
CellularWorker::Network *CellularWorker::consoleNetwork(int network, const QString& number)
{
    Network *first = nullptr;
    Network *fits = nullptr;
    const bool digits = !number.isEmpty() && std::all_of(number.begin(), number.end(), [](QChar c) { return c.isDigit(); });

    for (const std::unique_ptr<Network>& n : m_networks)
    {
        if (!running(*n) || !n->console) {
            continue;
        }
        if (n->id == network) {
            return n.get();
        }
        if (network == 0 && n->phones.count(number.toStdString()) > 0) {
            return n.get();
        }
        if (!fits && digits && number.size() == (n->ampsBridge ? 10 : 7)) {
            fits = n.get();
        }
        if (!first) {
            first = n.get();
        }
    }
    return network != 0 ? nullptr : fits ? fits : first;
}

void CellularWorker::consoleEvent(Network& n, const std::string& text)
{
    // one call at a time over all networks: a call that rings while the console is busy on another
    if (text.find(": ringing") != std::string::npos && text.rfind("call from", 0) == 0)
    {
        for (const std::unique_ptr<Network>& other : m_networks)
        {
            if (other.get() != &n && other->console && other->console->state() != modemcellular::ConsoleLeg::State::Idle)
            {
                log(n.id, "console: " + QString::fromStdString(text) + ", refused: the console is in a call on " + other->name,
                    Cellular::MsgReportLog::Call);
                n.console->hangUp();
                return;
            }
        }
    }
    log(n.id, "console: " + QString::fromStdString(text), Cellular::MsgReportLog::Call);
    m_consoleState = -1;        // report now
}

void CellularWorker::consoleAction(const Cellular::MsgAction& msg)
{
    const QString what = QString("console %1 %2").arg(Cellular::MsgAction::name(msg.getAction())).arg(msg.getNumber());
    Network *busy = consoleBusy();

    switch (msg.getAction())
    {
    case Cellular::MsgAction::ConsoleDial:
    {
        if (busy)
        {
            log(busy->id, what + ": the console is in a call");
            return;
        }
        Network *n = consoleNetwork(msg.getNetwork(), msg.getNumber());
        if (!n)
        {
            log(0, what + ": no network on the air");
            return;
        }
        modemcellular::Cause cause = modemcellular::Cause::Normal;
        // the network's dialplan decides where the number goes, as for a phone's call
        const std::string dialled = msg.getNumber().toStdString();
        if (!n->console->dial(dialled, nullptr, &cause)) {
            log(n->id, what + QString(": refused (%1)").arg(modemcellular::TestCaller::causeName(cause)));
        }
        m_consoleKeys.clear();
        return;
    }
    case Cellular::MsgAction::ConsoleAnswer:
        if (busy) {
            busy->console->answer();
        }
        m_consoleKeys.clear();
        return;
    case Cellular::MsgAction::ConsoleHangUp:
        if (busy) {
            busy->console->hangUp();
        }
        return;
    case Cellular::MsgAction::ConsoleDigit:
        if (busy && !msg.getText().isEmpty()) {
            busy->console->digit(msg.getText().at(0).toLatin1());
        }
        return;
    case Cellular::MsgAction::ConsoleFlash:
        if (!busy || !busy->console->flash()) {
            log(busy ? busy->id : 0, what + ": refused: the console has no call that is connected");
        }
        return;
    case Cellular::MsgAction::ConsoleSms:
    {
        const std::string number = msg.getNumber().toStdString();
        Network *n = consoleNetwork(msg.getNetwork(), msg.getNumber());
        if (!n || !n->station || number.size() != 7)
        {
            log(n ? n->id : 0, what + ": the number is the country digit and six digits, on a network on the air");
            return;
        }
        QString bad;
        const modemnmt::SmsDeliver message = deliverMessage(n->smsCodepage, m_console.m_number.toStdString(), msg.getText(), bad);
        if (!bad.isEmpty())
        {
            log(n->id, QString("console SMS to %1: refused: '%2' has no code in the SMS codepage of the network")
                .arg(msg.getNumber()).arg(bad), Cellular::MsgReportLog::Sms);
            return;
        }
        std::vector<uint8_t> coded;
        if (!modemnmt::smsBuildDeliver(message, 0, coded))
        {
            log(n->id, QString("console SMS to %1: refused: the text cannot be coded (more than 160 characters)").arg(msg.getNumber()),
                Cellular::MsgReportLog::Sms);
            return;
        }
        queueSms(*n, number, message, QString("console SMS to %1 from %2 (\"%3\")").arg(msg.getNumber()).arg(m_console.m_number).arg(msg.getText()));
        return;
    }
    default:
        return;
    }
}

// A short message by SIP for a number: to the phone of the first NMT network whose dialplan takes
// the number as a phone, from the caller as the rule gives it, in the network's SMS codepage. A
// character the codepage has not, more than 160 characters, a sender without digits: refused (488);
// no such phone 404; a phone that cannot take it now (busy, no room on the calling channels) 486,
// as the tester's own message (one attempt).
int CellularWorker::sipMessage(const std::string& from, const std::string& to, const std::string& text, std::string& reason)
{
    const QString body = QString::fromUtf8(text.data(), static_cast<int>(text.size()));
    for (std::unique_ptr<Network>& np : m_networks)
    {
        Network& n = *np;
        // a network on the air only: one that is off has no system (its dialplan's checks use it)
        if (!n.station || !n.cellular || !running(n)) {
            continue;
        }
        const modemcellular::Dialplan::Result r = n.cellular->route(from, to);
        if (r.rule == 0 || r.target != modemcellular::DialRule::Target::Phone || r.dialled.size() != 7) {
            continue;
        }
        const std::string originator = r.caller.empty() ? from : r.caller;
        const QString what = QString("SMS by SIP from %1 to %2").arg(QString::fromStdString(originator)).arg(QString::fromStdString(r.dialled));
        QString bad;
        const modemnmt::SmsDeliver message = deliverMessage(n.smsCodepage, originator, body, bad);
        if (!bad.isEmpty())
        {
            log(n.id, what + QString(": refused: '%1' has no code in the SMS codepage of the network").arg(bad), Cellular::MsgReportLog::Sms);
            reason = "Not Acceptable Here";
            return 488;
        }
        // what a short message cannot carry: more than 160 characters, a sender without digits (a name)
        std::vector<uint8_t> coded;
        if (!modemnmt::smsBuildDeliver(message, 0, coded))
        {
            const bool tooLong = CellularSmsText::codesOf(message.text).size() > 160;
            log(n.id, what + (tooLong ? ": refused: longer than the 160 characters of a short message"
                : ": refused: the sender has no number a short message can carry"), Cellular::MsgReportLog::Sms);
            reason = "Not Acceptable Here";
            return 488;
        }
        // taken: the queue tries it until the phone takes it or its time is over
        queueSms(n, r.dialled, message, what + " (\"" + body + "\")");
        reason = "Accepted";
        return 202;
    }
    log(0, QString("SMS by SIP from %1 to %2: refused: no network has such a phone").arg(QString::fromStdString(from))
        .arg(QString::fromStdString(to)), Cellular::MsgReportLog::Sms);
    reason = "Not Found";
    return 404;
}

// A notice of waiting voice mail by SIP for a number: to the phone of the first network whose
// dialplan takes the number as a phone, as the tester's indicator action does it (postponed while
// the phone cannot take it): NMT the voice mail indicator (only on: the phone switches it off
// itself, the network cannot), AMPS the message waiting order with the count of new messages
// (0 clears, at most 31).
void CellularWorker::sipVoiceMail(const std::string& number, bool waiting, int newMessages)
{
    for (std::unique_ptr<Network>& np : m_networks)
    {
        Network& n = *np;
        if (!n.cellular || !running(n)) {
            continue;
        }
        const modemcellular::Dialplan::Result r = n.cellular->route(std::string(), number);
        const size_t digits = n.ampsStation ? 10 : 7;
        if (r.rule == 0 || r.target != modemcellular::DialRule::Target::Phone || r.dialled.size() != digits) {
            continue;
        }
        const QString phone = QString::fromStdString(r.dialled);
        if (n.ampsStation || waiting)
        {
            const int value = n.ampsStation ? std::min(31, std::max(0, waiting ? newMessages : 0)) : static_cast<int>(modemnmt::MwiVoice);
            const std::unique_ptr<Cellular::MsgAction> mwi(Cellular::MsgAction::create(n.id, Cellular::MsgAction::Mwi, phone, QString(), value));
            action(*mwi);
        }
        else
        {
            log(n.id, QString("voice mail of %1: no messages waiting (an NMT phone switches its indicator off itself)").arg(phone),
                Cellular::MsgReportLog::Mwi);
        }
        return;
    }
    log(0, QString("voice mail of %1: no network has such a phone").arg(QString::fromStdString(number)), Cellular::MsgReportLog::Mwi);
}

void CellularWorker::reportConsole()
{
    Network *busy = consoleBusy();
    const int state = busy ? static_cast<int>(busy->console->state()) : 0;

    if (state != m_consoleState) {
        m_consoleSince = QDateTime::currentDateTime();
    }
    // when it changes, and once a second during a call (its time)
    if (state == m_consoleState && (state == 0 || ++m_consoleTick % kBlocksPerReport != 0)) {
        return;
    }
    m_consoleState = state;
    if (!m_reports) {
        return;
    }
    Cellular::MsgReportConsole *msg = Cellular::MsgReportConsole::create();
    msg->m_state = static_cast<Cellular::MsgReportConsole::State>(state);
    msg->m_network = busy ? busy->id : 0;
    msg->m_number = m_console.m_number;
    msg->m_peer = busy ? QString::fromStdString(busy->console->peer()) : QString();
    msg->m_since = m_consoleSince;
    msg->m_keys = m_consoleKeys;
    m_reports->push(msg);
}

void CellularWorker::consoleOutput()
{
    if (!m_consoleSpeaker || !m_consoleSink) {
        return;
    }
    m_consoleFrames.clear();
    const size_t frames = m_consoleSpeaker->take(m_consoleFrames);
    if (m_console.m_speakerMute) {
        m_consoleWriter.discard();
    } else if (frames > 0) {
        m_consoleWriter.push(reinterpret_cast<const AudioSample*>(m_consoleFrames.data()), static_cast<unsigned int>(frames));
    }
}

void CellularWorker::listenOutput()
{
    if (!m_listener || m_listener->mode() == modemcellular::CallListener::Mode::Off) {
        return;
    }
    m_listenFrames.clear();
    const size_t frames = m_listener->take(m_listenFrames);
    if (m_console.m_speakerMute) {
        m_listenWriter.discard();
    } else if (frames > 0) {
        m_listenWriter.push(reinterpret_cast<const AudioSample*>(m_listenFrames.data()), static_cast<unsigned int>(frames));
    }
}

// Indicators that waited for the phone: sent as soon as the protocol takes them.
void CellularWorker::sendPostponed(Network& n)
{
    for (auto it = n.pendingMwi.begin(); it != n.pendingMwi.end();)
    {
        const std::string& number = it->first;
        const Network::PendingMwi& p = it->second;

        if (!n.station->system()->sendMwi(number[0], number.substr(1), p.flags, p.when))
        {
            ++it;
            continue;
        }
        log(n.id, QString("mwi %1: started (postponed since %2)").arg(QString::fromStdString(number))
            .arg(p.since.toString("HH:mm:ss")));
        it = n.pendingMwi.erase(it);
    }
}

// A message in flight gets its result within this (page, channel, the relay layer's answer, release)
static constexpr qint64 kSmsResultMax = 120000;

// A short message to an NMT phone: into the network's queue, kept for smsKeepS; out at once if the
// phone can take it now (else when it can: see sendQueuedSms)
void CellularWorker::queueSms(Network& n, const std::string& number, const modemnmt::SmsDeliver& message, const QString& what)
{
    Network::QueuedSms q;
    q.number = number;
    q.message = message;
    q.what = what;
    q.expires = QDateTime::currentMSecsSinceEpoch() + 1000LL * n.smsKeepS;
    n.smsQueue.push_back(q);
    sendQueuedSms(n);
    // only what is over its time leaves the queue there: the last is this one
    if (!n.smsQueue.back().inFlight) {
        log(n.id, what + QString(": queued (the phone is busy, has a message before it, or the calling channels have no room; kept until %1)")
            .arg(QDateTime::fromMSecsSinceEpoch(q.expires).toString("HH:mm:ss")), Cellular::MsgReportLog::Sms);
    }
}

// The queue: what is over its time goes with a line; for each phone the first message, if none is in
// flight and its time has come, goes (a phone that cannot take it now is tried again in 5 s)
void CellularWorker::sendQueuedSms(Network& n)
{
    if (!n.station || n.smsQueue.empty() || !running(n)) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    std::set<std::string> seen;
    for (auto it = n.smsQueue.begin(); it != n.smsQueue.end();)
    {
        Network::QueuedSms& q = *it;
        const bool first = seen.insert(q.number).second;
        // a result that never came (the call's transaction gone some other way): tried again
        if (q.inFlight && now - q.sentAt > kSmsResultMax)
        {
            log(n.id, q.what + QString(": no result in %1 s, tried again").arg(kSmsResultMax / 1000), Cellular::MsgReportLog::Sms);
            q.inFlight = false;
            q.next = now;
        }
        if (!q.inFlight && now >= q.expires)
        {
            log(n.id, QString("%1: dropped: not delivered in %2 (%3 attempt(s))").arg(q.what)
                .arg(n.smsKeepS >= 3600 ? QString("%1 h").arg(n.smsKeepS / 3600.0, 0, 'g', 3) : QString("%1 s").arg(n.smsKeepS))
                .arg(q.attempts), Cellular::MsgReportLog::Sms);
            it = n.smsQueue.erase(it);
            continue;
        }
        if (first && !q.inFlight && now >= q.next)
        {
            if (n.station->system()->sendSms(q.number[0], q.number.substr(1), q.message))
            {
                q.inFlight = true;
                q.sentAt = now;
                q.attempts++;
                smsRecord(n, false, QString::fromStdString(q.number), QString::fromStdString(q.message.originator), sentDcs(q.message),
                    CellularSmsText::codesOf(q.message.text));
                log(n.id, q.what + (q.attempts == 1 ? QString(": started") : QString(": attempt %1").arg(q.attempts)), Cellular::MsgReportLog::Sms);
            }
            else
            {
                q.next = now + 5000;
            }
        }
        ++it;
    }
}

// Digits of an identity: 1..9 and 10 for the digit 0 (NMT Doc 450-1 4.3.3).
static bool identityDigits(uint64_t value, int digits)
{
    for (int i = 0; i < digits; i++)
    {
        const uint64_t digit = (value >> (4 * i)) & 0xf;
        if (digit < 1 || digit > 10) {
            return false;
        }
    }
    return true;
}

void CellularWorker::notePhone(Network& n, size_t index, const modemnmt::Frame& frame, double quality)
{
    const modemnmt::NmtChannel& channel = n.station->system()->channel(index);
    const char* digits = modemnmt::frameDef(frame.mt).digits;
    int number = 0;
    int power = 0;

    // only a frame for this channel (the channel number in it is ours) with an identity in it
    if (!std::strchr(digits, 'Z') || !std::strchr(digits, 'X')
        || !modemnmt::decodeChannel(channel.config().system, frame.channelNo, number, power)
        || (number % 1024) != (channel.config().channel % 1024)
        || !identityDigits(frame.msCountry, 1) || !identityDigits(frame.msNumber, 6)) {
        return;
    }

    const std::string id = modemnmt::valueToDigits(frame.msCountry, 1) + modemnmt::valueToDigits(frame.msNumber, 6);
    Cellular::MsgReportStatus::Phone& phone = n.phones[id];

    // a phone heard again (first, or after 10 s): its queued messages go now, unless its memory is full
    // (that waits for the phone to say it has room, or for the next try)
    if ((phone.number.isEmpty() || phone.lastHeard.msecsTo(QDateTime::currentDateTime()) > 10000) && n.smsMemoryFull.count(id) == 0)
    {
        for (Network::QueuedSms& q : n.smsQueue)
        {
            if (q.number == id && !q.inFlight) {
                q.next = 0;
            }
        }
    }

    if (phone.number.isEmpty())
    {
        log(n.id, QString("phone %1 heard on channel %2").arg(QString::fromStdString(id)).arg(channel.config().channel),
            Cellular::MsgReportLog::Phone);
        // the book learns the traffic area it was heard on
        int y1, area;
        trafficArea(n, y1, area);
        if (m_reports) {
            m_reports->push(Cellular::MsgBookLearn::create(Cellular::MsgBookLearn::Area, modemnmt::standardOf(n.config.system), id, std::string(), y1, area));
        }
    }
    phone.number = QString::fromStdString(id);
    phone.channel = channel.config().channel;
    phone.lastHeard = QDateTime::currentDateTime();
    phone.level = index < n.levels.size() ? n.levels[index] : -100.0f;
    phone.quality = static_cast<float>(quality);
    phone.power = power;
    phone.lastFrame = QString::fromLatin1(modemnmt::frameDef(frame.mt).number);
    // its password, in the seizure frames (a value is taken when two frames agree)
    if (std::strchr(digits, 'K'))
    {
        modemnmt::NmtPhoneInfo& info = known(n, id);
        const std::string before = info.password();
        info.notePassword(frame.msPassword);
        if (info.password() != before && m_reports) {
            m_reports->push(Cellular::MsgBookLearn::create(Cellular::MsgBookLearn::Password, modemnmt::standardOf(n.config.system), id, info.password()));
        }
    }
}

// The traffic area the network sends, Y1 and Y2 (Y1 may be the country's).
void CellularWorker::trafficArea(const Network& n, int& y1, int& area)
{
    y1 = 0;
    area = 0;
    if (n.station && n.station->system() && n.station->system()->channelCount() > 0)
    {
        const uint8_t ta = n.station->system()->channel(0).config().trafficArea;
        y1 = ta >> 4;
        area = ta & 0x0f;
    }
}

// A run that ended: "ch 18 > 6 again 23 times". The run before the frame just taken, or, when the
// direction was quiet for a while, the run going on.
// The channel number of a carrier on air (index as the system's channels), -1 if none
int CellularWorker::traceChannel(Network& n, size_t index)
{
    if (n.ampsStation && n.ampsStation->system())
    {
        const auto& channels = n.ampsStation->system()->config().channels;
        return index < channels.size() ? channels[index].channel : -1;
    }
    if (n.station && n.station->system() && index < n.station->system()->channelCount()) {
        return n.station->system()->channel(index).config().channel;
    }
    return -1;
}

// AMPS: every message, the SAT and the signalling tone of the phone and the keying of a voice
// channel (modemamps' trace), a run of the same line once with its count (the release sent until it
// is confirmed)
void CellularWorker::traceAmps(Network& n, size_t index, bool toPhone, const std::string& text)
{
    if (index >= n.traces.size()) {
        return;
    }
    Network::Trace& trace = n.traces[index];
    modemnmt::NmtTraceFold& fold = toPhone ? trace.out : trace.in;
    (toPhone ? trace.outAt : trace.inAt) = QDateTime::currentMSecsSinceEpoch();

    if (fold.repeat(text)) {
        return;
    }
    flushTrace(n, index, toPhone);
    (toPhone ? trace.outType : trace.inType) = QString::fromStdString(text.substr(0, text.find(':')));
    const int number = traceChannel(n, index);
    if (toPhone)
    {
        log(n.id, QString("ch %1 > %2").arg(number).arg(QString::fromStdString(text)), Cellular::MsgReportLog::Frame);
        return;
    }
    log(n.id, QString("ch %1 < %2 (level %3 dB)").arg(number).arg(QString::fromStdString(text))
        .arg(index < n.levels.size() ? n.levels[index] : -100.0f, 0, 'f', 1), Cellular::MsgReportLog::Frame);
}

void CellularWorker::flushTrace(Network& n, size_t index, bool toPhone, bool quiet)
{
    if (index >= n.traces.size() || traceChannel(n, index) < 0) {
        return;
    }
    Network::Trace& trace = n.traces[index];
    modemnmt::NmtTraceFold& fold = toPhone ? trace.out : trace.in;
    const int repeats = quiet ? fold.end() : fold.flush();

    if (repeats > 0)
    {
        log(n.id, QString("ch %1 %2 %3 again %4 time%5").arg(traceChannel(n, index))
            .arg(toPhone ? ">" : "<").arg(toPhone ? trace.outType : trace.inType).arg(repeats).arg(repeats == 1 ? "" : "s"),
            Cellular::MsgReportLog::Frame);
    }
}

// The keys of a phone that sent none for 2 s go to the log as one group.
void CellularWorker::flushTones(bool all)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    for (auto& t : m_tones)
    {
        ToneListener& l = t.second;
        if (!l.keys.empty() && (all || now - l.lastMs > 2000))
        {
            log(t.first.first, QString("tones from %1: %2").arg(QString::fromStdString(t.first.second)).arg(QString::fromStdString(l.keys)),
                Cellular::MsgReportLog::Tone);
            l.keys.clear();
        }
    }
}

// A direction with no frame for a second: its run is over, its count is shown.
void CellularWorker::flushQuietTraces(Network& n)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    for (size_t i = 0; i < n.traces.size(); i++)
    {
        Network::Trace& trace = n.traces[i];
        if (trace.out.running() && now - trace.outAt > 1000) {
            flushTrace(n, i, true, true);
        }
        if (trace.in.running() && now - trace.inAt > 1000) {
            flushTrace(n, i, false, true);
        }
    }
}

void CellularWorker::sendTo(ChannelAPI *channel, const std::vector<uint8_t>& wire)
{
    if (!channel) {
        return;
    }
    const QByteArray bytes(reinterpret_cast<const char*>(wire.data()), static_cast<int>(wire.size()));

    if (m_direct)
    {
        // a blocking call of the feature: the channels cannot go away meanwhile
        channel->getInputMessageQueue()->push(MainCore::MsgPacket::create(m_producer, bytes));
    }
    else if (m_reports)
    {
        // the feature hands it on in its thread, if the channel is still there
        m_reports->push(Cellular::MsgToRadio::create(channel, m_producer, bytes));
    }
}

void CellularWorker::radioGone(qulonglong channel)
{
    auto it = m_radios.find(reinterpret_cast<ChannelAPI*>(static_cast<quintptr>(channel)));

    if (it != m_radios.end()) {
        it->second->channel = nullptr;      // nothing goes to it any more
    }
}

bool CellularWorker::running(const Network& network) const
{
    if (network.ampsStation) {
        return network.ampsStation->running() && network.ampsBridge;
    }
    return network.station && network.station->running() && network.bridge;
}

// the carriers of either system as the worker compares and shows them
std::vector<CellularWorker::CarrierView> CellularWorker::carrierViews(const Network& n)
{
    std::vector<CarrierView> out;

    if (n.ampsStation)
    {
        for (const modemamps::AmpsCarrierStatus& c : n.ampsStation->carriers()) {
            out.push_back({c.config.channel, c.frequency.downlink, c.frequency.uplink, c.planned, c.onAir});
        }
    }
    else if (n.station)
    {
        for (const modemnmt::NmtCarrierStatus& c : n.station->carriers()) {
            out.push_back({c.config.channel, c.frequency.downlink, c.frequency.uplink, c.planned, c.onAir});
        }
    }
    return out;
}

// ---- radios ----

CellularWorker::Radio *CellularWorker::radioFor(ChannelAPI *channel, MessageQueue *pipe, bool tx)
{
    auto it = m_radios.find(channel);

    if (it != m_radios.end()) {
        return it->second.get();
    }

    std::unique_ptr<Radio> radio = std::make_unique<Radio>();
    radio->channel = channel;
    radio->pipe = pipe;
    radio->tx = tx;
    Radio *r = radio.get();
    m_radios[channel] = std::move(radio);

    if (pipe)
    {
        // a call still queued when the radio has gone finds nothing
        connect(pipe, &MessageQueue::messageEnqueued, this, [this, channel]() {
            auto found = m_radios.find(channel);
            if (found != m_radios.end()) {
                handlePipe(found->second.get());
            }
        }, Qt::QueuedConnection);
    }
    sendTo(channel, modemcellular::encodeSpanRequest());
    return r;
}

void CellularWorker::dropUnusedRadios()
{
    for (auto it = m_radios.begin(); it != m_radios.end();)
    {
        bool used = false;

        for (const std::unique_ptr<Network>& n : m_networks) {
            used = used || n->rx == it->second.get() || n->tx == it->second.get();
        }
        if (used)
        {
            ++it;
            continue;
        }
        if (it->second->pipe) {
            disconnect(it->second->pipe, &MessageQueue::messageEnqueued, this, nullptr);
        }
        sendTo(it->second->channel, modemcellular::encodeTuning(modemcellular::WireTuning()));
        it = m_radios.erase(it);
    }
}

// the carriers of all networks on the radio
void CellularWorker::updateTuning(Radio& radio)
{
    modemcellular::WireTuning tuning;

    tuning.lead = radio.tx ? m_lead : 0;
    for (const std::unique_ptr<Network>& n : m_networks)
    {
        if (!running(*n)) {
            continue;
        }
        if (!radio.tx && n->rx == &radio)
        {
            const std::vector<modemcellular::CarrierTuning> t = n->ampsStation ? n->ampsStation->rxTuning() : n->station->rxTuning();
            tuning.carriers.insert(tuning.carriers.end(), t.begin(), t.end());
        }
        if (radio.tx && n->tx == &radio)
        {
            const std::vector<modemcellular::CarrierTuning> t = n->ampsStation ? n->ampsStation->txTuning() : n->station->txTuning();
            tuning.carriers.insert(tuning.carriers.end(), t.begin(), t.end());
            // NMT sends all its carriers all the time
            if (n->ampsStation)
            {
                const std::vector<modemcellular::CarrierTuning> idle = n->ampsStation->txIdleTuning();
                tuning.idle.insert(tuning.idle.end(), idle.begin(), idle.end());
            }
        }
    }
    sendTo(radio.channel, modemcellular::encodeTuning(tuning));
    sendNames(radio);
}

// the names of the networks on the radio, for the display of its channel
void CellularWorker::sendNames(Radio& radio)
{
    modemcellular::WireNames names;

    for (const std::unique_ptr<Network>& n : m_networks)
    {
        if (running(*n) && (radio.tx ? n->tx : n->rx) == &radio)
        {
            // 60 UTF-16 units are at most 180 bytes of UTF-8; a pair is not cut in half
            QString name = n->name.left(60);
            if (!name.isEmpty() && name.at(name.size() - 1).isHighSurrogate()) {
                name.chop(1);
            }
            names.networks.push_back(n->id);
            names.names.push_back(name.toStdString());
            // the type of each carrier on air, for the chips of the channel
            if (n->ampsStation)
            {
                for (size_t k = 0; k < n->ampsStation->carriers().size(); k++)
                {
                    const modemamps::AmpsCarrierStatus& c = n->ampsStation->carriers()[k];
                    if (c.onAir)
                    {
                        names.carriers.push_back(n->ampsStation->carrierId(k));
                        names.types.push_back(modemamps::ampsTypeName(c.config.type));
                    }
                }
            }
            else
            {
                for (size_t k = 0; k < n->station->carriers().size(); k++)
                {
                    if (n->station->carriers()[k].onAir)
                    {
                        names.carriers.push_back(n->station->carrierId(k));
                        names.types.push_back(typeName(n->station->carriers()[k].config.type).toStdString());
                    }
                }
            }
        }
    }
    for (int id : names.carriers)
    {
        const auto state = m_carrierStates.find(id);
        names.states.push_back(state != m_carrierStates.end() ? state->second : std::string());
    }
    sendTo(radio.channel, modemcellular::encodeNames(names));
}

void CellularWorker::rename(const MsgNames& msg)
{
    std::vector<Radio*> radios;

    for (const std::unique_ptr<Network>& n : m_networks)
    {
        const auto it = msg.m_names.find(n->id);
        if (it == msg.m_names.end() || it->second == n->name) {
            continue;
        }
        n->name = it->second;
        for (Radio *r : {n->rx, n->tx})
        {
            if (r && running(*n) && std::find(radios.begin(), radios.end(), r) == radios.end()) {
                radios.push_back(r);
            }
        }
    }
    for (Radio *r : radios) {
        sendNames(*r);
    }
}

void CellularWorker::handlePipe(Radio *radio)
{
    Message *message;

    while ((message = radio->pipe->pop()))
    {
        if (MainCore::MsgPacket::match(*message)) {
            handlePacket(*radio, static_cast<const MainCore::MsgPacket&>(*message).getPacket());
        }
        delete message;
    }
}

void CellularWorker::handlePacket(Radio& radio, const QByteArray& bytes)
{
    const uint8_t *data = reinterpret_cast<const uint8_t*>(bytes.constData());
    const size_t size = static_cast<size_t>(bytes.size());

    switch (modemcellular::wireKind(data, size))
    {
    case modemcellular::WireKind::Span:
    {
        modemcellular::WireSpan span;

        if (!modemcellular::decodeSpan(data, size, span)) {
            return;
        }
        radio.span = span;
        radio.haveSpan = true;
        for (std::unique_ptr<Network>& n : m_networks)
        {
            if (n->rx == &radio || n->tx == &radio) {
                tryBind(*n);
            }
        }
        return;
    }
    case modemcellular::WireKind::Batch:
        if (!radio.tx && modemcellular::decodeBatch(data, size, m_rx)) {
            processBatch(radio);
        }
        return;
    case modemcellular::WireKind::TxStatus:
        if (radio.tx) {
            modemcellular::decodeTxStatus(data, size, radio.txStatus);
        }
        return;
    case modemcellular::WireKind::None:
    case modemcellular::WireKind::SpanRequest:
    case modemcellular::WireKind::Tuning:
    case modemcellular::WireKind::Names:
    case modemcellular::WireKind::Speech:
        return;
    }
}

// ---- networks ----

void CellularWorker::addNetwork(const MsgAddNetwork& add)
{
    for (const std::unique_ptr<Network>& n : m_networks)
    {
        if (n->id == add.m_id) {
            return;
        }
    }

    std::unique_ptr<Network> network = std::make_unique<Network>();
    Network& n = *network;

    n.id = add.m_id;
    n.name = add.m_name;
    n.config = add.m_config;
    n.smsCodepage = add.m_smsCodepage;
    n.smsRetryS = std::max(5, add.m_smsRetryS);
    n.smsKeepS = std::max(n.smsRetryS, add.m_smsKeepS);
    n.callWaiting = add.m_callWaiting;

    if (add.m_ampsFamily)
    {
        // an AMPS, TACS or JTACS network: its base station and the router on its clock, the tones of America
        n.ampsConfig = add.m_ampsConfig;
        n.ampsConfig.roundTrip = m_lead / modemamps::AmpsBaseStation::kAudioRate + 0.1;
        n.ampsStation = std::make_unique<modemamps::AmpsBaseStation>(n.ampsConfig);
        n.cellular = std::make_unique<modemcellular::CellularSystem>(n.ampsStation->clock(), modemcellular::ToneSet::American);
        const int ampsId = n.id;
        setRouting(n);
        setDialplan(n, add.m_dialplan, add.m_callLimitS);
        Network *heard = &n;
        n.cellular->setSubscriberListener([this, ampsId, heard](const std::string& number, bool registered) {
            log(ampsId, QString("%1 %2").arg(QString::fromStdString(number)).arg(registered ? "registered" : "gone"), Cellular::MsgReportLog::Phone);
            if (registered) {
                heard->ampsHeard[number] = QDateTime::currentDateTime();   // its last registration: when it was heard
            }
        });
        for (const modemamps::AmpsPlanIssue& issue : n.ampsStation->issues()) {
            log(ampsId, QString::fromStdString((issue.error ? "error: " : "warning: ") + issue.text), Cellular::MsgReportLog::Warning);
        }
        for (const modemamps::AmpsCarrierStatus& c : n.ampsStation->carriers())
        {
            for (const modemamps::AmpsPlanIssue& issue : c.issues) {
                log(ampsId, QString("channel %1: %2%3").arg(c.config.channel).arg(issue.error ? "error: " : "warning: ")
                    .arg(QString::fromStdString(issue.text)), Cellular::MsgReportLog::Warning);
            }
        }
        m_networks.push_back(std::move(network));
        n.rx = radioFor(add.m_rxChannel, add.m_rxPipe, false);
        n.tx = radioFor(add.m_txChannel, add.m_txPipe, true);
        const bool amps = n.ampsConfig.variant == modemamps::AmpsVariant::Amps;
        log(ampsId, QString("started (%1, %2 %3)").arg(amps ? "AMPS" : n.ampsConfig.variant == modemamps::AmpsVariant::Tacs ? "TACS" : "JTACS")
            .arg(amps ? "SID" : "AID").arg(modemamps::AmpsBaseStation::sidOf(n.ampsConfig)), Cellular::MsgReportLog::Network);
        tryBind(n);
        if (!running(n)) {
            reportStatus(n);
        }
        return;
    }
    // the round trip of the radio: the transmit lead and about 100 ms of the receive path (device
    // buffers, the pipe of the Cellular Rx), in frame periods of 166 bits at 1200 bit/s
    {
        const double roundTrip = m_lead / modemnmt::NmtBaseStation::kAudioRate + 0.1;
        n.config.roundTripFrames = static_cast<int>(std::ceil(roundTrip / (166.0 / 1200.0)));
    }
    n.station = std::make_unique<modemnmt::NmtBaseStation>(n.config);
    n.cellular = std::make_unique<modemcellular::CellularSystem>(n.station->clock(), modemcellular::ToneSet::Denmark);
    const int id = n.id;
    setRouting(n);
    setDialplan(n, add.m_dialplan, add.m_callLimitS);
    n.cellular->setSubscriberListener([this, id](const std::string& number, bool registered) {
        log(id, QString("%1 %2").arg(QString::fromStdString(number)).arg(registered ? "registered" : "gone"), Cellular::MsgReportLog::Phone);
    });

    for (const modemnmt::NmtPlanIssue& issue : n.station->issues()) {
        log(id, issueText(issue), Cellular::MsgReportLog::Warning);
    }
    log(id, QString("the phones get %1 frames for their identity (T = 8 at the phone, %2 for the round trip of the radio)")
        .arg(8 + n.config.roundTripFrames).arg(n.config.roundTripFrames));
    for (const modemnmt::NmtCarrierStatus& c : n.station->carriers())
    {
        for (const modemnmt::NmtPlanIssue& issue : c.issues) {
            log(id, QString("channel %1: %2").arg(c.config.channel).arg(issueText(issue)), Cellular::MsgReportLog::Warning);
        }
    }

    m_networks.push_back(std::move(network));
    n.rx = radioFor(add.m_rxChannel, add.m_rxPipe, false);
    n.tx = radioFor(add.m_txChannel, add.m_txPipe, true);
    log(id, "started", Cellular::MsgReportLog::Network);
    // the queued short messages of before its restart go on
    auto parked = m_parkedSms.find(id);
    if (parked != m_parkedSms.end())
    {
        n.smsQueue = std::move(parked->second);
        m_parkedSms.erase(parked);
        log(id, QString("%1 queued short message(s) of before the restart go on").arg(n.smsQueue.size()), Cellular::MsgReportLog::Sms);
    }
    tryBind(n);
    if (!running(n)) {
        reportStatus(n);
    }
}

void CellularWorker::removeNetwork(int id)
{
    m_direct = true;
    remove(id, true);
    m_direct = false;
}

void CellularWorker::remove(int id, bool retryOthers)
{
    for (auto it = m_networks.begin(); it != m_networks.end(); ++it)
    {
        if ((*it)->id != id) {
            continue;
        }
        Network& n = **it;
        Radio *rx = n.rx;
        Radio *tx = n.tx;

        unbind(n);
        n.bridge.reset();
        n.ampsBridge.reset();
        n.cellular.reset();
        n.station.reset();
        n.ampsStation.reset();
        log(id, "stopped", Cellular::MsgReportLog::Network);
        // its queued short messages wait for it to start again (a change of its settings restarts it)
        if (!n.smsQueue.empty()) {
            m_parkedSms[id] = std::move(n.smsQueue);
        }
        m_networks.erase(it);
        if (rx) {
            updateTuning(*rx);
        }
        if (tx) {
            updateTuning(*tx);
        }
        dropUnusedRadios();
        // a network that clashed with this one may go on the air now
        for (std::unique_ptr<Network>& other : m_networks)
        {
            if (retryOthers && !running(*other) && (other->rx == rx || other->tx == tx)) {
                tryBind(*other);
            }
        }
        return;
    }
}

void CellularWorker::removeAll()
{
    m_direct = true;
    while (!m_networks.empty()) {
        remove(m_networks.front()->id, false);
    }
    dropUnusedRadios();
    m_direct = false;
}

// takes the network off the air (the radios are told by the caller)
void CellularWorker::unbind(Network& n)
{
    // the call of the tester, the console and the SIP leg go before the router and the base station
    // they use
#ifdef CELLULAR_SIP
    if (m_sipGateway) {
        m_sipGateway->removeNetwork(n.id);
    }
#endif
    n.caller.reset();
    n.console.reset();
    n.bridge.reset();
    n.ampsBridge.reset();
    // the results of messages in flight cannot come any more: they go again when it is back
    for (Network::QueuedSms& q : n.smsQueue)
    {
        q.inFlight = false;
        q.next = 0;
    }
    // the dialplan's SMS centre check uses the system that goes now
    if (n.cellular) {
        n.cellular->setSmsCentreCheck(nullptr);
    }
    if (n.station && n.station->running()) {
        n.station->bind({}, {});
    }
    if (n.ampsStation && n.ampsStation->running()) {
        n.ampsStation->bind({}, {});
    }
    n.boundRx = modemcellular::WireSpan();
    n.boundTx = modemcellular::WireSpan();
    // the pace is measured again from the next start
    n.keepUpSince = 0;
    n.keepUpSamples = 0;
    n.keepUpPercent = 100;
    n.slowWindows = 0;
}

// a carrier of the network on a channel that another network on the same stream uses
QString CellularWorker::conflict(const Network& network) const
{
    for (const std::unique_ptr<Network>& other : m_networks)
    {
        if (other.get() == &network || !running(*other)) {
            continue;
        }
        const bool sameRx = other->rx == network.rx;
        const bool sameTx = other->tx == network.tx;

        if (!sameRx && !sameTx) {
            continue;
        }
        for (const CarrierView& mine : carrierViews(network))
        {
            if (!mine.planned) {
                continue;
            }
            for (const CarrierView& theirs : carrierViews(*other))
            {
                if (!theirs.onAir) {
                    continue;
                }
                if ((sameRx && std::fabs(mine.uplink - theirs.uplink) < kMinSeparation)
                    || (sameTx && std::fabs(mine.downlink - theirs.downlink) < kMinSeparation))
                {
                    return QString("channel %1 (%2 MHz) is on the frequency of channel %3 of network %4 (%5)")
                        .arg(mine.channel).arg(mine.downlink / 1e6, 0, 'f', 4)
                        .arg(theirs.channel).arg(other->id).arg(other->name);
                }
            }
        }
    }
    return QString();
}

// carriers of other networks on the same stream closer than the 25 kHz the filters are made for
// (but not on the same channel): they hear each other a little
QStringList CellularWorker::neighbours(const Network& network) const
{
    QStringList out;

    // A carrier on the receiver's mirror of another (2 x centre - f, of this network or of another
    // on the receiver): the image of a phone there reaches it. The colour codes refuse a phone of
    // another network; Centre takes the carriers off the mirrors.
    if (network.rx && network.rx->haveSpan)
    {
        const double centre = network.rx->span.centre;
        const auto halfOf = [](const Network& n) {
            return n.ampsStation ? modemamps::ampsAir(n.ampsStation->config().variant).passband : 12.5e3;
        };
        for (const CarrierView& mine : carrierViews(network))
        {
            for (const std::unique_ptr<Network>& other : m_networks)
            {
                if (other->rx != network.rx || (other.get() != &network && !running(*other))) {
                    continue;
                }
                const double half = std::max(halfOf(network), halfOf(*other));
                for (const CarrierView& theirs : carrierViews(*other))
                {
                    const bool same = other.get() == &network && theirs.channel == mine.channel;
                    if (mine.planned && !same && std::fabs(2.0 * centre - theirs.uplink - mine.uplink) < 2.0 * half)
                    {
                        out.append(QString("channel %1 is on the receiver's mirror of channel %2%3 (centre %4 MHz): a phone there is "
                            "also heard on it, weaker (Centre moves the device off the mirrors; turn on its IQ correction)")
                            .arg(mine.channel).arg(theirs.channel)
                            .arg(other.get() == &network ? QString() : QString(" of network %1").arg(other->id))
                            .arg(centre / 1e6, 0, 'f', 4));
                    }
                }
            }
        }
    }

    for (const std::unique_ptr<Network>& other : m_networks)
    {
        if (other.get() == &network || !running(*other) || (other->rx != network.rx && other->tx != network.tx)) {
            continue;
        }
        // AMPS family on one receiver: the colour codes tell their phones apart (a phone of the
        // other, or its image in the receiver, is refused by the DCC and the SAT)
        if (network.ampsStation && other->ampsStation && other->rx == network.rx
            && network.ampsStation->config().dcc == other->ampsStation->config().dcc)
        {
            out.append(QString("network %1 has the same colour code (DCC %2) on this receiver: a phone of one, or its image in "
                "the receiver, can be taken by the other; give each network its own DCC and SAT")
                .arg(other->id).arg(network.ampsStation->config().dcc));
        }
        for (const CarrierView& mine : carrierViews(network))
        {
            for (const CarrierView& theirs : carrierViews(*other))
            {
                const double d = std::fabs(mine.downlink - theirs.downlink);

                if (mine.planned && theirs.onAir && d >= kMinSeparation && d < modemnmt::NmtBaseStation::kChannelSpacing)
                {
                    out.append(QString("channel %1 is %2 kHz from channel %3 of network %4: they hear each other a little")
                        .arg(mine.channel).arg(d / 1e3, 0, 'f', 1).arg(theirs.channel).arg(other->id));
                }
            }
        }
    }
    return out;
}

// About 2 s of the stream against the wall clock. Less than kKeepUpLimit % of real time (the
// receiver's channel, or the networks' processing here) loses the rest at the receiver's FIFO;
// kSlowWindows such windows in a row take the network off with the reason and the way out (fewer
// carriers or a lower rate).
bool CellularWorker::keepUp(Network& n)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    if (n.keepUpSince == 0)
    {
        n.keepUpSince = now;
        n.keepUpSamples = 0;
        return false;
    }
    const qint64 elapsed = now - n.keepUpSince;
    n.keepUpSince = now;
    const qint64 window = n.keepUpSamples * 1000 / modemnmt::NmtBaseStation::kAudioRate;     // ms of the stream
    n.keepUpSamples = 0;
    n.keepUpPercent = elapsed > 0 ? static_cast<int>(std::min<qint64>(100, 100 * window / elapsed)) : 100;
    if (n.keepUpPercent >= kKeepUpLimit)
    {
        n.slowWindows = 0;
        return false;
    }
    const size_t carriers = m_rx.carriers.size();
    const QString what = QString("the receiver falls behind: it and the networks process %1 % of the stream at %2 kS/s with %3 carriers")
        .arg(n.keepUpPercent).arg(n.rx->span.sampleRate / 1e3, 0, 'f', 0).arg(carriers);
    if (++n.slowWindows == 1) {
        log(n.id, "warning: " + what);
    }
    if (n.slowWindows < kSlowWindows) {
        return false;
    }
    n.offReason = what + "; this computer is too slow for it: fewer carriers or a lower rate";
    log(n.id, "error: " + n.offReason + ": the network is off");
    n.tooSlow = true;
    n.slowRx = n.rx->span;
    n.slowTx = n.tx->span;
    unbind(n);
    // the channels drop its carriers (as when a network goes off on a rebind)
    updateTuning(*n.rx);
    updateTuning(*n.tx);
    reportStatus(n);
    return true;
}

void CellularWorker::tryBind(Network& n)
{
    if (!n.rx || !n.tx || !n.rx->haveSpan || !n.tx->haveSpan) {
        return;
    }
    if (n.tooSlow)
    {
        // off for a receiver too slow: until a device changes its rate or centre (a changed
        // network is a new one); a device stopped (rate 0) and started again is the same
        if (n.rx->span.sampleRate <= 0.0 || n.tx->span.sampleRate <= 0.0
            || (sameSpan(n.rx->span, n.slowRx) && sameSpan(n.tx->span, n.slowTx))) {
            return;
        }
        n.tooSlow = false;
    }
    if (running(n) && sameSpan(n.rx->span, n.boundRx) && sameSpan(n.tx->span, n.boundTx)) {
        return;
    }

    const bool wasRunning = running(n);
    unbind(n);
    if (wasRunning)
    {
        updateTuning(*n.rx);
        updateTuning(*n.tx);
    }

    const modemcellular::WireSpan& rxSpan = n.rx->span;
    const modemcellular::WireSpan& txSpan = n.tx->span;

    if (rxSpan.sampleRate <= 0.0 || txSpan.sampleRate <= 0.0)
    {
        n.offReason = QString("the %1 is not running").arg(rxSpan.sampleRate <= 0.0 ? "receiver" : "transmitter");
        log(n.id, "waiting for both devices to run");
        reportStatus(n);
        return;
    }
    if (!modemcellular::CarrierRadio::rateSupported(rxSpan.sampleRate) || !modemcellular::CarrierRadio::rateSupported(txSpan.sampleRate))
    {
        // each device that is not usable
        for (const auto& [name, rate] : {std::make_pair("receiver", rxSpan.sampleRate), std::make_pair("transmitter", txSpan.sampleRate)})
        {
            if (!modemcellular::CarrierRadio::rateSupported(rate))
            {
                n.offReason = QString("the %1 runs at %2 kS/s: the rate has to be at least %3 kS/s").arg(name).arg(rate / 1e3)
                    .arg(modemcellular::CarrierRadio::kMinRate / 1e3, 0, 'f', 0);
                log(n.id, "error: " + n.offReason);
            }
        }
        reportStatus(n);
        return;
    }
    const QString clash = conflict(n);
    if (!clash.isEmpty())
    {
        n.offReason = clash;
        log(n.id, "error: " + clash + ": the network is off");
        reportStatus(n);
        return;
    }
    for (const QString& near : neighbours(n)) {
        log(n.id, "warning: " + near);
    }
    if (n.ampsStation)
    {
        tryBindAmps(n, rxSpan, txSpan);
        return;
    }

    const modemnmt::NmtStreamSpan rx = {1, rxSpan.centre, rxSpan.sampleRate};
    const modemnmt::NmtStreamSpan tx = {2, txSpan.centre, txSpan.sampleRate};
    const bool ok = n.station->bind({rx}, {tx});

    for (const modemnmt::NmtCarrierStatus& c : n.station->carriers())
    {
        for (const modemnmt::NmtPlanIssue& issue : c.streamIssues) {
            log(n.id, QString("channel %1 (%2 / %3 MHz): %4").arg(c.config.channel)
                .arg(c.frequency.downlink / 1e6, 0, 'f', 4).arg(c.frequency.uplink / 1e6, 0, 'f', 4)
                .arg(issueText(issue)), Cellular::MsgReportLog::Warning);
        }
    }
    for (const modemnmt::NmtPlanIssue& issue : n.station->streamIssues()) {
        log(n.id, issueText(issue), Cellular::MsgReportLog::Warning);
    }
    if (!ok)
    {
        n.offReason = coverReason(n.station->carriers(), 12.5e3, rxSpan, txSpan);     // NMT: 25 kHz channels
        if (n.offReason.isEmpty() && !n.station->streamIssues().empty()) {
            n.offReason = issueText(n.station->streamIssues().front());
        }
        log(n.id, QString("the network is off (receiver %1, transmitter %2)").arg(spanText(rxSpan)).arg(spanText(txSpan)),
            Cellular::MsgReportLog::Warning);
        reportStatus(n);
        return;
    }

    n.offReason.clear();
    n.bridge = std::make_unique<modemnmt::NmtCellularBridge>(*n.station->system(), *n.cellular);
    n.caller = std::make_unique<modemcellular::TestCaller>(*n.cellular);
    makeConsole(n);
    attachSip(n);
    setHandlers(n);
    n.phones.clear();
    n.boundRx = rxSpan;
    n.boundTx = txSpan;
    n.levels.assign(n.station->system()->channelCount(), -100.0f);
    n.traces.assign(n.station->system()->channelCount(), Network::Trace());
    n.speechSeen.assign(n.station->system()->channelCount(), Network::SpeechSeen());
    for (size_t i = 0; i < n.station->system()->channelCount(); i++)
    {
        Network *network = &n;
        n.station->system()->channel(i).setFrameTap(
            [this, network, i](bool toPhone, const modemnmt::Frame& frame, double quality, double level) {
                traceFrame(*network, i, toPhone, frame, quality, level);
            });
        // the data link of short message calls: "ch 18 < DMS DT 2 data 01 18 ...", runs folded
        n.station->system()->channel(i).setDmsTap([this, network, i](bool rx, const std::string& text) {
            Network::Trace& trace = network->traces[i];
            modemnmt::NmtTraceFold& fold = rx ? trace.in : trace.out;
            (rx ? trace.inAt : trace.outAt) = QDateTime::currentMSecsSinceEpoch();
            if (fold.repeat("DMS " + text)) {
                return;
            }
            flushTrace(*network, i, !rx);
            (rx ? trace.inType : trace.outType) = "DMS";
            log(network->id, QString("ch %1 %2 DMS %3").arg(network->station->system()->channel(i).config().channel)
                .arg(rx ? "<" : ">").arg(QString::fromStdString(text)), Cellular::MsgReportLog::Frame);
        });
    }
    n.batches = 0;
    n.gaps = 0;
    updateTuning(*n.rx);
    updateTuning(*n.tx);

    const size_t carriers = n.station->system()->channelCount();
    log(n.id, QString("on the air with %1 carrier%2 (receiver %3, transmitter %4, lead %5 ms)")
        .arg(carriers).arg(carriers == 1 ? "" : "s").arg(spanText(rxSpan)).arg(spanText(txSpan))
        .arg(m_lead / modemnmt::NmtBaseStation::kAudioRate * 1e3, 0, 'f', 0), Cellular::MsgReportLog::Network);
    static const char * const levels[] = {"low, 20 dB less", "low, 20 dB less", "medium, 10 dB less", "high"};
    const int power = std::max(0, std::min(3, n.config.msPower));
    log(n.id, QString("the phones send with power level %1 at most (%2), in the power bits of every frame")
        .arg(power).arg(levels[power]), Cellular::MsgReportLog::Power);
    reportStatus(n);
}

// the AMPS part of tryBind: the base station on the streams, the bridge, the tester's caller and the
// console on its router
void CellularWorker::tryBindAmps(Network& n, const modemcellular::WireSpan& rxSpan, const modemcellular::WireSpan& txSpan)
{
    const modemamps::AmpsStreamSpan rx = {1, rxSpan.centre, rxSpan.sampleRate};
    const modemamps::AmpsStreamSpan tx = {2, txSpan.centre, txSpan.sampleRate};
    const bool ok = n.ampsStation->bind({rx}, {tx});

    for (const modemamps::AmpsCarrierStatus& c : n.ampsStation->carriers())
    {
        for (const modemamps::AmpsPlanIssue& issue : c.streamIssues) {
            log(n.id, QString("channel %1 (%2 / %3 MHz): %4%5").arg(c.config.channel)
                .arg(c.frequency.downlink / 1e6, 0, 'f', 4).arg(c.frequency.uplink / 1e6, 0, 'f', 4)
                .arg(issue.error ? "error: " : "warning: ").arg(QString::fromStdString(issue.text)), Cellular::MsgReportLog::Warning);
        }
    }
    for (const modemamps::AmpsPlanIssue& issue : n.ampsStation->streamIssues()) {
        log(n.id, QString::fromStdString((issue.error ? "error: " : "warning: ") + issue.text), Cellular::MsgReportLog::Warning);
    }
    if (!ok)
    {
        n.offReason = coverReason(n.ampsStation->carriers(), modemamps::ampsAir(n.ampsStation->config().variant).passband, rxSpan, txSpan);
        if (n.offReason.isEmpty() && !n.ampsStation->streamIssues().empty()) {
            n.offReason = QString::fromStdString(n.ampsStation->streamIssues().front().text);
        }
        log(n.id, QString("the network is off (receiver %1, transmitter %2)").arg(spanText(rxSpan)).arg(spanText(txSpan)),
            Cellular::MsgReportLog::Warning);
        reportStatus(n);
        return;
    }

    n.offReason.clear();
    modemamps::AmpsSystem& system = *n.ampsStation->system();
    n.ampsBridge = std::make_unique<modemamps::AmpsCellularBridge>(system, *n.cellular);
    n.caller = std::make_unique<modemcellular::TestCaller>(*n.cellular);
    makeConsole(n);
    attachSip(n);
    const int id = n.id;
    system.setLogHandler([this, id](const std::string& text) {
        log(id, QString::fromStdString(text), Cellular::MsgReportLog::Event);
    });
    // listening in and the touch tones, as NMT's
    const modemamps::AmpsVariant variant = system.config().variant;
    system.setAudioTaps([this, id, variant](const modemamps::AmpsSubscriber& s, const float *samples, int count) {
            speechFromPhone(id, QString::fromStdString(s.number(variant)), samples, count);
        },
        [this, id, variant](const modemamps::AmpsSubscriber& s, const float *samples, int count) {
            speechToPhone(id, QString::fromStdString(s.number(variant)), samples, count);
        });
    // the digits the user dialled with a flash go to the log as touch tones do
    // the signal of each message a phone sends: kept for its record (the log line has it too)
    const double standardDeviation = modemamps::ampsAir(variant).fskDeviation;
    Network *signalNetwork = &n;
    system.setSignalHandler([signalNetwork, variant, standardDeviation](const modemamps::AmpsSubscriber& s,
        double deviationHz, double offsetHz, double spread) {
        signalNetwork->ampsSignal[s.number(variant)] = QString("data %1 kHz (%2 %), %3%4 Hz, spread %5 % at %6")
            .arg(deviationHz / 1e3, 0, 'f', 1).arg(100.0 * deviationHz / standardDeviation, 0, 'f', 0)
            .arg(offsetHz >= 0.0 ? "+" : "").arg(offsetHz, 0, 'f', 0).arg(100.0 * spread, 0, 'f', 0)
            .arg(QTime::currentTime().toString());
        // heard now, at the level of the control channel (the first of the network)
        const std::vector<modemamps::AmpsChannelConfig>& channels = signalNetwork->ampsStation->system()->config().channels;
        for (size_t i = 0; i < channels.size() && i < signalNetwork->levels.size(); i++)
        {
            if (channels[i].type != modemamps::AmpsChannelType::Voice)
            {
                signalNetwork->ampsLevel[s.number(variant)] = {signalNetwork->levels[i], channels[i].channel};
                break;
            }
        }
        signalNetwork->ampsHeard[s.number(variant)] = QDateTime::currentDateTime();
    });
    system.setFlashHandler([this, id, variant, &n](const modemamps::AmpsSubscriber& s, const std::string& digits) {
        // call waiting: a flash takes the waiting call holding the current one, or swaps them
        if (digits.empty() && n.cellular && n.cellular->waitingAction(s.number(variant), modemcellular::CallRouter::WaitingAction::Swap))
        {
            log(id, QString("call waiting: %1 flash: takes the other call, the current one held").arg(QString::fromStdString(s.number(variant))),
                Cellular::MsgReportLog::Call);
            return;
        }
        if (!digits.empty()) {
            log(id, QString("flash from %1 with the digits %2").arg(QString::fromStdString(s.number(variant))).arg(QString::fromStdString(digits)),
                Cellular::MsgReportLog::Tone);
        }
    });
    n.phones.clear();
    n.boundRx = rxSpan;
    n.boundTx = txSpan;
    const size_t carriers = system.config().channels.size();
    n.levels.assign(carriers, -100.0f);
    n.traces.assign(carriers, Network::Trace());
    n.speechSeen.assign(carriers, Network::SpeechSeen());
    Network *network = &n;
    n.ampsStation->setTraceTap([this, network](size_t index, bool toPhone, const std::string& text) {
        traceAmps(*network, index, toPhone, text);
    });
    n.pendingAmps.clear();
    n.batches = 0;
    n.gaps = 0;
    updateTuning(*n.rx);
    updateTuning(*n.tx);
    log(n.id, QString("on the air with %1 carrier%2 (receiver %3, transmitter %4, lead %5 ms)")
        .arg(carriers).arg(carriers == 1 ? "" : "s").arg(spanText(rxSpan)).arg(spanText(txSpan))
        .arg(m_lead / modemamps::AmpsBaseStation::kAudioRate * 1e3, 0, 'f', 0), Cellular::MsgReportLog::Network);
    reportStatus(n);
}

void CellularWorker::processBatch(Radio& radio)
{
    m_txOut.clear();
    radio.strongest[radio.strongestAt] = m_rx.levels.empty() ? -100.0f : *std::max_element(m_rx.levels.begin(), m_rx.levels.end());
    radio.strongestAt = (radio.strongestAt + 1) % radio.strongest.size();

    for (std::unique_ptr<Network>& network : m_networks)
    {
        Network& n = *network;

        if (n.rx != &radio || !running(n)) {
            continue;
        }
        if (n.batches > 0 && m_rx.sample != n.nextSample) {
            n.gaps += m_rx.sample > n.nextSample ? (m_rx.sample - n.nextSample) / static_cast<uint64_t>(m_rx.length > 0 ? m_rx.length : 1) : 1;
        }
        n.nextSample = m_rx.sample + static_cast<uint64_t>(m_rx.length);

        if (n.ampsStation)
        {
            n.ampsStation->process(m_rx, n.txBatch);
            n.ampsBridge->run();
            // a voice channel keyed for a call or off after it (an idle one sends nothing)
            if (n.ampsStation->txKeyingChanged() && n.tx) {
                updateTuning(*n.tx);
            }
        }
        else
        {
            n.station->process(m_rx, n.txBatch);
            n.bridge->run();
        }
        // the audio of the tester's call, the same time as the block at the call rate
        n.caller->process(static_cast<int>(m_rx.length * modemcellular::kAudioSampleRate / modemnmt::NmtBaseStation::kAudioRate));
        if (n.console) {
            n.console->process(static_cast<int>(m_rx.length * modemcellular::kAudioSampleRate / modemnmt::NmtBaseStation::kAudioRate));
        }
#ifdef CELLULAR_SIP
        // the SIP calls of the network: what SIP has for its router, and their speech, in this thread
        if (m_sipGateway) {
            m_sipGateway->pump(n.id, static_cast<int>(m_rx.length * modemcellular::kAudioSampleRate / modemnmt::NmtBaseStation::kAudioRate));
        }
#endif
        if (n.station)
        {
            sendPostponed(n);           // NMT's indicators
            sendQueuedSms(n);           // and short messages
        }
        else
        {
            sendPostponedAmps(n);       // AMPS's orders to a phone that was busy
        }
        flushQuietTraces(n);
        flushTones(false);

        n.keepUpSamples += m_rx.length;
        if (++n.batches % kBlocksPerKeepUp == 0 && keepUp(n)) {
            continue;                   // the network went off: its batch does not go out
        }

        // the audio of all networks on one transmitter goes as one batch
        modemcellular::CarrierBatch& out = m_txOut[n.tx];
        if (out.carriers.empty())
        {
            out.sample = n.txBatch.sample;
            out.length = n.txBatch.length;
            out.samples.clear();
            out.levels.clear();
        }
        out.carriers.insert(out.carriers.end(), n.txBatch.carriers.begin(), n.txBatch.carriers.end());
        out.samples.insert(out.samples.end(), n.txBatch.samples.begin(), n.txBatch.samples.end());

        // the received level of each channel on the air by its own carrier, not by the transmitted
        // ones: an idle AMPS voice channel is not transmitted, and is heard
        const size_t carriers = n.ampsStation ? n.ampsStation->carriers().size() : n.station->carriers().size();
        size_t channel = 0;
        for (size_t k = 0; k < carriers && channel < n.levels.size(); k++)
        {
            if (!(n.ampsStation ? n.ampsStation->carriers()[k].onAir : n.station->carriers()[k].onAir)) {
                continue;
            }
            const int at = m_rx.find(n.ampsStation ? n.ampsStation->carrierId(k) : n.station->carrierId(k));

            if (at >= 0 && static_cast<size_t>(at) < m_rx.levels.size()) {
                n.levels[channel] = m_rx.levels[static_cast<size_t>(at)];
            }
            channel++;
        }

        if (n.batches % kBlocksPerReport == 0) {
            reportStatus(n);
        }
        if (n.batches % kBlocksPerSpeech == 0) {
            reportSpeech(n, n.batches % (2 * kBlocksPerReport) == 0);    // a log line per 2 s window
        }
        if (n.batches % kBlocksPerLog == 0)
        {
            QString line = QString("%1 s on the air, %2 blocks missed;")
                .arg((n.ampsStation ? n.ampsStation->samples() : n.station->samples()) / modemnmt::NmtBaseStation::kAudioRate, 0, 'f', 0)
                .arg(n.gaps);
            const modemcellular::WireTxStatus& st = n.tx->txStatus;
            for (size_t k = 0; k < st.carriers.size(); k++)
            {
                if (st.carriers[k] / modemnmt::NmtBaseStation::kIdStride != n.id) {
                    continue;
                }
                line += QString(" ch %1: tx %2 ms, %3 empty;").arg(st.carriers[k] % modemnmt::NmtBaseStation::kIdStride)
                    .arg(st.fill[k] / modemnmt::NmtBaseStation::kAudioRate * 1e3, 0, 'f', 0)
                    .arg(st.underruns[k]);
            }
            log(n.id, line);
        }
    }

    for (const auto& out : m_txOut) {
        sendAudio(out.first->channel, modemcellular::encodeBatch(out.second));
    }
    listenOutput();
    consoleOutput();
    reportConsole();
    // the audio inputs that nothing took (no call) are thrown away
    if (m_microphone) {
        m_microphone->drain();
    }
    for (const std::unique_ptr<Network>& n : m_networks)
    {
        for (const std::shared_ptr<CellularMusicInput>& input : n->musicInputs) {
            input->drain();
        }
        for (auto it = n->retiredInputs.begin(); it != n->retiredInputs.end();)
        {
            if (it->use_count() == 1)
            {
                it = n->retiredInputs.erase(it);    // its call has ended
            }
            else
            {
                (*it)->drain();
                ++it;
            }
        }
    }
}

// the audio for a transmitter goes through the pipe it registered from the controller to it
// (drained in its own thread); before it registered (its carriers are on the way) there is
// nothing to send
void CellularWorker::sendAudio(ChannelAPI *channel, const std::vector<uint8_t>& wire)
{
    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(m_producer, "cellulartx", pipes);

    for (ObjectPipe *pipe : pipes)
    {
        MessageQueue *queue = qobject_cast<MessageQueue*>(pipe->m_element);

        if (pipe->m_consumer == channel && queue)
        {
            queue->push(MainCore::MsgPacket::create(m_producer,
                QByteArray(reinterpret_cast<const char*>(wire.data()), static_cast<int>(wire.size()))));
            return;
        }
    }
}

// One direction of a call's speech for the log: level, where 99 % of it stays below, the share at
// the limit, and the six bands relative to the whole.
static QString speechText(const modemcellular::SpeechStats& s)
{
    if (s.empty()) {
        return QString("no signal");
    }
    const std::array<double, modemcellular::SpeechStats::kBands> b = s.bandsDb();
    QString bands;

    for (double db : b) {
        bands += QString(" %1").arg(std::max(db, -40.0), 0, 'f', 0);
    }
    // the peak as deviation (1.0 = the meter's reference: NMT 3 kHz, AMPS 2.9 kHz); piled at the
    // limit (NMT 4.7 kHz, AMPS 12 kHz) the phone limits, beyond it over-deviates
    const double referenceHz = s.referenceHz > 0.0 ? s.referenceHz : 3000.0;
    return QString("%1 dB rms, 99 % below %2 dB, %3 % at the limit, peak %4 kHz, bands%5 dB")
        .arg(s.levelDb(), 0, 'f', 1).arg(s.p99Db(), 0, 'f', 1).arg(100.0 * s.limitShare(), 0, 'f', 1)
        .arg(s.peak * referenceHz / 1000.0, 0, 'f', 1).arg(bands);
}

// One channel's call for the speech report: the meters on screen, the log line every 2 s and of the
// whole call at its end, the call kept with the phone; the boxes of the carrier in the radios
void CellularWorker::reportCallSpeech(Network& n, size_t index, CellularCallSpeech call, int carrierId, bool logLine,
    Cellular::MsgReportSpeech *msg, modemcellular::WireSpeech& toRx, modemcellular::WireSpeech& toTx)
{
    Network::SpeechSeen& seen = n.speechSeen[index];
    const bool ended = call.call > 0 && !call.live && seen.call == call.call && seen.live;

    if (!call.live && !ended)
    {
        seen.call = call.call;
        seen.live = false;
        return;
    }
    if (m_listener && n.id == m_listenNetwork && call.phone == m_listenNumber) {
        call.listen = static_cast<int>(m_listener->mode());
    }
    if (ended)
    {
        // the whole call, kept with the phone and in the log
        call.ended = QDateTime::currentDateTime();
        Cellular::MsgReportStatus::Phone& phone = n.phones[call.phone.toStdString()];
        if (phone.number.isEmpty()) {
            phone.number = call.phone;
        }
        phone.lastCall = call;
        // the speaker of a call that ended goes off
        if (n.id == m_listenNetwork && call.phone == m_listenNumber) {
            listen(n.id, call.phone, 0);
        }
        log(n.id, QString("ch %1 call of %2 ended, speech from the phone: %3; to the phone: %4, limited %5")
            .arg(call.channel).arg(call.phone).arg(speechText(call.rxCall)).arg(speechText(call.txCall)).arg(call.limited),
            Cellular::MsgReportLog::Call);
    }
    else if (logLine)
    {
        log(n.id, QString("ch %1 speech of %2 (2 s) from the phone: %3; to the phone: %4")
            .arg(call.channel).arg(call.phone).arg(speechText(call.rxRecent)).arg(speechText(call.txRecent)),
            Cellular::MsgReportLog::Call);
    }
    seen.call = call.call;
    seen.live = call.live;
    msg->m_calls.append(call);
    if (carrierId >= 0)
    {
        toRx.carriers.push_back({carrierId, call.live, call.rxRecent, call.rxCall});
        toTx.carriers.push_back({carrierId, call.live, call.txRecent, call.txCall});
    }
}

void CellularWorker::reportSpeech(Network& n, bool logLine)
{
    if (!running(n) || (!(n.station && n.station->system()) && !(n.ampsStation && n.ampsStation->system()))) {
        return;
    }
    Cellular::MsgReportSpeech *msg = Cellular::MsgReportSpeech::create(n.id);
    // to the boxes of the carriers in the radios: the receiver shows the speech from the phone,
    // the transmitter the speech to it
    modemcellular::WireSpeech toRx, toTx;
    std::vector<int> ids;                       // carrier id of each channel on air

    if (n.ampsStation)
    {
        for (size_t k = 0; k < n.ampsStation->carriers().size(); k++)
        {
            if (n.ampsStation->carriers()[k].onAir) {
                ids.push_back(n.ampsStation->carrierId(k));
            }
        }
        for (size_t i = 0; i < n.ampsStation->channelCount() && i < n.speechSeen.size(); i++)
        {
            const modemamps::AmpsChannel::Speech s = n.ampsStation->channel(i).speech();
            CellularCallSpeech call;
            call.channel = traceChannel(n, i);
            call.phone = QString::fromStdString(s.number);
            call.call = s.call;
            call.live = s.live;
            call.rxRecent = s.rxRecent;
            call.txRecent = s.txRecent;
            call.rxCall = s.rxCall;
            call.txCall = s.txCall;
            call.limited = s.limited;
            reportCallSpeech(n, i, call, i < ids.size() ? ids[i] : -1, logLine, msg, toRx, toTx);
        }
        finishSpeech(n, msg, toRx, toTx);
        return;
    }

    modemnmt::NmtSystem *system = n.station->system();
    for (size_t k = 0; k < n.station->carriers().size(); k++)
    {
        if (n.station->carriers()[k].onAir) {
            ids.push_back(n.station->carrierId(k));
        }
    }

    for (size_t i = 0; i < system->channelCount() && i < n.speechSeen.size(); i++)
    {
        const modemnmt::NmtChannel& channel = system->channel(i);
        const modemnmt::NmtChannel::Speech s = channel.speech();
        CellularCallSpeech call;
        modemnmt::NmtSubscriber subscriber;
        subscriber.country = s.country;
        subscriber.number = s.number;
        call.channel = channel.config().channel;
        call.phone = numberText(subscriber);
        call.call = s.call;
        call.live = s.live;
        call.rxRecent = s.rxRecent;
        call.txRecent = s.txRecent;
        call.rxCall = s.rxCall;
        call.txCall = s.txCall;
        call.limited = s.limited;
        reportCallSpeech(n, i, call, i < ids.size() ? ids[i] : -1, logLine, msg, toRx, toTx);
    }
    // the destination of a call goes with the phone off the channels (after a while: it is noted
    // when the phone dials, before its channel shows the call)
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = n.callInfo.begin(); it != n.callInfo.end();)
    {
        bool onChannel = false;
        for (size_t i = 0; i < system->channelCount(); i++)
        {
            const modemnmt::NmtTransaction *t = system->channel(i).currentTransaction();
            onChannel = onChannel || (t && modemnmt::NmtCellularBridge::numberOf(t->subscriber) == it->first);
        }
        // a phone still paged on the calling channel (battery saving, queueing for a traffic channel)
        system->forEachTransaction([&onChannel, &it](const modemnmt::NmtTransaction& t) {
            onChannel = onChannel || modemnmt::NmtCellularBridge::numberOf(t.subscriber) == it->first;
        });
        if (!onChannel && now - it->second.since > 5000) {
            it = n.callInfo.erase(it);
        } else {
            ++it;
        }
    }
    finishSpeech(n, msg, toRx, toTx);
}

void CellularWorker::finishSpeech(Network& n, Cellular::MsgReportSpeech *msg, const modemcellular::WireSpeech& toRx,
    const modemcellular::WireSpeech& toTx)
{
    if (!toRx.carriers.empty())
    {
        sendTo(n.rx->channel, modemcellular::encodeSpeech(toRx));
        sendTo(n.tx->channel, modemcellular::encodeSpeech(toTx));
    }
    if (msg->m_calls.isEmpty() || !m_reports) {
        delete msg;
    } else {
        m_reports->push(msg);
    }
}

void CellularWorker::reportStatus(const Network& n)
{
    if (!m_reports || (!n.station && !n.ampsStation)) {
        return;
    }
    Cellular::MsgReportStatus *msg = Cellular::MsgReportStatus::create(n.id);
    if (n.ampsStation)
    {
        reportAmpsStatus(n, msg);
        carrierStates(n, *msg);
        m_reports->push(msg);
        return;
    }
    modemnmt::NmtSystem *system = running(n) ? n.station->system() : nullptr;

    if (system)
    {
        msg->m_onAir = true;
        msg->m_registered = static_cast<int>(system->registeredCount());
        msg->m_calls = n.cellular ? static_cast<int>(n.cellular->callCount()) : 0;
        msg->m_summary = QString("On the air: %1 registered, %2 calls, %3 s, %4 blocks missed")
            .arg(system->registeredCount())
            .arg(n.cellular ? n.cellular->callCount() : 0)
            .arg(n.station->samples() / modemnmt::NmtBaseStation::kAudioRate, 0, 'f', 0)
            .arg(n.gaps);
        if (n.keepUpPercent < kKeepUpLimit) {
            msg->m_summary += QString(", the receiver keeps up %1 %").arg(n.keepUpPercent);
        }
    }
    else if (!n.rx->haveSpan || !n.tx->haveSpan) {
        msg->m_summary = QString("Waiting for the %1").arg(!n.rx->haveSpan ? "receiver" : "transmitter");
    } else {
        msg->m_summary = n.offReason.isEmpty() ? QString("Off (see the log)") : "Off: " + n.offReason;
    }

    size_t onAir = 0;
    for (size_t i = 0; i < n.station->carriers().size(); i++)
    {
        const modemnmt::NmtCarrierStatus& c = n.station->carriers()[i];
        Cellular::MsgReportStatus::Carrier row;

        row.channel = c.config.channel;
        row.type = typeName(c.config.type);
        row.downlink = c.frequency.downlink;
        row.uplink = c.frequency.uplink;
        if (c.onAir && system && onAir < system->channelCount())
        {
            row.state = stateName(system->channel(onAir).state());
            if (system->channel(onAir).state() == NmtChannel::State::Idle)
            {
                // a free channel sends the indication of its type (NMT Doc 450-1 4.2.1, 900-1 4.3.2.1)
                row.free = true;
                switch (c.config.type)
                {
                case ChannelType::Cc:
                case ChannelType::Cca:
                case ChannelType::Ccb: row.state = "calling channel indication"; break;
                case ChannelType::Tc: row.state = "free traffic channel indication"; break;
                case ChannelType::AcTc: row.state = "access channel indication"; break;
                case ChannelType::CcTc: row.state = "combined CC/TC indication"; break;
                case ChannelType::Test: row.state = "test channel indication"; break;
                }
            }
            row.framesReceived = system->channel(onAir).framesReceived();
            if (const modemnmt::NmtTransaction *t = system->channel(onAir).currentTransaction()) {
                row.phone = numberText(t->subscriber);
            }
            row.rxLevel = onAir < n.levels.size() ? n.levels[onAir] : -100.0f;
            const int id = n.station->carrierId(i);
            const modemcellular::WireTxStatus& st = n.tx->txStatus;
            for (size_t k = 0; k < st.carriers.size(); k++)
            {
                if (st.carriers[k] == id)
                {
                    row.txFillMs = st.fill[k] / modemnmt::NmtBaseStation::kAudioRate * 1e3;
                    row.underruns = st.underruns[k];
                }
            }
            onAir++;
        }
        else
        {
            row.state = "off";
            for (const modemnmt::NmtPlanIssue& issue : c.issues) {
                if (issue.error) {
                    row.state = "off: " + QString::fromStdString(issue.text);
                }
            }
            for (const modemnmt::NmtPlanIssue& issue : c.streamIssues) {
                if (issue.error) {
                    row.state = "off: " + QString::fromStdString(issue.text);
                }
            }
        }
        msg->m_carriers.append(row);
    }

    // the phones heard, and the registered ones (also when not heard since the start)
    if (system)
    {
        std::map<std::string, Cellular::MsgReportStatus::Phone> phones = n.phones;

        system->forEachRegistered([&phones](const modemnmt::NmtSubscriber& subscriber) {
            Cellular::MsgReportStatus::Phone& phone = phones[modemnmt::NmtCellularBridge::numberOf(subscriber)];
            phone.number = numberText(subscriber);
            phone.registered = true;
        });
        for (const Cellular::MsgReportStatus::Carrier& c : msg->m_carriers)
        {
            if (!c.phone.isEmpty() && phones.count(c.phone.toStdString()) > 0)
            {
                // with the destination of its call when it has one
                const auto info = n.callInfo.find(c.phone.toStdString());
                phones[c.phone.toStdString()].state = info != n.callInfo.end()
                    ? QString("channel %1: %2: %3").arg(c.channel).arg(info->second.text).arg(c.state)
                    : QString("channel %1: %2").arg(c.channel).arg(c.state);
            }
        }
        // a call to a phone that is still on the calling channel: scheme B before the traffic channel
        system->forEachTransaction([&phones, &n](const modemnmt::NmtTransaction& t) {
            const char *step = nullptr;
            switch (t.ccPhase)
            {
            case modemnmt::NmtTransaction::CcPhase::Deferred: step = "B2 MS is called (waiting for its battery saving group)"; break;
            case modemnmt::NmtTransaction::CcPhase::Page: step = "B2 MS is called (2a)"; break;
            case modemnmt::NmtTransaction::CcPhase::Order: step = "B5 MTX sends channel order (2b)"; break;
            case modemnmt::NmtTransaction::CcPhase::Queue: step = "B5 queuing information (2f), waiting for a free TC"; break;
            case modemnmt::NmtTransaction::CcPhase::None: break;
            }
            if (!step) {
                return;
            }
            const std::string number = modemnmt::NmtCellularBridge::numberOf(t.subscriber);
            Cellular::MsgReportStatus::Phone& phone = phones[number];
            phone.number = QString::fromStdString(number);
            const auto info = n.callInfo.find(number);
            phone.state = QString("calling channel: %1%2").arg(info != n.callInfo.end() ? info->second.text + ": " : QString()).arg(step);
        });
        // a phone with messages in the queue is listed too (not heard yet, gone)
        for (const Network::QueuedSms& q : n.smsQueue) {
            phones[q.number].number = QString::fromStdString(q.number);
        }
        for (auto& p : phones)
        {
            Cellular::MsgReportStatus::Phone& phone = p.second;
            const auto info = m_known.find(knownKey(n, p.first));
            if (info != m_known.end())
            {
                phone.password = QString::fromStdString(info->second.password());
                phone.dialled = QString::fromStdString(modemnmt::NmtPhoneInfo::text(info->second.dialled(), false));
                phone.smsCentre = QString::fromStdString(modemnmt::NmtPhoneInfo::text(info->second.smsCentres(), true));
            }
            const auto held = m_held.find(p.first);
            phone.held = held != m_held.end() ? static_cast<int>(held->second.size()) : 0;
            const auto pending = n.pendingMwi.find(p.first);
            phone.pendingMwi = pending != n.pendingMwi.end() ? pending->second.flags : 0;
            phone.queued = static_cast<int>(std::count_if(n.smsQueue.begin(), n.smsQueue.end(),
                [&p](const Network::QueuedSms& q) { return q.number == p.first; }));
            phone.memoryFull = n.smsMemoryFull.count(p.first) > 0;
            msg->m_phones.append(phone);
        }
    }

    carrierStates(n, *msg);
    m_reports->push(msg);
}

// What each carrier on the air does now (as the Carriers table says it, with the phone), for the tables of
// the Cellular Rx and Tx channels: sent to them when one changed.
void CellularWorker::carrierStates(const Network& n, const Cellular::MsgReportStatus& msg)
{
    bool changed = false;

    for (int i = 0; i < msg.m_carriers.size(); i++)
    {
        const Cellular::MsgReportStatus::Carrier& row = msg.m_carriers[i];
        if (row.state.startsWith("off")) {
            continue;
        }
        const int id = n.ampsStation ? n.ampsStation->carrierId(static_cast<size_t>(i)) : n.station->carrierId(static_cast<size_t>(i));
        // The receiver of a free channel has its own words, after a tab: it listens for what a
        // mobile station may send there (an access, a call); nobody sends on a free AMPS voice channel
        QString text = row.phone.isEmpty() ? row.state : row.state + " " + row.phone;
        if (row.free)
        {
            text += row.carrierOff ? QString("\t") + modemcellular::WireNames::noCall() : QString("\tlistening");
        }
        const std::string state = text.toStdString();
        std::string& kept = m_carrierStates[id];
        changed = changed || kept != state;
        kept = state;
    }
    if (changed && running(n))
    {
        sendNames(*n.rx);
        sendNames(*n.tx);
    }
}

// The status of an AMPS network: the carriers with their mode and the state of the call on them,
// the registered phones
void CellularWorker::reportAmpsStatus(const Network& n, Cellular::MsgReportStatus *msg)
{
    modemamps::AmpsSystem *system = running(n) ? n.ampsStation->system() : nullptr;

    if (system)
    {
        msg->m_onAir = true;
        msg->m_registered = static_cast<int>(system->registeredCount());
        msg->m_calls = n.cellular ? static_cast<int>(n.cellular->callCount()) : 0;
        msg->m_summary = QString("On the air: %1 registered, %2 calls, %3 s, %4 blocks missed")
            .arg(system->registeredCount())
            .arg(n.cellular ? n.cellular->callCount() : 0)
            .arg(n.ampsStation->samples() / modemamps::AmpsBaseStation::kAudioRate, 0, 'f', 0)
            .arg(n.gaps);
        if (n.keepUpPercent < kKeepUpLimit) {
            msg->m_summary += QString(", the receiver keeps up %1 %").arg(n.keepUpPercent);
        }
    }
    else if (!n.rx->haveSpan || !n.tx->haveSpan) {
        msg->m_summary = QString("Waiting for the %1").arg(!n.rx->haveSpan ? "receiver" : "transmitter");
    } else {
        msg->m_summary = n.offReason.isEmpty() ? QString("Off (see the log)") : "Off: " + n.offReason;
    }

    const std::vector<modemamps::AmpsSystem::TransactionInfo> transactions =
        system ? system->transactions() : std::vector<modemamps::AmpsSystem::TransactionInfo>();
    size_t onAir = 0;
    for (size_t i = 0; i < n.ampsStation->carriers().size(); i++)
    {
        const modemamps::AmpsCarrierStatus& c = n.ampsStation->carriers()[i];
        Cellular::MsgReportStatus::Carrier row;

        row.channel = c.config.channel;
        row.type = modemamps::ampsTypeName(c.config.type);
        row.downlink = c.frequency.downlink;
        row.uplink = c.frequency.uplink;
        if (c.onAir && system)
        {
            const int index = static_cast<int>(onAir);
            // a voice channel has no carrier until a call is put on it (TIA/EIA-553-A 3.6.4: the
            // transmitter is turned off after a call), not off as a fault; the control channel
            // sends its overhead message train
            const modemamps::AmpsMode mode = system->mode(index);
            row.free = true;
            row.carrierOff = mode == modemamps::AmpsMode::Off;
            row.state = mode == modemamps::AmpsMode::Off ? QString("transmitter off")
                : mode == modemamps::AmpsMode::Control ? QString("overhead messages")
                : QString(modemamps::ampsModeName(mode));
            for (const modemamps::AmpsSystem::TransactionInfo& t : transactions)
            {
                if (t.channel == index)
                {
                    row.phone = QString::fromStdString(t.subscriber.number(system->config().variant));
                    row.state = modemamps::AmpsSystem::stateName(t.state);
                    row.free = false;
                    row.carrierOff = false;
                }
            }
            row.rxLevel = onAir < n.levels.size() ? n.levels[onAir] : -100.0f;
            const int id = n.ampsStation->carrierId(i);
            const modemcellular::WireTxStatus& st = n.tx->txStatus;
            for (size_t k = 0; k < st.carriers.size(); k++)
            {
                if (st.carriers[k] == id)
                {
                    row.txFillMs = st.fill[k] / modemamps::AmpsBaseStation::kAudioRate * 1e3;
                    row.underruns = st.underruns[k];
                }
            }
            onAir++;
        }
        else
        {
            row.state = "off";
            for (const modemamps::AmpsPlanIssue& issue : c.issues) {
                if (issue.error) {
                    row.state = "off: " + QString::fromStdString(issue.text);
                }
            }
            for (const modemamps::AmpsPlanIssue& issue : c.streamIssues) {
                if (issue.error) {
                    row.state = "off: " + QString::fromStdString(issue.text);
                }
            }
        }
        msg->m_carriers.append(row);
    }

    if (system)
    {
        const modemamps::AmpsVariant variant = system->config().variant;
        system->forEachRegistered([msg, variant, &n, &transactions, system](const modemamps::AmpsSubscriber& s) {
            Cellular::MsgReportStatus::Phone phone;
            phone.number = QString::fromStdString(s.number(variant));
            phone.registered = true;
            // a phone in a call: its channel, where the call goes (and why it failed), its state
            for (const modemamps::AmpsSystem::TransactionInfo& t : transactions)
            {
                if (t.subscriber.number(variant) != s.number(variant) || t.channel < 0) {
                    continue;
                }
                const auto info = n.callInfo.find(s.number(variant));
                const QString state = QString::fromLatin1(modemamps::AmpsSystem::stateName(t.state));
                const int channel = t.channel < static_cast<int>(system->config().channels.size())
                    ? system->config().channels[static_cast<size_t>(t.channel)].channel : t.channel;
                phone.state = info != n.callInfo.end() ? QString("channel %1: %2: %3").arg(channel).arg(info->second.text).arg(state)
                    : QString("channel %1: %2").arg(channel).arg(state);
                // heard now, at the level of its channel (was -100 dB: no level kept for AMPS phones)
                phone.channel = channel;
                phone.lastHeard = QDateTime::currentDateTime();
                phone.level = static_cast<size_t>(t.channel) < n.levels.size() ? n.levels[static_cast<size_t>(t.channel)] : -100.0f;
            }
            phone.esn = s.esn;
            const auto heard = n.ampsHeard.find(s.number(variant));
            if (phone.state.isEmpty() && heard != n.ampsHeard.end())
            {
                phone.lastHeard = heard->second;
                const auto level = n.ampsLevel.find(s.number(variant));
                if (level != n.ampsLevel.end())
                {
                    phone.level = level->second.first;
                    phone.channel = level->second.second;
                }
            }
            const auto signal = n.ampsSignal.find(s.number(variant));
            if (signal != n.ampsSignal.end()) {
                phone.signal = signal->second;
            }
            msg->m_phones.append(phone);
        });
    }
}
