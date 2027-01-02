///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026, Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#include <string.h>
#include <stdio.h>

#include <QTime>
#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QBuffer>
#include <QThread>

#include "SWGChannelSettings.h"
#include "SWGWorkspaceInfo.h"
#include "SWGChannelReport.h"

#include "dsp/dspcommands.h"
#include "device/deviceapi.h"
#include "settings/serializable.h"
#include "util/db.h"
#include "maincore.h"

#include "tetrademod.h"

MESSAGE_CLASS_DEFINITION(TetraDemod::MsgConfigureTetraDemod, Message)
MESSAGE_CLASS_DEFINITION(TetraDemod::MsgReportSDS, Message)
MESSAGE_CLASS_DEFINITION(TetraDemod::MsgReportCall, Message)
MESSAGE_CLASS_DEFINITION(TetraDemod::MsgReportCell, Message)
MESSAGE_CLASS_DEFINITION(TetraDemod::MsgReportInfo, Message)

const char* const TetraDemod::m_channelIdURI = "sdrangel.channel.tetrademod";
const char* const TetraDemod::m_channelId = "TetraDemod";

TetraDemod::TetraDemod(DeviceAPI *deviceAPI) :
    ChannelAPI(m_channelIdURI, ChannelAPI::StreamSingleSink),
    m_deviceAPI(deviceAPI),
    m_thread(nullptr),
    m_basebandSink(nullptr),
    m_running(false),
    m_basebandSampleRate(0),
    m_centerFrequency(0)
{
    qDebug("TetraDemod::TetraDemod");
    setObjectName(m_channelId);
    applySettings(m_settings, QList<QString>(), true);

    m_deviceAPI->addChannelSinkAPI(this);

    m_networkManager = new QNetworkAccessManager();
    QObject::connect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &TetraDemod::networkManagerFinished
    );
    QObject::connect(
        this,
        &ChannelAPI::indexInDeviceSetChanged,
        this,
        &TetraDemod::handleIndexInDeviceSetChanged
    );

    // Start before the engine gets the channel: a running engine calls start() from its own thread
    start();
    m_deviceAPI->addChannelSink(this);
}

TetraDemod::~TetraDemod()
{
    QObject::disconnect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &TetraDemod::networkManagerFinished
    );
    delete m_networkManager;
    m_deviceAPI->removeChannelSinkAPI(this);
    m_deviceAPI->removeChannelSink(this, true);
    stop();
}

void TetraDemod::setDeviceAPI(DeviceAPI *deviceAPI)
{
    if (deviceAPI != m_deviceAPI)
    {
        m_deviceAPI->removeChannelSinkAPI(this);
        m_deviceAPI->removeChannelSink(this, false);
        m_deviceAPI = deviceAPI;
        m_deviceAPI->addChannelSink(this);
        m_deviceAPI->addChannelSinkAPI(this);
    }
}

uint32_t TetraDemod::getNumberOfDeviceStreams() const
{
    return m_deviceAPI->getNbSourceStreams();
}

void TetraDemod::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end, bool firstOfBurst)
{
    (void) firstOfBurst;

    if (m_running) {
        m_basebandSink->feed(begin, end);
    }
}

void TetraDemod::start()
{
    if (m_running) {
        return;
    }

    qDebug() << "TetraDemod::start";
    m_thread = new QThread(this);
    m_thread->setObjectName("TetraDemod");
    m_basebandSink = new TetraDemodBaseband();
    m_basebandSink->setChannel(this);
    m_basebandSink->setDemodInputMessageQueue(&m_inputMessageQueue);
    m_basebandSink->moveToThread(m_thread);

    QObject::connect(m_thread, &QThread::finished, m_basebandSink, &QObject::deleteLater);

    m_basebandSink->reset();
    m_thread->start();

    DSPSignalNotification *dspMsg = new DSPSignalNotification(m_basebandSampleRate, m_centerFrequency);
    m_basebandSink->getInputMessageQueue()->push(dspMsg);

    TetraDemodBaseband::MsgConfigureTetraDemodBaseband *msg =
        TetraDemodBaseband::MsgConfigureTetraDemodBaseband::create(m_settings, QList<QString>(), true);
    m_basebandSink->getInputMessageQueue()->push(msg);

    m_running = true;
}

void TetraDemod::stop()
{
    if (!m_running) {
        return;
    }

    qDebug() << "TetraDemod::stop";
    m_running = false;
    m_thread->exit();
    m_thread->wait();

    if (m_thread->thread() == QThread::currentThread()) {
        delete m_thread;
    } else {
        m_thread->deleteLater();
    }

    m_basebandSink = nullptr; // Freed by deleteLater when the thread finished
    m_thread = nullptr;
}

bool TetraDemod::handleMessage(const Message& cmd)
{
    if (MsgConfigureTetraDemod::match(cmd))
    {
        MsgConfigureTetraDemod& cfg = (MsgConfigureTetraDemod&) cmd;
        applySettings(cfg.getSettings(), cfg.getSettingsKeys(), cfg.getForce());
        return true;
    }
    else if (DSPSignalNotification::match(cmd))
    {
        DSPSignalNotification& notif = (DSPSignalNotification&) cmd;
        m_basebandSampleRate = notif.getSampleRate();
        m_centerFrequency = notif.getCenterFrequency();
        qDebug() << "TetraDemod::handleMessage: DSPSignalNotification";

        if (m_running)
        {
            DSPSignalNotification* rep = new DSPSignalNotification(notif); // make a copy
            m_basebandSink->getInputMessageQueue()->push(rep);
        }

        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(new DSPSignalNotification(notif));
        }

        return true;
    }
    else if (MainCore::MsgChannelDemodQuery::match(cmd))
    {
        sendSampleRateToDemodAnalyzer();
        return true;
    }
    else if (MsgReportSDS::match(cmd))
    {
        MsgReportSDS& report = (MsgReportSDS&) cmd;

        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(new MsgReportSDS(report));
        }

        return true;
    }
    else if (MsgReportCall::match(cmd))
    {
        MsgReportCall& report = (MsgReportCall&) cmd;

        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(new MsgReportCall(report));
        }

        return true;
    }
    else if (MsgReportCell::match(cmd))
    {
        MsgReportCell& report = (MsgReportCell&) cmd;

        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(new MsgReportCell(report));
        }

        return true;
    }
    else if (MsgReportInfo::match(cmd))
    {
        MsgReportInfo& report = (MsgReportInfo&) cmd;

        if (getMessageQueueToGUI()) {
            getMessageQueueToGUI()->push(new MsgReportInfo(report));
        }

        return true;
    }
    else
    {
        return false;
    }
}

void TetraDemod::setCenterFrequency(qint64 frequency)
{
    TetraDemodSettings settings = m_settings;
    settings.m_inputFrequencyOffset = frequency;
    applySettings(settings, QList<QString>({"inputFrequencyOffset"}), false);

    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgConfigureTetraDemod *msgToGUI = MsgConfigureTetraDemod::create(settings, QList<QString>({"inputFrequencyOffset"}), false);
        m_guiMessageQueue->push(msgToGUI);
    }
}

void TetraDemod::applySettings(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force)
{
    qDebug() << "TetraDemod::applySettings: " << settings.getDebugString(settingsKeys, force);

    if (settingsKeys.contains("streamIndex"))
    {
        if (m_deviceAPI->getSampleMIMO()) // change of stream is possible for MIMO devices only
        {
            m_deviceAPI->removeChannelSinkAPI(this);
            m_deviceAPI->removeChannelSink(this, m_settings.m_streamIndex);
            m_deviceAPI->addChannelSink(this, settings.m_streamIndex);
            m_deviceAPI->addChannelSinkAPI(this);
            m_settings.m_streamIndex = settings.m_streamIndex; // make sure ChannelAPI::getStreamIndex() is consistent
            Q_EMIT streamIndexChanged(settings.m_streamIndex);
        }
    }

    if (m_running)
    {
        TetraDemodBaseband::MsgConfigureTetraDemodBaseband *msg =
            TetraDemodBaseband::MsgConfigureTetraDemodBaseband::create(settings, settingsKeys, force);
        m_basebandSink->getInputMessageQueue()->push(msg);
    }

    if (settings.m_useReverseAPI)
    {
        bool fullUpdate = (settingsKeys.contains("useReverseAPI") && settings.m_useReverseAPI) ||
                settingsKeys.contains("reverseAPIAddress") ||
                settingsKeys.contains("reverseAPIPort") ||
                settingsKeys.contains("reverseAPIDeviceIndex") ||
                settingsKeys.contains("reverseAPIChannelIndex");
        webapiReverseSendSettings(settingsKeys, settings, fullUpdate || force);
    }

    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(this, "settings", pipes);

    if (pipes.size() > 0) {
        sendChannelSettings(pipes, settingsKeys, settings, force);
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }
}

QByteArray TetraDemod::serialize() const
{
    return m_settings.serialize();
}

bool TetraDemod::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data))
    {
        MsgConfigureTetraDemod *msg = MsgConfigureTetraDemod::create(m_settings, QList<QString>(), true);
        m_inputMessageQueue.push(msg);
        return true;
    }
    else
    {
        m_settings.resetToDefaults();
        MsgConfigureTetraDemod *msg = MsgConfigureTetraDemod::create(m_settings, QList<QString>(), true);
        m_inputMessageQueue.push(msg);
        return false;
    }
}

void TetraDemod::sendSampleRateToDemodAnalyzer()
{
    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(this, "reportdemod", pipes);

    if (pipes.size() > 0)
    {
        for (const auto& pipe : pipes)
        {
            MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);
            MainCore::MsgChannelDemodReport *msg = MainCore::MsgChannelDemodReport::create(
                this,
                getAudioSampleRate()
            );
            messageQueue->push(msg);
        }
    }
}

int TetraDemod::webapiSettingsGet(
        SWGSDRangel::SWGChannelSettings& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setTetraDemodSettings(new SWGSDRangel::SWGTetraDemodSettings());
    response.getTetraDemodSettings()->init();
    webapiFormatChannelSettings(response, m_settings);
    return 200;
}

int TetraDemod::webapiWorkspaceGet(
        SWGSDRangel::SWGWorkspaceInfo& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setIndex(m_settings.m_workspaceIndex);
    return 200;
}

int TetraDemod::webapiSettingsPutPatch(
        bool force,
        const QStringList& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings& response,
        QString& errorMessage)
{
    (void) errorMessage;
    TetraDemodSettings settings = m_settings;
    webapiUpdateChannelSettings(settings, channelSettingsKeys, response);

    MsgConfigureTetraDemod *msg = MsgConfigureTetraDemod::create(settings, channelSettingsKeys, force);
    m_inputMessageQueue.push(msg);

    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgConfigureTetraDemod *msgToGUI = MsgConfigureTetraDemod::create(settings, channelSettingsKeys, force);
        m_guiMessageQueue->push(msgToGUI);
    }

    webapiFormatChannelSettings(response, settings);

    return 200;
}

void TetraDemod::webapiUpdateChannelSettings(
        TetraDemodSettings& settings,
        const QStringList& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings& response)
{
    if (channelSettingsKeys.contains("inputFrequencyOffset")) {
        settings.m_inputFrequencyOffset = response.getTetraDemodSettings()->getInputFrequencyOffset();
    }
    if (channelSettingsKeys.contains("rfBandwidth")) {
        settings.m_rfBandwidth = response.getTetraDemodSettings()->getRfBandwidth();
    }
    if (channelSettingsKeys.contains("volume")) {
        settings.m_volume = response.getTetraDemodSettings()->getVolume();
    }
    if (channelSettingsKeys.contains("audioMute")) {
        settings.m_audioMute = response.getTetraDemodSettings()->getAudioMute() != 0;
    }
    if (channelSettingsKeys.contains("audioDeviceName")) {
        settings.m_audioDeviceName = *response.getTetraDemodSettings()->getAudioDeviceName();
    }
    if (channelSettingsKeys.contains("rgbColor")) {
        settings.m_rgbColor = response.getTetraDemodSettings()->getRgbColor();
    }
    if (channelSettingsKeys.contains("title")) {
        settings.m_title = *response.getTetraDemodSettings()->getTitle();
    }
    if (channelSettingsKeys.contains("streamIndex")) {
        settings.m_streamIndex = response.getTetraDemodSettings()->getStreamIndex();
    }
    if (channelSettingsKeys.contains("useReverseAPI")) {
        settings.m_useReverseAPI = response.getTetraDemodSettings()->getUseReverseApi() != 0;
    }
    if (channelSettingsKeys.contains("reverseAPIAddress")) {
        settings.m_reverseAPIAddress = *response.getTetraDemodSettings()->getReverseApiAddress();
    }
    if (channelSettingsKeys.contains("reverseAPIPort")) {
        settings.m_reverseAPIPort = response.getTetraDemodSettings()->getReverseApiPort();
    }
    if (channelSettingsKeys.contains("reverseAPIDeviceIndex")) {
        settings.m_reverseAPIDeviceIndex = response.getTetraDemodSettings()->getReverseApiDeviceIndex();
    }
    if (channelSettingsKeys.contains("reverseAPIChannelIndex")) {
        settings.m_reverseAPIChannelIndex = response.getTetraDemodSettings()->getReverseApiChannelIndex();
    }
    if (settings.m_channelMarker && channelSettingsKeys.contains("channelMarker")) {
        settings.m_channelMarker->updateFrom(channelSettingsKeys, response.getTetraDemodSettings()->getChannelMarker());
    }
    if (settings.m_rollupState && channelSettingsKeys.contains("rollupState")) {
        settings.m_rollupState->updateFrom(channelSettingsKeys, response.getTetraDemodSettings()->getRollupState());
    }
}

int TetraDemod::webapiReportGet(
        SWGSDRangel::SWGChannelReport& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setTetraDemodReport(new SWGSDRangel::SWGTetraDemodReport());
    response.getTetraDemodReport()->init();
    webapiFormatChannelReport(response);
    return 200;
}

void TetraDemod::webapiFormatChannelSettings(SWGSDRangel::SWGChannelSettings& response, const TetraDemodSettings& settings)
{
    response.getTetraDemodSettings()->setInputFrequencyOffset(settings.m_inputFrequencyOffset);
    response.getTetraDemodSettings()->setRfBandwidth(settings.m_rfBandwidth);
    response.getTetraDemodSettings()->setVolume(settings.m_volume);
    response.getTetraDemodSettings()->setAudioMute(settings.m_audioMute ? 1 : 0);
    response.getTetraDemodSettings()->setRgbColor(settings.m_rgbColor);
    response.getTetraDemodSettings()->setStreamIndex(settings.m_streamIndex);
    response.getTetraDemodSettings()->setUseReverseApi(settings.m_useReverseAPI ? 1 : 0);
    response.getTetraDemodSettings()->setReverseApiPort(settings.m_reverseAPIPort);
    response.getTetraDemodSettings()->setReverseApiDeviceIndex(settings.m_reverseAPIDeviceIndex);
    response.getTetraDemodSettings()->setReverseApiChannelIndex(settings.m_reverseAPIChannelIndex);

    if (response.getTetraDemodSettings()->getTitle()) {
        *response.getTetraDemodSettings()->getTitle() = settings.m_title;
    } else {
        response.getTetraDemodSettings()->setTitle(new QString(settings.m_title));
    }

    if (response.getTetraDemodSettings()->getAudioDeviceName()) {
        *response.getTetraDemodSettings()->getAudioDeviceName() = settings.m_audioDeviceName;
    } else {
        response.getTetraDemodSettings()->setAudioDeviceName(new QString(settings.m_audioDeviceName));
    }

    if (response.getTetraDemodSettings()->getReverseApiAddress()) {
        *response.getTetraDemodSettings()->getReverseApiAddress() = settings.m_reverseAPIAddress;
    } else {
        response.getTetraDemodSettings()->setReverseApiAddress(new QString(settings.m_reverseAPIAddress));
    }

    if (settings.m_channelMarker)
    {
        if (response.getTetraDemodSettings()->getChannelMarker())
        {
            settings.m_channelMarker->formatTo(response.getTetraDemodSettings()->getChannelMarker());
        }
        else
        {
            SWGSDRangel::SWGChannelMarker *swgChannelMarker = new SWGSDRangel::SWGChannelMarker();
            settings.m_channelMarker->formatTo(swgChannelMarker);
            response.getTetraDemodSettings()->setChannelMarker(swgChannelMarker);
        }
    }

    if (settings.m_rollupState)
    {
        if (response.getTetraDemodSettings()->getRollupState())
        {
            settings.m_rollupState->formatTo(response.getTetraDemodSettings()->getRollupState());
        }
        else
        {
            SWGSDRangel::SWGRollupState *swgRollupState = new SWGSDRangel::SWGRollupState();
            settings.m_rollupState->formatTo(swgRollupState);
            response.getTetraDemodSettings()->setRollupState(swgRollupState);
        }
    }
}

void TetraDemod::webapiFormatChannelReport(SWGSDRangel::SWGChannelReport& response)
{
    if (!m_running) {
        return;
    }

    double magsqAvg, magsqPeak;
    int nbMagsqSamples;
    getMagSqLevels(magsqAvg, magsqPeak, nbMagsqSamples);

    response.getTetraDemodReport()->setChannelPowerDb(CalcDb::dbPower(magsqAvg));
    response.getTetraDemodReport()->setAudioSampleRate(m_basebandSink->getAudioSampleRate());
    response.getTetraDemodReport()->setChannelSampleRate(m_basebandSink->getChannelSampleRate());
    response.getTetraDemodReport()->setLocked(m_basebandSink->isLocked() ? 1 : 0);
    response.getTetraDemodReport()->setCrcOk((qint32) m_basebandSink->getCrcOk());
}

void TetraDemod::webapiReverseSendSettings(const QList<QString>& channelSettingsKeys, const TetraDemodSettings& settings, bool force)
{
    SWGSDRangel::SWGChannelSettings *swgChannelSettings = new SWGSDRangel::SWGChannelSettings();
    webapiFormatChannelSettings(channelSettingsKeys, swgChannelSettings, settings, force);

    QString channelSettingsURL = QString("http://%1:%2/sdrangel/deviceset/%3/channel/%4/settings")
            .arg(settings.m_reverseAPIAddress)
            .arg(settings.m_reverseAPIPort)
            .arg(settings.m_reverseAPIDeviceIndex)
            .arg(settings.m_reverseAPIChannelIndex);
    m_networkRequest.setUrl(QUrl(channelSettingsURL));
    m_networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QBuffer *buffer = new QBuffer();
    buffer->open((QBuffer::ReadWrite));
    buffer->write(swgChannelSettings->asJson().toUtf8());
    buffer->seek(0);

    // Always use PATCH to avoid passing reverse API settings
    QNetworkReply *reply = m_networkManager->sendCustomRequest(m_networkRequest, "PATCH", buffer);
    buffer->setParent(reply);

    delete swgChannelSettings;
}

void TetraDemod::sendChannelSettings(
    const QList<ObjectPipe*>& pipes,
    const QList<QString>& channelSettingsKeys,
    const TetraDemodSettings& settings,
    bool force)
{
    for (const auto& pipe : pipes)
    {
        MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);

        if (messageQueue)
        {
            SWGSDRangel::SWGChannelSettings *swgChannelSettings = new SWGSDRangel::SWGChannelSettings();
            webapiFormatChannelSettings(channelSettingsKeys, swgChannelSettings, settings, force);
            MainCore::MsgChannelSettings *msg = MainCore::MsgChannelSettings::create(
                this,
                channelSettingsKeys,
                swgChannelSettings,
                force
            );
            messageQueue->push(msg);
        }
    }
}

void TetraDemod::webapiFormatChannelSettings(
        const QList<QString>& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings *swgChannelSettings,
        const TetraDemodSettings& settings,
        bool force
)
{
    swgChannelSettings->setDirection(0); // Single sink (Rx)
    swgChannelSettings->setOriginatorChannelIndex(getIndexInDeviceSet());
    swgChannelSettings->setOriginatorDeviceSetIndex(getDeviceSetIndex());
    if (swgChannelSettings->getChannelType()) {
        *swgChannelSettings->getChannelType() = m_channelId;
    } else {
        swgChannelSettings->setChannelType(new QString(m_channelId));
    }
    swgChannelSettings->setTetraDemodSettings(new SWGSDRangel::SWGTetraDemodSettings());
    SWGSDRangel::SWGTetraDemodSettings *swgTetraDemodSettings = swgChannelSettings->getTetraDemodSettings();

    if (channelSettingsKeys.contains("inputFrequencyOffset") || force) {
        swgTetraDemodSettings->setInputFrequencyOffset(settings.m_inputFrequencyOffset);
    }
    if (channelSettingsKeys.contains("rfBandwidth") || force) {
        swgTetraDemodSettings->setRfBandwidth(settings.m_rfBandwidth);
    }
    if (channelSettingsKeys.contains("volume") || force) {
        swgTetraDemodSettings->setVolume(settings.m_volume);
    }
    if (channelSettingsKeys.contains("audioMute") || force) {
        swgTetraDemodSettings->setAudioMute(settings.m_audioMute ? 1 : 0);
    }
    if (channelSettingsKeys.contains("rgbColor") || force) {
        swgTetraDemodSettings->setRgbColor(settings.m_rgbColor);
    }
    if (channelSettingsKeys.contains("title") || force) {
        if (swgTetraDemodSettings->getTitle()) {
            *swgTetraDemodSettings->getTitle() = settings.m_title;
        } else {
            swgTetraDemodSettings->setTitle(new QString(settings.m_title));
        }
    }
    if (channelSettingsKeys.contains("audioDeviceName") || force) {
        if (swgTetraDemodSettings->getAudioDeviceName()) {
            *swgTetraDemodSettings->getAudioDeviceName() = settings.m_audioDeviceName;
        } else {
            swgTetraDemodSettings->setAudioDeviceName(new QString(settings.m_audioDeviceName));
        }
    }
    if (channelSettingsKeys.contains("streamIndex") || force) {
        swgTetraDemodSettings->setStreamIndex(settings.m_streamIndex);
    }

    if (settings.m_channelMarker && (channelSettingsKeys.contains("channelMarker") || force))
    {
        SWGSDRangel::SWGChannelMarker *swgChannelMarker = new SWGSDRangel::SWGChannelMarker();
        settings.m_channelMarker->formatTo(swgChannelMarker);
        swgTetraDemodSettings->setChannelMarker(swgChannelMarker);
    }

    if (settings.m_rollupState && (channelSettingsKeys.contains("rollupState") || force))
    {
        SWGSDRangel::SWGRollupState *swgRollupState = new SWGSDRangel::SWGRollupState();
        settings.m_rollupState->formatTo(swgRollupState);
        swgTetraDemodSettings->setRollupState(swgRollupState);
    }
}

void TetraDemod::networkManagerFinished(QNetworkReply *reply)
{
    QNetworkReply::NetworkError replyError = reply->error();

    if (replyError)
    {
        qWarning() << "TetraDemod::networkManagerFinished:"
                << " error(" << (int) replyError
                << "): " << replyError
                << ": " << reply->errorString();
    }
    else
    {
        QString answer = reply->readAll();
        answer.chop(1); // remove last \n
        qDebug("TetraDemod::networkManagerFinished: reply:\n%s", answer.toStdString().c_str());
    }

    reply->deleteLater();
}

void TetraDemod::handleIndexInDeviceSetChanged(int index)
{
    if (!m_running || (index < 0)) {
        return;
    }

    QString fifoLabel = QString("%1 [%2:%3]")
        .arg(m_channelId)
        .arg(m_deviceAPI->getDeviceSetIndex())
        .arg(index);
    m_basebandSink->setFifoLabel(fifoLabel);
    m_basebandSink->setAudioFifoLabel(fifoLabel);
}

int TetraDemod::getChannelSampleRate() const
{
    return m_basebandSink ? m_basebandSink->getChannelSampleRate() : 0;
}
