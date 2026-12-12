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
#include <functional>

#include <QDebug>
#include <QRegularExpression>
#include <QUuid>

#include "channel/channelapi.h"
#include "device/deviceset.h"
#include "feature/featureset.h"
#include "maincore.h"
#include "pipes/messagepipes.h"
#include "pipes/objectpipe.h"
#include "util/messageendpoint.h"

#include "SWGDeviceState.h"
#include "SWGFeatureSettings.h"
#include "SWGFeatureReport.h"
#include "SWGCellularSettings.h"
#include "SWGCellularConsole.h"
#include "SWGCellularSip.h"
#include "SWGCellularDialRule.h"
#include "SWGCellularNetworkSettings.h"
#include "SWGCellularReport.h"
#include "SWGCellularNetworkReport.h"
#include "SWGCellularCarrierReport.h"
#include "SWGCellularPhoneReport.h"
#include "SWGCellularMobile.h"
#include "SWGCellularActions.h"
#include "SWGFeatureActions.h"

#include "ampsesn.h"
#include "cellularbook.h"
#include "cellularsmstext.h"
#include "cellularworker.h"
#include "cellular.h"

MESSAGE_CLASS_DEFINITION(Cellular::MsgConfigureCellular, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgStartStop, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgToRadio, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgReportLog, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgReportSip, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgReportSpeech, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgReportConsole, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgBookLearn, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgBookRecord, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgBookEdit, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgBookReplace, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgReportStatus, Message)
MESSAGE_CLASS_DEFINITION(Cellular::MsgAction, Message)

namespace
{
const char* const kActionNames[] = {"call", "hangup", "release", "sms", "mwi", "power", "move", "hold", "forget", "listen",
    "audit", "disabledtmf", "consoledial", "consoleanswer", "consolehangup", "consoledigit", "consoleflash", "consolesms",
    "flashinfo"};
}

bool Cellular::MsgAction::parse(const QString& name, Action& action)
{
    for (int i = 0; i < static_cast<int>(sizeof(kActionNames) / sizeof(kActionNames[0])); i++)
    {
        if (name.compare(kActionNames[i], Qt::CaseInsensitive) == 0)
        {
            action = static_cast<Action>(i);
            return true;
        }
    }
    return false;
}

const char* Cellular::MsgAction::name(Action action)
{
    return kActionNames[static_cast<int>(action)];
}

const char* const Cellular::m_featureIdURI = "sdrangel.feature.cellular";
const char* const Cellular::m_featureId = "Cellular";

namespace
{

const char* const kRxURI = "sdrangel.channel.cellularrx";
const char* const kTxURI = "sdrangel.channeltx.cellulartx";

SWGSDRangel::SWGCellularDialRule *dialRuleToApi(const CellularDialRule& r)
{
    SWGSDRangel::SWGCellularDialRule *a = new SWGSDRangel::SWGCellularDialRule();
    a->init();
    a->setMatch(r.m_match);
    *a->getPattern() = r.m_pattern;
    a->setMinLength(r.m_minLength);
    a->setMaxLength(r.m_maxLength);
    a->setDialStrip(r.m_dialStrip);
    *a->getDialAdd() = r.m_dialAdd;
    a->setCallerStrip(r.m_callerStrip);
    *a->getCallerAdd() = r.m_callerAdd;
    *a->getCallerSet() = r.m_callerSet;
    a->setTarget(r.m_target);
    a->setCause(r.m_cause);
    a->setEchoDelay(r.m_farEnd.m_echoDelayMs);
    a->setEchoLevel(r.m_farEnd.m_echoLevelDb);
    a->setEchoAnnounce(r.m_farEnd.m_echoAnnounce ? 1 : 0);
    a->setMusicSource(r.m_farEnd.m_musicSource);
    *a->getMusicFile() = r.m_farEnd.m_musicFile;
    *a->getMusicInput() = r.m_farEnd.m_musicInput;
    a->setMusicLevel(r.m_farEnd.m_musicLevelDb);
    a->setMusicLoop(r.m_farEnd.m_musicLoop ? 1 : 0);
    return a;
}

// a rule as the web API gives it; a field it leaves out (given false) keeps the value of a new rule
// (any number to an echo of 1 s, 0 dB; music looped)
CellularDialRule dialRuleFromApi(SWGSDRangel::SWGCellularDialRule& a, const std::function<bool(const char*)>& given)
{
    CellularDialRule r;
    const auto text = [](QString *s) { return s ? s->trimmed() : QString(); };
    if (given("match")) {
        r.m_match = std::max(0, std::min(static_cast<int>(CellularDialRule::MatchSmsCentre), a.getMatch()));
    }
    if (given("pattern")) {
        r.m_pattern = text(a.getPattern());
    }
    if (given("minLength")) {
        r.m_minLength = std::max(0, std::min(32, a.getMinLength()));
    }
    if (given("maxLength")) {
        r.m_maxLength = std::max(0, std::min(32, a.getMaxLength()));
    }
    if (given("dialStrip")) {
        r.m_dialStrip = std::max(0, std::min(32, a.getDialStrip()));
    }
    if (given("dialAdd")) {
        r.m_dialAdd = text(a.getDialAdd());
    }
    if (given("callerStrip")) {
        r.m_callerStrip = std::max(0, std::min(32, a.getCallerStrip()));
    }
    if (given("callerAdd")) {
        r.m_callerAdd = text(a.getCallerAdd());
    }
    if (given("callerSet")) {
        r.m_callerSet = text(a.getCallerSet());
    }
    if (given("target")) {
        r.m_target = std::max(0, std::min(static_cast<int>(CellularDialRule::TargetSip), a.getTarget()));
    }
    if (given("cause")) {
        r.m_cause = std::max(0, std::min(static_cast<int>(CellularDialRule::CauseOutOfOrder), a.getCause()));
    }
    if (given("echoDelay")) {
        r.m_farEnd.m_echoDelayMs = std::max(200, std::min(3000, a.getEchoDelay()));
    }
    if (given("echoLevel")) {
        r.m_farEnd.m_echoLevelDb = std::max(-30, std::min(0, a.getEchoLevel()));
    }
    if (given("echoAnnounce")) {
        r.m_farEnd.m_echoAnnounce = a.getEchoAnnounce() != 0;
    }
    if (given("musicSource")) {
        r.m_farEnd.m_musicSource = std::max(0, std::min(2, a.getMusicSource()));
    }
    if (given("musicFile")) {
        r.m_farEnd.m_musicFile = text(a.getMusicFile());
    }
    if (given("musicInput")) {
        r.m_farEnd.m_musicInput = text(a.getMusicInput());
    }
    if (given("musicLevel")) {
        r.m_farEnd.m_musicLevelDb = std::max(-30, std::min(0, a.getMusicLevel()));
    }
    if (given("musicLoop")) {
        r.m_farEnd.m_musicLoop = a.getMusicLoop() != 0;
    }
    return r;
}

// more networks or rules than the settings keep: refused (a preset or a restart would lose the rest)
bool withinLimits(SWGSDRangel::SWGCellularSettings *s, const QStringList& keys, QString& errorMessage)
{
    if (!s || !keys.contains("networks") || !s->getNetworks()) {
        return true;
    }
    if (s->getNetworks()->size() > CellularSettings::kMaxNetworks)
    {
        errorMessage = QString("At most %1 networks").arg(CellularSettings::kMaxNetworks);
        return false;
    }
    for (SWGSDRangel::SWGCellularNetworkSettings *n : *s->getNetworks())
    {
        if (n && n->getDialplan() && n->getDialplan()->size() > CellularNetworkSettings::kMaxRules)
        {
            errorMessage = QString("At most %1 rules in the dialplan of a network").arg(CellularNetworkSettings::kMaxRules);
            return false;
        }
    }
    return true;
}

} // namespace

Cellular::Cellular(WebAPIAdapterInterface *webAPIAdapterInterface) :
    Feature(m_featureIdURI, webAPIAdapterInterface),
    m_thread(nullptr),
    m_worker(nullptr),
    m_running(false)
{
    setObjectName(m_featureId);
    m_state = StIdle;
    m_errorMessage = "Cellular error";
    m_retry.setInterval(2000);
    connect(&m_retry, &QTimer::timeout, this, &Cellular::retryWaiting);
}

Cellular::~Cellular()
{
    stop();
}

// the settings with the book of phones as it is now
QByteArray Cellular::serialize() const
{
    CellularSettings settings;
    {
        QMutexLocker locker(&m_settingsMutex);
        settings = m_settings;
    }
    {
        QMutexLocker locker(&m_bookMutex);
        settings.m_book = CellularBook::toBytes(m_book);
    }
    return settings.serialize();
}

void Cellular::sendBookRecord(const modemnmt::NmtPhoneRecord& record, bool removed)
{
    if (getMessageQueueToGUI()) {
        getMessageQueueToGUI()->push(MsgBookRecord::create(record, removed));
    }
    sendSmsCentres();
}

// the worker answers each phone's own SMS centre
void Cellular::sendConsole()
{
    if (!m_running || !m_worker) {
        return;
    }
    CellularConsole console;
    {
        QMutexLocker locker(&m_settingsMutex);
        console = m_settings.m_console;
    }
    m_worker->getInputMessageQueue()->push(CellularWorker::MsgConsole::create(console));
}

void Cellular::sendSip()
{
    if (!m_running || !m_worker) {
        return;
    }
    CellularSip sip;
    {
        QMutexLocker locker(&m_settingsMutex);
        sip = m_settings.m_sip;
    }
    m_worker->getInputMessageQueue()->push(CellularWorker::MsgSip::create(sip));
}

void Cellular::sendSmsCentres()
{
    if (!m_running || !m_worker) {
        return;
    }
    CellularWorker::MsgSmsCentres *msg = CellularWorker::MsgSmsCentres::create();
    {
        QMutexLocker locker(&m_bookMutex);
        for (const modemnmt::NmtPhoneRecord *r : m_book.all())
        {
            const std::string& centre = r->value(modemnmt::NmtPhoneRecord::SmsCentre);
            if (!centre.empty()) {
                msg->m_centres[std::make_pair(static_cast<int>(r->system), r->number)] = centre;
            }
        }
    }
    m_worker->getInputMessageQueue()->push(msg);
}

// the names of the networks: renaming does not start a network again
void Cellular::sendNames()
{
    if (!m_running || !m_worker) {
        return;
    }
    CellularWorker::MsgNames *msg = CellularWorker::MsgNames::create();
    {
        QMutexLocker locker(&m_settingsMutex);
        for (const CellularNetworkSettings& n : m_settings.m_networks) {
            msg->m_names[n.m_id] = n.m_name;
        }
    }
    m_worker->getInputMessageQueue()->push(msg);
}

bool Cellular::deserialize(const QByteArray& data)
{
    bool ok;
    {
        QMutexLocker locker(&m_settingsMutex);
        ok = m_settings.deserialize(data);
    }
    // the book of the settings replaces the one there was
    {
        QMutexLocker locker(&m_bookMutex);
        m_book = modemnmt::NmtPhoneBook();
        CellularBook::fromBytes(m_settings.m_book, m_book);
    }
    sendSmsCentres();
    applyLogFile();

    if (m_guiMessageQueue) {
        m_guiMessageQueue->push(MsgConfigureCellular::create(m_settings));
    }
    restartNetworks(false);
    applyNetworks();
    sendNames();
    return ok;
}

// the networks that run start again with the settings as they are now: all of them, or the ones
// whose settings changed (the others go on)
void Cellular::restartNetworks(bool all)
{
    if (!m_running) {
        return;
    }

    std::vector<int> restarting;
    for (const auto& a : m_active)
    {
        const CellularNetworkSettings *n = m_settings.network(a.first);

        if (all || (n && !a.second.settings.sameNetwork(*n))) {
            restarting.push_back(a.first);
        }
    }
    for (int id : restarting)
    {
        stopNetwork(id);
        report(id, all ? "stopped: settings replaced" : "stopped: settings changed");
    }
}

int Cellular::webapiRun(bool run, SWGSDRangel::SWGDeviceState& response, QString& errorMessage)
{
    (void) errorMessage;
    getFeatureStateStr(*response.getState());
    getInputMessageQueue()->push(MsgStartStop::create(run));
    return 202;
}

void Cellular::report(int network, const QString& text)
{
    qInfo().noquote() << QString("Cellular: network %1: %2").arg(network).arg(text);
    // what keeps a network off or may trouble it has the badge of a warning, and is an event of
    // the Message Center
    const MsgReportLog::Kind kind = (text.startsWith("error:") || text.startsWith("warning:")) ? MsgReportLog::Warning
        : (text.startsWith("started") || text == "stopped") ? MsgReportLog::Network : MsgReportLog::Event;
    writeLog(network, text, kind);
    publishEvent(network, text, kind);
    if (getMessageQueueToGUI()) {
        getMessageQueueToGUI()->push(MsgReportLog::create(network, text, kind));
    }
}

QString Cellular::MsgReportLog::kindName(Kind kind)
{
    static const char *const names[] = {"", "FRAME", "CALL", "SMS", "IND", "PWR", "PHONE", "TONE", "NET", "WARN"};

    return (kind >= Event && kind <= Warning) ? QString(names[kind]) : QString();
}

void Cellular::writeLog(int network, const QString& text, MsgReportLog::Kind kind)
{
    if (!m_logFile.isOpen()) {
        return;
    }
    QString name;
    if (network)
    {
        QMutexLocker locker(&m_settingsMutex);
        const CellularNetworkSettings *n = m_settings.network(network);
        name = n ? n->m_name : QString("network %1").arg(network);
    }
    m_logFile.write(QDateTime::currentDateTime(), name, MsgReportLog::kindName(kind), text);
}

// What happens on the networks, for the Message Center (the "messages" pipe): the calls, the phones
// that register or go, the indicators, the state of the networks and the warnings, each as a record
// its rules can act on (a command, a file, a mark): the protocol is the system (nmt, amps, tacs,
// jtacs), the type the kind (call, phone, indicator, network, warning), the address the phone the
// line names, the text the log line. Frames, tones and the speech figures are not sent. Nothing is
// built when no Message Center listens.
void Cellular::publishEvent(int network, const QString& text, MsgReportLog::Kind kind)
{
    const char *type = nullptr;
    switch (kind)
    {
    case MsgReportLog::Call: type = "call"; break;
    case MsgReportLog::Phone: type = "phone"; break;
    case MsgReportLog::Mwi: type = "indicator"; break;
    case MsgReportLog::Network: type = "network"; break;
    case MsgReportLog::Warning: type = "warning"; break;
    default: return;
    }
    // the meters' lines and the 10 s state lines are no events
    if (text.contains(" speech of ") || text.contains(" speech from the phone") || text.contains(" s on the air, ")
        || text.startsWith("dialplan rule ")) {
        return;
    }
    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(this, MessageRecord::m_pipeName, pipes);
    if (pipes.isEmpty()) {
        return;
    }
    MessageRecord record;
    record.m_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    record.m_timestamp = QDateTime::currentMSecsSinceEpoch();
    record.m_direction = MessageRecord::DirectionRX;
    record.m_kind = MessageRecord::KindMessage;
    record.m_mode = "event";
    record.m_msgType = type;
    record.m_text = text;
    record.m_quality = MessageRecord::QualityNone;
    record.m_protocol = "cellular";
    record.m_channel = "Cellular";
    {
        QMutexLocker locker(&m_settingsMutex);
        if (const CellularNetworkSettings *n = m_settings.network(network))
        {
            static const char *const systems[] = {"nmt", "nmt", "amps", "tacs", "jtacs"};
            record.m_protocol = systems[std::max(0, std::min(4, n->m_system))];
            record.m_channel = QString("Cellular %1").arg(n->m_name);
            record.m_protocolData.insert("network", n->m_name);
        }
    }
    // the phone of the line: its first number of 7 (NMT) or 10 (AMPS) digits
    static const QRegularExpression number("(?<![0-9])([0-9]{10}|[0-9]{7})(?![0-9])");
    const QRegularExpressionMatch m = number.match(text);
    if (m.hasMatch()) {
        record.m_address = m.captured(1);
    }
    record.m_protocolData.insert("event_kind", type);
    for (const auto& pipe : pipes)
    {
        MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);
        if (messageQueue) {
            messageQueue->push(MainCore::MsgMessageRecord::create(this, record));
        }
    }
}

// A network on the air is an endpoint of the Message Center: a receiver named as the channel of
// its records, with the protocol of its system and the fields its records carry. Registered when
// the network comes on the air, its status every 5 s (a Message Center started later learns it,
// one that hears nothing sets it offline), unregistered when the network goes off.
void Cellular::announce(const MsgReportStatus& report)
{
    const int id = report.m_network;
    const auto known = m_announced.find(id);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    if (!report.m_onAir)
    {
        if (known != m_announced.end()) {
            unannounce(id);
        }
        return;
    }
    if (known != m_announced.end() && now - known->second.at < 5000) {
        return;
    }
    MessageEndpoint endpoint;
    {
        QMutexLocker locker(&m_settingsMutex);
        const CellularNetworkSettings *n = m_settings.network(id);
        if (!n) {
            return;
        }
        static const char *const systems[] = {"nmt", "nmt", "amps", "tacs", "jtacs"};
        endpoint.m_channel = QString("Cellular %1").arg(n->m_name);
        endpoint.m_protocols = QStringList{systems[std::max(0, std::min(4, n->m_system))]};
    }
    // a network renamed while on the air: the old name leaves
    if (known != m_announced.end() && known->second.channel != endpoint.m_channel) {
        unannounce(id);
    }
    const bool first = m_announced.find(id) == m_announced.end();
    endpoint.m_role = MessageEndpoint::Receiver;
    endpoint.m_status = report.m_calls > 0 ? MessageEndpoint::Busy : MessageEndpoint::Idle;
    endpoint.m_lastSeen = now;
    endpoint.m_capabilities.insert("registered", report.m_registered);
    endpoint.m_capabilities.insert("calls", report.m_calls);
    for (const QString& protocol : endpoint.m_protocols)
    {
        endpoint.m_fields.append(QVariantMap{{"key", "network"}, {"name", "Network"}, {"protocol", protocol}, {"type", "text"}});
        endpoint.m_fields.append(QVariantMap{{"key", "event_kind"}, {"name", "Kind of event"}, {"protocol", protocol},
            {"type", "list"}, {"values", QStringList{"call", "phone", "indicator", "network", "warning"}}});
    }
    m_announced[id] = Announced{endpoint.m_channel, now};
    publishRecord(MessageEndpoint::toRecord(endpoint, first ? "register" : "status"));
}

void Cellular::unannounce(int network)
{
    for (auto it = m_announced.begin(); it != m_announced.end(); )
    {
        if (network >= 0 && it->first != network)
        {
            ++it;
            continue;
        }
        MessageEndpoint endpoint;
        endpoint.m_channel = it->second.channel;
        endpoint.m_role = MessageEndpoint::Receiver;
        endpoint.m_status = MessageEndpoint::Offline;
        endpoint.m_lastSeen = QDateTime::currentMSecsSinceEpoch();
        publishRecord(MessageEndpoint::toRecord(endpoint, "unregister"));
        it = m_announced.erase(it);
    }
}

void Cellular::publishRecord(const MessageRecord& record)
{
    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(this, MessageRecord::m_pipeName, pipes);

    for (const auto& pipe : pipes)
    {
        MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);
        if (messageQueue) {
            messageQueue->push(MainCore::MsgMessageRecord::create(this, record));
        }
    }
}

void Cellular::applyLogFile()
{
    bool enabled;
    QString filename;
    {
        QMutexLocker locker(&m_settingsMutex);
        enabled = m_settings.m_logEnabled;
        filename = m_settings.m_logFilename;
    }
    if (!enabled || filename.isEmpty())
    {
        m_logFile.close();
        return;
    }
    if (m_logFile.isOpen() && m_logFile.filename() == filename) {
        return;
    }
    if (!m_logFile.open(filename)) {
        report(0, QString("warning: cannot open the log file %1").arg(filename));
    }
}

ChannelAPI *Cellular::findRadio(int deviceSetIndex, bool tx, QString& error)
{
    const QString uri = tx ? kTxURI : kRxURI;
    std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();

    if (deviceSetIndex < 0 || deviceSetIndex >= static_cast<int>(deviceSets.size()))
    {
        error = QString("there is no device set %1").arg(deviceSetIndex);
        return nullptr;
    }
    DeviceSet *deviceSet = deviceSets[static_cast<size_t>(deviceSetIndex)];
    const QString name = uri == kRxURI ? "Cellular Rx" : "Cellular Tx";
    ChannelAPI *found = nullptr;
    int count = 0;

    // one channel carries all the carriers of the device: with more, which one is meant is a guess
    for (int i = 0; i < deviceSet->getNumberOfChannels(); i++)
    {
        ChannelAPI *channel = deviceSet->getChannelAt(i);

        if (channel && channel->getURI() == uri)
        {
            found = found ? found : channel;
            count++;
        }
    }
    if (count > 1)
    {
        error = QString("device set %1 has %2 %3 channels, it needs exactly one").arg(deviceSetIndex).arg(count).arg(name);
        return nullptr;
    }
    if (!found) {
        error = QString("device set %1 has no %2 channel").arg(deviceSetIndex).arg(name);
    }
    return found;
}

bool Cellular::usesRadio(const ChannelAPI *channel) const
{
    for (const auto& a : m_active)
    {
        if (a.second.rx == channel || a.second.tx == channel) {
            return true;
        }
    }
    return false;
}

// A Cellular Rx or Cellular Tx channel takes its carriers from one tester: another Cellular feature
// that has networks on it keeps it (each feature on its own device sets). Its index, -1 for none.
int Cellular::otherUserOf(const ChannelAPI *channel) const
{
    for (FeatureSet *featureSet : MainCore::instance()->getFeatureeSets())
    {
        for (int i = 0; i < featureSet->getNumberOfFeatures(); i++)
        {
            const Cellular *other = qobject_cast<const Cellular*>(featureSet->getFeatureAt(i));

            if (other && other != this && other->usesRadio(channel)) {
                return i;
            }
        }
    }
    return -1;
}

// the pipe of what the radio sends us, registered with its first network
MessageQueue *Cellular::usePipe(ChannelAPI *channel)
{
    Pipe& p = m_pipes[channel];

    if (!p.pipe)
    {
        p.pipe = MainCore::instance()->getMessagePipes().registerProducerToConsumer(channel, this, "cellular");
        connect(p.pipe, SIGNAL(toBeDeleted(int, QObject*)), this, SLOT(handlePipeToBeDeleted(int, QObject*)));
    }
    p.users++;
    return qobject_cast<MessageQueue*>(p.pipe->m_element);
}

// and unregistered with its last
void Cellular::releasePipe(ChannelAPI *channel)
{
    auto it = m_pipes.find(channel);

    if (it == m_pipes.end() || --it->second.users > 0) {
        return;
    }
    disconnect(it->second.pipe, SIGNAL(toBeDeleted(int, QObject*)), this, SLOT(handlePipeToBeDeleted(int, QObject*)));
    MainCore::instance()->getMessagePipes().unregisterProducerToConsumer(channel, this, "cellular");
    m_pipes.erase(it);
}

void Cellular::start()
{
    if (m_running) {
        return;
    }
    m_thread = new QThread();
    m_thread->setObjectName("Cellular");
    m_worker = new CellularWorker(getInputMessageQueue(), this,
        static_cast<uint32_t>(m_settings.m_leadMs * modemnmt::NmtBaseStation::kAudioRate / 1000.0));
    m_worker->moveToThread(m_thread);
    m_thread->start();
    m_running = true;
    sendSmsCentres();
    sendConsole();
    sendSip();
    setState(StRunning);
    report(0, QString("started, transmit lead %1 ms").arg(m_settings.m_leadMs));
    applyNetworks();
}

void Cellular::stop()
{
    if (!m_running) {
        return;
    }
    QMetaObject::invokeMethod(m_worker, "removeAll", Qt::BlockingQueuedConnection);
    m_thread->quit();
    m_thread->wait();
    delete m_worker;
    m_worker = nullptr;
    delete m_thread;
    m_thread = nullptr;

    for (auto& a : m_active)
    {
        releasePipe(a.second.rx);
        releasePipe(a.second.tx);
    }
    m_active.clear();
    m_waiting.clear();
    m_retry.stop();
    dropReport(-1);
    unannounce(-1);
    m_running = false;
    // the SIP connection went with the worker: the button grey
    {
        QMutexLocker locker(&m_reportMutex);
        m_sipHealth = 0;
        m_sipCalls = 0;
    }
    if (getMessageQueueToGUI()) {
        getMessageQueueToGUI()->push(MsgReportSip::create(0, 0, QString()));
    }
    setState(StIdle);
    report(0, "stopped");
}

void Cellular::refuse(int network, const QString& reason, bool again)
{
    if (again)
    {
        const auto it = m_waiting.find(network);
        const bool said = it != m_waiting.end() && it->second == reason;

        m_waiting[network] = reason;
        if (!m_retry.isActive()) {
            m_retry.start();
        }
        if (said) {     // tried again with the same answer: it is said once
            return;
        }
    }
    else
    {
        m_waiting.erase(network);
    }
    report(network, "error: " + reason);
    MsgReportStatus *status = MsgReportStatus::create(network);
    status->m_summary = "Off: " + reason;
    keepReport(*status);
    if (getMessageQueueToGUI()) {
        getMessageQueueToGUI()->push(status);
    } else {
        delete status;
    }
}

void Cellular::startNetwork(const CellularNetworkSettings& network)
{
    modemnmt::NmtNetworkConfig config;
    modemamps::AmpsNetworkConfig ampsConfig;
    QString error;

    if (network.isAmpsFamily() ? !network.ampsNetworkConfig(ampsConfig, error) : !network.networkConfig(config, error))
    {
        refuse(network.m_id, "carriers: " + error);
        return;
    }
    ChannelAPI *rx = findRadio(network.m_rxDeviceSetIndex, false, error);
    ChannelAPI *tx = rx ? findRadio(network.m_txDeviceSetIndex, true, error) : nullptr;
    if (!rx || !tx)
    {
        refuse(network.m_id, error, true);
        return;
    }
    const int rxUser = otherUserOf(rx);
    const int txUser = rxUser < 0 ? otherUserOf(tx) : -1;
    if (rxUser >= 0 || txUser >= 0)
    {
        refuse(network.m_id, QString("the %1 channel of device set %2 serves the Cellular feature F:%3: a second "
            "tester needs its own device sets").arg(rxUser >= 0 ? "Cellular Rx" : "Cellular Tx")
            .arg(rxUser >= 0 ? network.m_rxDeviceSetIndex : network.m_txDeviceSetIndex).arg(rxUser >= 0 ? rxUser : txUser), true);
        return;
    }
    m_waiting.erase(network.m_id);

    CellularWorker::MsgAddNetwork *msg = CellularWorker::MsgAddNetwork::create();
    msg->m_id = network.m_id;
    msg->m_name = network.m_name;
    msg->m_config = config;
    msg->m_ampsFamily = network.isAmpsFamily();
    msg->m_ampsConfig = ampsConfig;
    msg->m_dialplan = network.m_dialplan;
    msg->m_callLimitS = network.m_callLimitS;
    msg->m_smsCodepage = network.m_smsCodepage;
    msg->m_smsRetryS = network.m_smsRetryS;
    msg->m_smsKeepS = network.m_smsKeepS;
    msg->m_callWaiting = network.m_callWaiting;
    msg->m_rxChannel = rx;
    msg->m_rxPipe = usePipe(rx);
    msg->m_txChannel = tx;
    msg->m_txPipe = usePipe(tx);
    m_worker->getInputMessageQueue()->push(msg);

    Active& a = m_active[network.m_id];
    a.settings = network;
    a.rx = rx;
    a.tx = tx;
}

void Cellular::stopNetwork(int id)
{
    auto it = m_active.find(id);

    if (it == m_active.end()) {
        return;
    }
    QMetaObject::invokeMethod(m_worker, "removeNetwork", Qt::BlockingQueuedConnection, Q_ARG(int, id));
    releasePipe(it->second.rx);
    releasePipe(it->second.tx);
    m_active.erase(it);
    dropReport(id);
    unannounce(id);
}

void Cellular::keepReport(const MsgReportStatus& report)
{
    QMutexLocker locker(&m_reportMutex);
    m_reports[report.m_network].reset(report.clone());
}

void Cellular::dropReport(int network)
{
    QMutexLocker locker(&m_reportMutex);

    if (network < 0) {
        m_reports.clear();
    } else {
        m_reports.erase(network);
    }
}

// the networks that are on and the ones that run come to agree
void Cellular::applyNetworks()
{
    if (!m_running) {
        return;
    }

    std::vector<int> stopping;
    for (const auto& a : m_active)
    {
        const CellularNetworkSettings *n = m_settings.network(a.first);

        if (!n || !n->m_enabled) {
            stopping.push_back(a.first);
        }
    }
    for (int id : stopping) {
        stopNetwork(id);
    }
    {
        // the state of a network that was refused goes with it: it is tried again, or it is gone
        QMutexLocker locker(&m_reportMutex);
        for (auto it = m_reports.begin(); it != m_reports.end();) {
            it = m_active.find(it->first) == m_active.end() ? m_reports.erase(it) : std::next(it);
        }
    }
    m_waiting.clear();      // the settings changed: a reason that stays is said anew
    for (const CellularNetworkSettings& n : m_settings.m_networks)
    {
        if (n.m_enabled && m_active.find(n.m_id) == m_active.end()) {
            startNetwork(n);
        }
    }
    if (m_waiting.empty()) {
        m_retry.stop();
    }
    // a network that runs takes a changed dialplan as it goes (no restart)
    for (auto& a : m_active)
    {
        const CellularNetworkSettings *n = m_settings.network(a.first);

        if (n && (n->m_dialplan != a.second.settings.m_dialplan || n->m_callLimitS != a.second.settings.m_callLimitS))
        {
            a.second.settings.m_dialplan = n->m_dialplan;
            a.second.settings.m_callLimitS = n->m_callLimitS;
            CellularWorker::MsgDialplan *msg = CellularWorker::MsgDialplan::create();
            msg->m_id = n->m_id;
            msg->m_dialplan = n->m_dialplan;
            msg->m_callLimitS = n->m_callLimitS;
            m_worker->getInputMessageQueue()->push(msg);
        }
    }
}

// The networks that wait for their radio are tried again: the channel may be there now, or free.
void Cellular::retryWaiting()
{
    if (!m_running)
    {
        m_retry.stop();
        return;
    }
    const std::map<int, QString> waiting = m_waiting;   // startNetwork changes the list

    for (const auto& w : waiting)
    {
        const CellularNetworkSettings *n = m_settings.network(w.first);

        if (!n || !n->m_enabled || m_active.find(w.first) != m_active.end()) {
            m_waiting.erase(w.first);
        } else {
            startNetwork(*n);
        }
    }
    if (m_waiting.empty()) {
        m_retry.stop();
    }
}

void Cellular::handlePipeToBeDeleted(int reason, QObject *object)
{
    // reason 0: the producer (a radio) goes away: the networks on it stop
    if (reason != 0 || !m_running) {
        return;
    }
    ChannelAPI *gone = nullptr;
    for (const auto& p : m_pipes)
    {
        if (p.first == object) {
            gone = p.first;
        }
    }
    if (!gone) {
        return;
    }
    // the channel is half destroyed: the worker must not send to it any more, and its pipe is
    // gone with it (nothing to unregister)
    QMetaObject::invokeMethod(m_worker, "radioGone", Qt::BlockingQueuedConnection,
        Q_ARG(qulonglong, static_cast<qulonglong>(reinterpret_cast<quintptr>(gone))));
    m_pipes.erase(gone);

    std::vector<int> stopping;
    for (const auto& a : m_active)
    {
        if (a.second.rx == gone || a.second.tx == gone) {
            stopping.push_back(a.first);
        }
    }
    for (int id : stopping)
    {
        stopNetwork(id);
        report(id, "stopped: its radio channel was removed");
        // it waits for a channel in its device set (not tried here: the channel is going still)
        m_waiting[id] = QString();
    }
    if (!m_waiting.empty() && !m_retry.isActive()) {
        m_retry.start();
    }
}

bool Cellular::handleMessage(const Message& cmd)
{
    if (MsgConfigureCellular::match(cmd))
    {
        const MsgConfigureCellular& cfg = static_cast<const MsgConfigureCellular&>(cmd);
        {
            QMutexLocker locker(&m_settingsMutex);
            m_settings = cfg.getSettings();
            m_settings.setRollupState(nullptr);
        }
        applyLogFile();
        restartNetworks(cfg.getRestart() == MsgConfigureCellular::Restart::All);
        applyNetworks();
        sendNames();
        sendConsole();
        sendSip();
        return true;
    }
    else if (MsgStartStop::match(cmd))
    {
        if (static_cast<const MsgStartStop&>(cmd).getStartStop()) {
            start();
        } else {
            stop();
        }
        return true;
    }
    else if (MsgToRadio::match(cmd))
    {
        // only to a radio that is in use: a channel that was removed is no longer in m_pipes
        const MsgToRadio& msg = static_cast<const MsgToRadio&>(cmd);

        if (m_pipes.find(msg.getChannel()) != m_pipes.end()) {
            msg.getChannel()->getInputMessageQueue()->push(MainCore::MsgPacket::create(msg.getSource(), msg.getPacket()));
        }
        return true;
    }
    else if (MsgBookLearn::match(cmd))
    {
        // what the worker learned of a phone, into the book
        const MsgBookLearn& learn = static_cast<const MsgBookLearn&>(cmd);
        modemnmt::NmtPhoneRecord record;
        bool changed = false;
        {
            QMutexLocker locker(&m_bookMutex);
            switch (learn.m_kind)
            {
            case MsgBookLearn::Password:
                changed = m_book.learnPassword(learn.m_system, learn.m_number, learn.m_value);
                break;
            case MsgBookLearn::Dialled:
                changed = m_book.learnDialled(learn.m_system, learn.m_number, learn.m_value, learn.m_y1, learn.m_area);
                break;
            case MsgBookLearn::SmsCentre:
                changed = m_book.learnSmsCentre(learn.m_system, learn.m_number, learn.m_value, learn.m_y1, learn.m_area);
                break;
            case MsgBookLearn::Area:
                changed = m_book.learnArea(learn.m_system, learn.m_number, learn.m_y1, learn.m_area);
                break;
            }
            if (changed) {
                record = *m_book.find(learn.m_system, learn.m_number);
            }
        }
        if (changed) {
            sendBookRecord(record);
        }
        return true;
    }
    else if (MsgBookEdit::match(cmd))
    {
        // the user's value of a field, or forget the phone; the GUI gets the record as it is then
        const MsgBookEdit& edit = static_cast<const MsgBookEdit&>(cmd);
        modemnmt::NmtPhoneRecord record;
        bool removed = false;
        {
            QMutexLocker locker(&m_bookMutex);
            if (edit.m_field < 0)
            {
                record.system = edit.m_system;
                record.number = edit.m_number;
                removed = m_book.forget(edit.m_system, edit.m_number);
            }
            else
            {
                m_book.edit(edit.m_system, edit.m_number, static_cast<modemnmt::NmtPhoneRecord::Field>(edit.m_field), edit.m_value);
                record = *m_book.find(edit.m_system, edit.m_number);
            }
        }
        sendBookRecord(record, removed || edit.m_field < 0);
        return true;
    }
    else if (MsgBookReplace::match(cmd))
    {
        const MsgBookReplace& replace = static_cast<const MsgBookReplace&>(cmd);
        std::vector<modemnmt::NmtPhoneRecord> records;
        {
            QMutexLocker locker(&m_bookMutex);
            if (!replace.m_bytes.isNull())
            {
                m_book = modemnmt::NmtPhoneBook();
                CellularBook::fromBytes(replace.m_bytes, m_book);
            }
            const std::vector<const modemnmt::NmtPhoneRecord*> all = m_book.all();
            records.resize(all.size());
            std::transform(all.begin(), all.end(), records.begin(), [](const modemnmt::NmtPhoneRecord *r) { return *r; });
        }
        if (getMessageQueueToGUI())
        {
            for (const modemnmt::NmtPhoneRecord& r : records) {
                getMessageQueueToGUI()->push(MsgBookRecord::create(r, false));
            }
        }
        sendSmsCentres();
        return true;
    }
    else if (MsgReportLog::match(cmd))
    {
        // from the worker, into the file and on to the GUI
        const MsgReportLog& report = static_cast<const MsgReportLog&>(cmd);
        writeLog(report.getNetwork(), report.getText(), report.getKind());
        publishEvent(report.getNetwork(), report.getText(), report.getKind());
        // the SIP connection's state, for the report
        static const QRegularExpression sipState("^SIP: (listening on|registering at|registered at|not registered|no server|off)");
        if (report.getNetwork() == 0 && sipState.match(report.getText()).hasMatch())
        {
            QMutexLocker locker(&m_reportMutex);
            m_sipStatus = report.getText().mid(5);
        }
        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(MsgReportLog::create(report.getNetwork(), report.getText(), report.getKind()));
        }
        return true;
    }
    else if (MsgReportSip::match(cmd))
    {
        // the SIP connection's health, calls and state: for the report and the SIP button
        const MsgReportSip& report = static_cast<const MsgReportSip&>(cmd);
        {
            QMutexLocker locker(&m_reportMutex);
            m_sipHealth = report.getHealth();
            m_sipCalls = report.getCalls();
            if (!report.getStatus().isEmpty()) {
                m_sipStatus = report.getStatus();
            }
        }
        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(MsgReportSip::create(report.getHealth(), report.getCalls(), report.getStatus()));
        }
        return true;
    }
    else if (MsgReportConsole::match(cmd))
    {
        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(static_cast<const MsgReportConsole&>(cmd).clone());
        }
        return true;
    }
    else if (MainCore::MsgMessageRecord::match(cmd))
    {
        // a short message of the worker: on the "messages" pipe of this feature, to the Message Center
        const MessageRecord& record = static_cast<const MainCore::MsgMessageRecord&>(cmd).getRecord();
        QList<ObjectPipe*> pipes;
        MainCore::instance()->getMessagePipes().getMessagePipes(this, MessageRecord::m_pipeName, pipes);

        for (const auto& pipe : pipes)
        {
            MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);
            if (messageQueue) {
                messageQueue->push(MainCore::MsgMessageRecord::create(this, record));
            }
        }
        return true;
    }
    else if (MsgReportSpeech::match(cmd))
    {
        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(static_cast<const MsgReportSpeech&>(cmd).clone());
        }
        return true;
    }
    else if (MsgReportStatus::match(cmd))
    {
        const MsgReportStatus& report = static_cast<const MsgReportStatus&>(cmd);

        if (m_active.find(report.m_network) != m_active.end()) {
            keepReport(report);
        }
        announce(report);
        // the phones the network heard go into the book (kept until forgotten), with their last sighting
        if (const CellularNetworkSettings *network = m_settings.network(report.m_network))
        {
            std::vector<modemnmt::NmtPhoneRecord> changed;
            {
                QMutexLocker locker(&m_bookMutex);
                for (const MsgReportStatus::Phone& p : report.m_phones)
                {
                    const std::string number = p.number.toStdString();
                    bool learned = p.lastHeard.isValid()
                        && m_book.learnSeen(network->standard(), number, p.lastHeard.toMSecsSinceEpoch(), network->m_name.toStdString());
                    learned = m_book.learnEsn(network->standard(), number, p.esn) || learned;    // AMPS family
                    if (learned) {
                        changed.push_back(*m_book.find(network->standard(), number));
                    }
                }
            }
            for (const modemnmt::NmtPhoneRecord& record : changed) {
                sendBookRecord(record);
            }
        }
        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(report.clone());
        }
        return true;
    }
    else if (MsgAction::match(cmd))
    {
        const MsgAction& action = static_cast<const MsgAction&>(cmd);

        // the book is the feature's: no network has to run for it
        if (action.getAction() == MsgAction::Forget)
        {
            const CellularNetworkSettings *network = m_settings.network(action.getNetwork());
            const modemcellular::Standard system = network ? network->standard() : modemcellular::Standard::Nmt450;
            modemnmt::NmtPhoneRecord record;
            record.system = system;
            record.number = action.getNumber().toStdString();
            bool removed;
            {
                QMutexLocker locker(&m_bookMutex);
                removed = m_book.forget(system, record.number);
            }
            report(action.getNetwork(), QString("forget %1: %2").arg(action.getNumber()).arg(removed ? "done" : "not in the book"));
            if (removed) {
                sendBookRecord(record, true);
            }
            return true;
        }
        // the console's actions may name no network (0: the worker picks the one of the call)
        const bool console = MsgAction::isConsole(action.getAction()) && action.getNetwork() == 0;
        if (!m_running || (!console && m_active.find(action.getNetwork()) == m_active.end()))
        {
            report(action.getNetwork(), QString("%1 %2: the network is not on the air")
                .arg(MsgAction::name(action.getAction())).arg(action.getNumber()));
            return true;
        }
        m_worker->getInputMessageQueue()->push(MsgAction::create(action.getNetwork(), action.getAction(),
            action.getNumber(), action.getText(), action.getValue()));
        return true;
    }

    return false;
}

// ---- web API ----

int Cellular::webapiSettingsGet(SWGSDRangel::SWGFeatureSettings& response, QString& errorMessage)
{
    (void) errorMessage;
    response.setCellularSettings(new SWGSDRangel::SWGCellularSettings());
    response.getCellularSettings()->init();
    {
        QMutexLocker locker(&m_settingsMutex);
        webapiFormatFeatureSettings(response, m_settings);
    }
    webapiFormatMobiles(response);
    return 200;
}

// the book of phones, from the book (not from settings)
void Cellular::webapiFormatMobiles(SWGSDRangel::SWGFeatureSettings& response) const
{
    QMutexLocker locker(&m_bookMutex);
    webapiFormatBook(response, m_book);
}

void Cellular::webapiFormatBook(SWGSDRangel::SWGFeatureSettings& response, const modemnmt::NmtPhoneBook& book)
{
    using F = modemnmt::NmtPhoneRecord;
    SWGSDRangel::SWGCellularSettings *s = response.getCellularSettings();
    QList<SWGSDRangel::SWGCellularMobile*> *list = s->getMobiles();

    if (list)
    {
        qDeleteAll(*list);
        list->clear();
    }
    else
    {
        list = new QList<SWGSDRangel::SWGCellularMobile*>();
        s->setMobiles(list);
    }
    for (const modemnmt::NmtPhoneRecord *r : book.all())
    {
        SWGSDRangel::SWGCellularMobile *m = new SWGSDRangel::SWGCellularMobile();
        QStringList typed;
        QStringList areas;

        m->init();
        *m->getNumber() = QString::fromStdString(r->number);
        // as the system of a network: 0 NMT-450, 1 NMT-900, 2 AMPS, 3 TACS, 4 JTACS
        m->setSystem(CellularNetworkSettings::systemOf(r->system));
        *m->getName() = QString::fromStdString(r->value(F::Name));
        *m->getNotes() = QString::fromStdString(r->value(F::Notes));
        *m->getPassword() = QString::fromStdString(r->value(F::Password));
        *m->getSmsCentre() = QString::fromStdString(r->value(F::SmsCentre));
        *m->getVoiceMail() = QString::fromStdString(r->value(F::VoiceMail));
        *m->getVoiceMailCode() = QString::fromStdString(r->value(F::VoiceMailCode));
        for (int f = 0; f < F::FieldCount; f++) {
            if (r->fields[f].typed) {
                typed.append(F::fieldName(static_cast<F::Field>(f)));
            }
        }
        *m->getTyped() = typed.join(",");
        *m->getDialled() = QString::fromStdString(modemnmt::NmtPhoneInfo::text(r->dialled, false));
        *m->getSmsCentresUsed() = QString::fromStdString(modemnmt::NmtPhoneInfo::text(r->smsCentresUsed, true));
        for (const std::pair<int, int>& a : r->areas) {
            areas.append(QString("%1 %2").arg(a.first).arg(a.second));
        }
        *m->getAreas() = areas.join(", ");
        *m->getLastSeen() = r->lastSeenMs > 0 ? QDateTime::fromMSecsSinceEpoch(r->lastSeenMs).toString(Qt::ISODate) : QString();
        *m->getLastSeenNetwork() = QString::fromStdString(r->lastSeenNetwork);
        *m->getEsn() = r->esn ? QString::fromStdString(modemamps::ampsEsnText(r->esn)) : QString();
        list->append(m);
    }
}

// A request with mobiles: each item merges into the book; the fields given are typed. The book
// is not in the settings, so no network starts again for it.
void Cellular::webapiUpdateMobiles(const QStringList& featureSettingsKeys, SWGSDRangel::SWGFeatureSettings& response)
{
    bool changed;
    {
        QMutexLocker locker(&m_bookMutex);
        changed = webapiUpdateBook(m_book, featureSettingsKeys, response);
    }
    // this runs on the web API's thread: the records go to the GUI and the worker from the feature's
    // thread, where the worker is made and deleted (a book replace with no bytes sends the book)
    if (changed) {
        getInputMessageQueue()->push(MsgBookReplace::create(QByteArray()));
    }
}

bool Cellular::webapiUpdateBook(modemnmt::NmtPhoneBook& book, const QStringList& featureSettingsKeys,
    SWGSDRangel::SWGFeatureSettings& response)
{
    using F = modemnmt::NmtPhoneRecord;
    SWGSDRangel::SWGCellularSettings *s = response.getCellularSettings();

    if (!featureSettingsKeys.contains("mobiles") || !s->getMobiles()) {
        return false;
    }
    bool changed = false;
    const QList<SWGSDRangel::SWGCellularMobile*>& list = *s->getMobiles();
    for (int i = 0; i < list.size(); i++)
    {
        SWGSDRangel::SWGCellularMobile *m = list[i];
        const QString number = m->getNumber() ? m->getNumber()->trimmed() : QString();
        // system as a network's: 0 NMT-450, 1 NMT-900 (7 digits), 2 AMPS, 3 TACS, 4 JTACS (10 digits)
        const modemcellular::Standard system = CellularNetworkSettings::standardOf(m->getSystem());
        if (number.size() != (modemcellular::ampsFamily(system) ? 10 : 7) || number.contains(QRegularExpression("[^0-9]"))) {
            continue;
        }
        const std::string n = number.toStdString();
        const auto given = [&](const char *field) {
            return featureSettingsKeys.contains(QString("mobiles[%1].%2").arg(i).arg(field));
        };
        const std::pair<F::Field, QString*> fields[] = {
            {F::Name, m->getName()}, {F::Notes, m->getNotes()}, {F::Password, m->getPassword()},
            {F::SmsCentre, m->getSmsCentre()}, {F::VoiceMail, m->getVoiceMail()}, {F::VoiceMailCode, m->getVoiceMailCode()}
        };
        book.record(system, n);
        for (const auto& f : fields)
        {
            if (given(F::fieldName(f.first)) && f.second) {
                book.edit(system, n, f.first, f.second->trimmed().toStdString());
            }
        }
        changed = true;
    }
    return changed;
}

int Cellular::webapiSettingsPutPatch(bool force, const QStringList& featureSettingsKeys,
    SWGSDRangel::SWGFeatureSettings& response, QString& errorMessage)
{
    if (!withinLimits(response.getCellularSettings(), featureSettingsKeys, errorMessage)) {
        return 400;
    }
    CellularSettings settings;
    {
        QMutexLocker locker(&m_settingsMutex);
        settings = m_settings;
    }
    webapiUpdateFeatureSettings(settings, featureSettingsKeys, response);
    webapiUpdateMobiles(featureSettingsKeys, response);

    // the networks that are switched on start, the others stop; a PATCH starts the running ones
    // whose settings changed again, a PUT all running ones
    getInputMessageQueue()->push(MsgConfigureCellular::create(settings,
        force ? MsgConfigureCellular::Restart::All : MsgConfigureCellular::Restart::Changed));
    if (m_guiMessageQueue) {
        m_guiMessageQueue->push(MsgConfigureCellular::create(settings));
    }

    webapiFormatFeatureSettings(response, settings);
    webapiFormatMobiles(response);
    return 200;
}

int Cellular::webapiReportGet(SWGSDRangel::SWGFeatureReport& response, QString& errorMessage)
{
    (void) errorMessage;
    response.setCellularReport(new SWGSDRangel::SWGCellularReport());
    response.getCellularReport()->init();
    SWGSDRangel::SWGCellularReport *report = response.getCellularReport();

    report->setRunning(m_running ? 1 : 0);
    // the settings first: their lock is never taken inside the report's
    bool sipOn;
    {
        QMutexLocker settingsLocker(&m_settingsMutex);
        sipOn = m_settings.m_sip.m_enabled;
    }
    QMutexLocker locker(&m_reportMutex);
    *report->getSipStatus() = m_running && sipOn ? m_sipStatus : QString();
    report->setSipHealth(m_running && sipOn ? m_sipHealth : 0);
    report->setSipCalls(m_running && sipOn ? m_sipCalls : 0);
    for (const auto& r : m_reports)
    {
        const MsgReportStatus& status = *r.second;
        SWGSDRangel::SWGCellularNetworkReport *network = new SWGSDRangel::SWGCellularNetworkReport();

        network->init();
        network->setId(status.m_network);
        network->setOnAir(status.m_onAir ? 1 : 0);
        *network->getSummary() = status.m_summary;
        network->setRegistered(status.m_registered);
        network->setCalls(status.m_calls);
        for (const MsgReportStatus::Carrier& c : status.m_carriers)
        {
            SWGSDRangel::SWGCellularCarrierReport *carrier = new SWGSDRangel::SWGCellularCarrierReport();

            carrier->init();
            carrier->setChannel(c.channel);
            *carrier->getType() = c.type;
            carrier->setDownlink(static_cast<qint64>(c.downlink));
            carrier->setUplink(static_cast<qint64>(c.uplink));
            *carrier->getState() = c.state;
            carrier->setRxLevel(c.rxLevel);
            carrier->setTxFillMs(static_cast<float>(c.txFillMs));
            carrier->setUnderruns(static_cast<qint32>(c.underruns));
            *carrier->getPhone() = c.phone;
            carrier->setFramesReceived(static_cast<qint64>(c.framesReceived));
            network->getCarriers()->append(carrier);
        }
        for (const MsgReportStatus::Phone& p : status.m_phones)
        {
            SWGSDRangel::SWGCellularPhoneReport *phone = new SWGSDRangel::SWGCellularPhoneReport();

            phone->init();
            *phone->getNumber() = p.number;
            phone->setRegistered(p.registered ? 1 : 0);
            phone->setChannel(p.channel);
            *phone->getState() = p.state;
            *phone->getLastHeard() = p.lastHeard.isValid() ? p.lastHeard.toString(Qt::ISODateWithMs) : QString();
            phone->setLevel(p.level);
            phone->setQuality(p.quality);
            phone->setPower(p.power);
            *phone->getLastFrame() = p.lastFrame;
            *phone->getPassword() = p.password;
            *phone->getDialled() = p.dialled;
            *phone->getSmsCentre() = p.smsCentre;
            phone->setHeld(p.held);
            phone->setPendingIndicators(p.pendingMwi);
            network->getPhones()->append(phone);
        }
        report->getNetworks()->append(network);
    }
    return 200;
}

int Cellular::webapiActionsPost(const QStringList& featureActionsKeys, SWGSDRangel::SWGFeatureActions& query,
                                QString& errorMessage)
{
    SWGSDRangel::SWGCellularActions *actions = query.getCellularActions();

    if (!actions)
    {
        errorMessage = "Missing CellularActions in query";
        return 400;
    }
    if (!featureActionsKeys.contains("action") || !actions->getAction())
    {
        errorMessage = "CellularActions need an action";
        return 400;
    }

    MsgAction::Action action;
    if (!MsgAction::parse(*actions->getAction(), action))
    {
        errorMessage = QString("Unknown action %1 (call, hangup, release, sms, mwi, power, move, hold, forget, listen, audit, "
            "disabledtmf, flashinfo, consoledial, consoleanswer, consolehangup, consoledigit, consoleflash, consolesms)")
            .arg(*actions->getAction());
        return 400;
    }

    const QString number = actions->getNumber() ? actions->getNumber()->trimmed() : QString();
    // the console's answer, hang up, touch tones and flash are of its own call: no number
    const bool consoleOwn = (action == MsgAction::ConsoleAnswer) || (action == MsgAction::ConsoleHangUp)
        || (action == MsgAction::ConsoleDigit) || (action == MsgAction::ConsoleFlash);
    // the console's actions need no network (0: the worker picks the one of the number or of the call)
    if (!MsgAction::isConsole(action) && !featureActionsKeys.contains("networkId"))
    {
        errorMessage = "The action needs networkId";
        return 400;
    }
    // AMPS, TACS and JTACS have no short messages: refused for their networks and phones (10 digits)
    if (action == MsgAction::Sms || action == MsgAction::Hold || action == MsgAction::ConsoleSms)
    {
        bool amps = action == MsgAction::ConsoleSms && number.size() == 10;
        {
            QMutexLocker locker(&m_settingsMutex);
            const CellularNetworkSettings *network = m_settings.network(actions->getNetworkId());
            amps = amps || (network && network->isAmpsFamily());
        }
        if (amps)
        {
            errorMessage = "AMPS, TACS and JTACS have no short messages";
            return 400;
        }
    }
    if (number.isEmpty() && !consoleOwn)
    {
        errorMessage = "The action needs the number of the phone";
        return 400;
    }
    if (!m_running && action != MsgAction::Forget)      // the book needs no running controller
    {
        errorMessage = "The controller does not run";
        return 400;
    }

    getInputMessageQueue()->push(MsgAction::create(actions->getNetworkId(), action, number,
        actions->getText() ? *actions->getText() : QString(), actions->getValue()));
    return 202;
}

void Cellular::webapiFormatFeatureSettings(SWGSDRangel::SWGFeatureSettings& response, const CellularSettings& settings)
{
    SWGSDRangel::SWGCellularSettings *s = response.getCellularSettings();

    s->setLeadMs(settings.m_leadMs);
    s->setLogEnabled(settings.m_logEnabled ? 1 : 0);
    if (s->getLogFilename()) {
        *s->getLogFilename() = settings.m_logFilename;
    } else {
        s->setLogFilename(new QString(settings.m_logFilename));
    }
    if (s->getTitle()) {
        *s->getTitle() = settings.m_title;
    } else {
        s->setTitle(new QString(settings.m_title));
    }
    s->setRgbColor(static_cast<qint32>(settings.m_rgbColor));

    if (!s->getConsole()) {
        s->setConsole(new SWGSDRangel::SWGCellularConsole());
    }
    SWGSDRangel::SWGCellularConsole *console = s->getConsole();
    const CellularConsole& c = settings.m_console;
    // the strings of an object made by its parent's init() are not allocated
    const auto setString = [](QString *field, QString value, const std::function<void(QString*)>& set) {
        if (field) {
            *field = value;
        } else {
            set(new QString(value));
        }
    };
    setString(console->getNumber(), c.m_number, [console](QString *v) { console->setNumber(v); });
    setString(console->getSpeaker(), c.m_speaker, [console](QString *v) { console->setSpeaker(v); });
    setString(console->getMicrophone(), c.m_microphone, [console](QString *v) { console->setMicrophone(v); });
    console->setVolumeDb(c.m_volumeDb);
    console->setMicGainDb(c.m_micGainDb);
    console->setAutoAnswer(c.m_autoAnswer ? 1 : 0);
    console->setSpeakerMute(c.m_speakerMute ? 1 : 0);
    console->setMicMute(c.m_micMute ? 1 : 0);

    if (!s->getSip()) {
        s->setSip(new SWGSDRangel::SWGCellularSip());
    }
    SWGSDRangel::SWGCellularSip *sip = s->getSip();
    const CellularSip& p = settings.m_sip;
    sip->setEnabled(p.m_enabled ? 1 : 0);
    sip->setMode(p.m_mode);
    setString(sip->getServer(), p.m_server, [sip](QString *v) { sip->setServer(v); });
    setString(sip->getUser(), p.m_user, [sip](QString *v) { sip->setUser(v); });
    setString(sip->getAuthUser(), p.m_authUser, [sip](QString *v) { sip->setAuthUser(v); });
    setString(sip->getPassword(), p.m_password, [sip](QString *v) { sip->setPassword(v); });
    setString(sip->getDisplayName(), p.m_displayName, [sip](QString *v) { sip->setDisplayName(v); });
    sip->setRegisterTrunk(p.m_registerTrunk ? 1 : 0);
    sip->setRegisterSeconds(p.m_registerSeconds);
    sip->setKeepAlive(p.m_keepAliveSeconds);
    setString(sip->getLocalAddress(), p.m_localAddress, [sip](QString *v) { sip->setLocalAddress(v); });
    sip->setLocalPort(p.m_localPort);
    sip->setRtpPortMin(p.m_rtpPortMin);
    sip->setRtpPortMax(p.m_rtpPortMax);
    setString(sip->getAllowed(), p.m_allowed, [sip](QString *v) { sip->setAllowed(v); });
    sip->setNumberFromTo(p.m_numberFromTo ? 1 : 0);
    setString(sip->getIncomingNumber(), p.m_incomingNumber, [sip](QString *v) { sip->setIncomingNumber(v); });
    sip->setIncomingNetwork(p.m_incomingNetwork);
    setString(sip->getCodecs(), p.m_codecs, [sip](QString *v) { sip->setCodecs(v); });

    QList<SWGSDRangel::SWGCellularNetworkSettings*> *list = s->getNetworks();
    if (list)
    {
        qDeleteAll(*list);
        list->clear();
    }
    else
    {
        list = new QList<SWGSDRangel::SWGCellularNetworkSettings*>();
        s->setNetworks(list);
    }
    for (const CellularNetworkSettings& n : settings.m_networks)
    {
        SWGSDRangel::SWGCellularNetworkSettings *item = new SWGSDRangel::SWGCellularNetworkSettings();

        item->init();
        item->setId(n.m_id);
        *item->getName() = n.m_name;
        item->setEnabled(n.m_enabled ? 1 : 0);
        item->setSystem(n.m_system);
        item->setSid(n.m_sid);
        item->setDcc(n.m_dcc);
        item->setScc(n.m_scc);
        *item->getCountry() = n.m_country;
        item->setArea(n.m_area);
        item->setY1(n.m_y1);
        item->setAreaNo(n.m_areaNo);
        item->setMsPower(n.m_msPower);
        item->setAmpsPower(n.m_ampsPower);
        *item->getCarriers() = n.m_carriers;
        item->setCompandor(n.m_compandor ? 1 : 0);
        item->setSendCallerId(n.m_sendCallerId ? 1 : 0);
        item->setSendClock(n.m_sendClock ? 1 : 0);
        *item->getSmscNumber() = n.m_smscNumber;
        *item->getSmsCodepage() = n.m_smsCodepage;
        item->setSmsRetry(n.m_smsRetryS);
        item->setSmsKeep(n.m_smsKeepS);
        item->setCallWaiting(n.m_callWaiting ? 1 : 0);
        // into the list init() made (a new list would leak that one)
        for (const CellularDialRule& r : n.m_dialplan) {
            item->getDialplan()->append(dialRuleToApi(r));
        }
        item->setDialplan(item->getDialplan());     // marked as set
        item->setCallLimit(n.m_callLimitS);
        item->setRxDeviceSetIndex(n.m_rxDeviceSetIndex);
        item->setTxDeviceSetIndex(n.m_txDeviceSetIndex);
        list->append(item);
    }
}

void Cellular::webapiUpdateFeatureSettings(CellularSettings& settings, const QStringList& featureSettingsKeys,
    SWGSDRangel::SWGFeatureSettings& response)
{
    SWGSDRangel::SWGCellularSettings *s = response.getCellularSettings();

    if (featureSettingsKeys.contains("leadMs")) {
        settings.m_leadMs = std::max(20, std::min(1000, s->getLeadMs()));
    }
    if (featureSettingsKeys.contains("logEnabled")) {
        settings.m_logEnabled = s->getLogEnabled() != 0;
    }
    if (featureSettingsKeys.contains("logFilename") && s->getLogFilename()) {
        settings.m_logFilename = *s->getLogFilename();
    }
    if (featureSettingsKeys.contains("title") && s->getTitle()) {
        settings.m_title = *s->getTitle();
    }
    if (featureSettingsKeys.contains("rgbColor")) {
        settings.m_rgbColor = static_cast<quint32>(s->getRgbColor());
    }
    if (SWGSDRangel::SWGCellularConsole *console = s->getConsole())
    {
        CellularConsole& c = settings.m_console;
        if (featureSettingsKeys.contains("console.number") && console->getNumber()) {
            c.m_number = *console->getNumber();
        }
        if (featureSettingsKeys.contains("console.speaker") && console->getSpeaker()) {
            c.m_speaker = *console->getSpeaker();
        }
        if (featureSettingsKeys.contains("console.microphone") && console->getMicrophone()) {
            c.m_microphone = *console->getMicrophone();
        }
        if (featureSettingsKeys.contains("console.volumeDb")) {
            c.m_volumeDb = std::min(0, console->getVolumeDb());
        }
        if (featureSettingsKeys.contains("console.micGainDb")) {
            c.m_micGainDb = std::max(-20, std::min(20, console->getMicGainDb()));
        }
        if (featureSettingsKeys.contains("console.autoAnswer")) {
            c.m_autoAnswer = console->getAutoAnswer() != 0;
        }
        if (featureSettingsKeys.contains("console.speakerMute")) {
            c.m_speakerMute = console->getSpeakerMute() != 0;
        }
        if (featureSettingsKeys.contains("console.micMute")) {
            c.m_micMute = console->getMicMute() != 0;
        }
    }
    if (SWGSDRangel::SWGCellularSip *sip = s->getSip())
    {
        CellularSip& p = settings.m_sip;
        const auto text = [&](const char *key, QString *value, QString& field) {
            if (featureSettingsKeys.contains(QString("sip.") + key) && value) {
                field = *value;
            }
        };
        if (featureSettingsKeys.contains("sip.enabled")) {
            p.m_enabled = sip->getEnabled() != 0;
        }
        if (featureSettingsKeys.contains("sip.mode")) {
            p.m_mode = sip->getMode() == CellularSip::ModeAccount ? CellularSip::ModeAccount : CellularSip::ModeTrunk;
        }
        text("server", sip->getServer(), p.m_server);
        text("user", sip->getUser(), p.m_user);
        text("authUser", sip->getAuthUser(), p.m_authUser);
        text("password", sip->getPassword(), p.m_password);
        text("displayName", sip->getDisplayName(), p.m_displayName);
        if (featureSettingsKeys.contains("sip.registerTrunk")) {
            p.m_registerTrunk = sip->getRegisterTrunk() != 0;
        }
        if (featureSettingsKeys.contains("sip.registerSeconds")) {
            p.m_registerSeconds = std::max(60, std::min(86400, sip->getRegisterSeconds()));
        }
        if (featureSettingsKeys.contains("sip.keepAlive")) {
            p.m_keepAliveSeconds = std::max(0, std::min(3600, sip->getKeepAlive()));
        }
        text("localAddress", sip->getLocalAddress(), p.m_localAddress);
        if (featureSettingsKeys.contains("sip.localPort")) {
            p.m_localPort = std::max(0, std::min(65535, sip->getLocalPort()));
        }
        if (featureSettingsKeys.contains("sip.rtpPortMin")) {
            p.m_rtpPortMin = std::max(1024, std::min(65535, sip->getRtpPortMin()));
        }
        if (featureSettingsKeys.contains("sip.rtpPortMax")) {
            p.m_rtpPortMax = std::max(1024, std::min(65535, sip->getRtpPortMax()));
        }
        text("allowed", sip->getAllowed(), p.m_allowed);
        if (featureSettingsKeys.contains("sip.numberFromTo")) {
            p.m_numberFromTo = sip->getNumberFromTo() != 0;
        }
        text("incomingNumber", sip->getIncomingNumber(), p.m_incomingNumber);
        if (featureSettingsKeys.contains("sip.incomingNetwork")) {
            p.m_incomingNetwork = sip->getIncomingNetwork();
        }
        text("codecs", sip->getCodecs(), p.m_codecs);
    }
    if (!featureSettingsKeys.contains("networks") || !s->getNetworks()) {
        return;
    }

    QList<CellularNetworkSettings> networks;
    int nextId = 1;
    for (const CellularNetworkSettings& n : settings.m_networks) {
        nextId = std::max(nextId, n.m_id + 1);
    }
    int index = 0;
    for (SWGSDRangel::SWGCellularNetworkSettings *item : *s->getNetworks())
    {
        // the fields that were given are the keys "networks[i].field" of the request
        auto given = [&](const char *field) {
            return featureSettingsKeys.contains(QString("networks[%1].%2").arg(index).arg(field));
        };
        const int id = given("id") ? item->getId() : nextId++;
        bool duplicate = id < 1 || id > CellularNetworkSettings::kMaxId;
        for (const CellularNetworkSettings& n : networks) {
            duplicate = duplicate || n.m_id == id;
        }
        if (duplicate)
        {
            index++;
            continue;
        }
        const CellularNetworkSettings *existing = settings.network(id);
        CellularNetworkSettings n = existing ? *existing : CellularNetworkSettings(id);

        // a preset first (system, carriers, identification, name, rules): the fields given change it
        const bool preset = given("preset") && item->getPreset() && n.applyPreset(*item->getPreset());
        if (given("name") && item->getName()) {
            n.m_name = *item->getName();
        }
        if (given("enabled")) {
            n.m_enabled = item->getEnabled() != 0;
        }
        if (given("system")) {
            n.m_system = std::max(0, std::min(static_cast<int>(CellularNetworkSettings::SystemJtacs), item->getSystem()));
        }
        if (given("sid")) {
            n.m_sid = std::max(0, std::min(32767, item->getSid()));
        }
        if (given("dcc")) {
            n.m_dcc = std::max(0, std::min(3, item->getDcc()));
        }
        if (given("scc")) {
            n.m_scc = std::max(0, std::min(2, item->getScc()));
        }
        if (given("country") && item->getCountry()) {
            n.m_country = *item->getCountry();
        }
        if (given("area")) {
            n.m_area = item->getArea();
        }
        if (given("y1")) {
            n.m_y1 = item->getY1();
        }
        if (given("areaNo")) {
            n.m_areaNo = item->getAreaNo();
        }
        if (given("msPower")) {
            n.m_msPower = std::max(0, std::min(3, item->getMsPower()));
        }
        if (given("ampsPower")) {
            n.m_ampsPower = std::max(0, std::min(7, item->getAmpsPower()));
        }
        if (given("carriers") && item->getCarriers()) {
            n.m_carriers = *item->getCarriers();
        }
        if (given("compandor")) {
            n.m_compandor = item->getCompandor() != 0;
        }
        if (given("sendCallerId")) {
            n.m_sendCallerId = item->getSendCallerId() != 0;
        }
        if (given("sendClock")) {
            n.m_sendClock = item->getSendClock() != 0;
        }
        if (given("smscNumber") && item->getSmscNumber()) {
            n.m_smscNumber = *item->getSmscNumber();
        }
        if (given("smsCodepage") && item->getSmsCodepage())
        {
            // kept as the set it stands for: an unknown one is the GSM default (empty), as a GET shows
            const RadioPagingCharset::Key key = CellularSmsText::keyOf(*item->getSmsCodepage());
            const RadioPagingCharset::Codepage *c = &CellularSmsText::codepage(key);
            n.m_smsCodepage = (c == RadioPagingCharset::defaultFor("nmt")) ? QString() : CellularSmsText::keyText(c->key());
        }
        // the ranges of the dialog: retry 5 s to 1 h, kept up to 7 days and at least the retry
        if (given("smsRetry")) {
            n.m_smsRetryS = std::min(3600, std::max(5, item->getSmsRetry()));
        }
        if (given("smsKeep")) {
            n.m_smsKeepS = std::min(7 * 24 * 3600, item->getSmsKeep());
        }
        n.m_smsKeepS = std::max(n.m_smsRetryS, n.m_smsKeepS);
        if (given("callWaiting")) {
            n.m_callWaiting = item->getCallWaiting() != 0;
        }
        if (given("dialplan") && item->getDialplan())
        {
            n.m_dialplan.clear();
            int rule = 0;
            for (SWGSDRangel::SWGCellularDialRule *r : *item->getDialplan())
            {
                const QString prefix = QString("networks[%1].dialplan[%2].").arg(index).arg(rule++);
                if (r) {
                    n.m_dialplan.append(dialRuleFromApi(*r, [&](const char *field) { return featureSettingsKeys.contains(prefix + field); }));
                }
            }
        }
        else if (!existing || preset)
        {
            n.m_dialplan = CellularDialRule::defaults(!n.isAmpsFamily());     // a new network: the defaults of its system
        }
        if (given("callLimit")) {
            n.m_callLimitS = std::max(0, std::min(3600, item->getCallLimit()));
        }
        if (given("rxDeviceSetIndex")) {
            n.m_rxDeviceSetIndex = item->getRxDeviceSetIndex();
        }
        if (given("txDeviceSetIndex")) {
            n.m_txDeviceSetIndex = item->getTxDeviceSetIndex();
        }
        networks.append(n);
        index++;
    }
    settings.m_networks = networks;
}
