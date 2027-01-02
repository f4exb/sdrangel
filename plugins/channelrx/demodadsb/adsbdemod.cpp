///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2020 Jon Beniston, M7RCE                                        //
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

#include <complex.h>

#include <QTime>
#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QBuffer>
#include <QThread>

#include "SWGChannelActions.h"
#include "SWGChannelSettings.h"
#include "SWGWorkspaceInfo.h"
#include "SWGADSBDemodSettings.h"
#include "SWGChannelReport.h"
#include "SWGADSBDemodReport.h"
#include "SWGTargetAzimuthElevation.h"

#include "dsp/dspcommands.h"
#include "dsp/devicesamplemimo.h"
#include "device/deviceapi.h"
#include "settings/serializable.h"
#include "util/db.h"
#include "maincore.h"

#include "adsbdemod.h"
#include "adsbdemodworker.h"
#include "adsbdemodtracker.h"

MESSAGE_CLASS_DEFINITION(ADSBDemod::MsgConfigureADSBDemod, Message)
MESSAGE_CLASS_DEFINITION(ADSBDemod::MsgAircraftReport, Message)
MESSAGE_CLASS_DEFINITION(ADSBDemod::MsgResetStats, Message)

const char* const ADSBDemod::m_channelIdURI = "sdrangel.channel.adsbdemod";
const char* const ADSBDemod::m_channelId = "ADSBDemod";

ADSBDemod::ADSBDemod(DeviceAPI *devieAPI) :
        ChannelAPI(m_channelIdURI, ChannelAPI::StreamSingleSink),
        m_deviceAPI(devieAPI),
        m_basebandSampleRate(0),
        m_centerFrequency(0),
        m_targetAzElValid(false),
        m_targetAzimuth(0.0f),
        m_targetElevation(0.0f),
        m_targetRange(0.0f)
{
    qDebug("ADSBDemod::ADSBDemod");
    setObjectName(m_channelId);

    m_thread = new QThread(this);
    m_thread->setObjectName("ADSBDemodBB");
    m_basebandSink = new ADSBDemodBaseband();
    m_basebandSink->moveToThread(m_thread);

    m_workerThread = new QThread();
    m_worker = new ADSBDemodWorker();
    m_tracker = new ADSBDemodTracker(this);
    m_tracker->setExportWorker(m_worker);
    m_worker->moveToThread(m_workerThread);
    m_tracker->moveToThread(m_workerThread);
    QObject::connect(m_workerThread, &QThread::started, m_worker, &ADSBDemodWorker::startWork);
    QObject::connect(m_workerThread, &QThread::started, m_tracker, &ADSBDemodTracker::startWork);
    QObject::connect(m_workerThread, &QThread::finished, m_worker, &QObject::deleteLater);
    QObject::connect(m_workerThread, &QThread::finished, m_tracker, &QObject::deleteLater);
    m_workerThread->start();

    // Frames are decoded by the tracker, which passes them on for export and logging
    m_basebandSink->setMessageQueueToWorker(m_tracker->getInputMessageQueue());

    applySettings(m_settings, QStringList(), true);

    m_deviceAPI->addChannelSink(this);
    m_deviceAPI->addChannelSinkAPI(this);

    m_networkManager = new QNetworkAccessManager();
    QObject::connect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &ADSBDemod::networkManagerFinished
    );
    QObject::connect(
        this,
        &ChannelAPI::indexInDeviceSetChanged,
        this,
        &ADSBDemod::handleIndexInDeviceSetChanged
    );
}

ADSBDemod::~ADSBDemod()
{
    QObject::disconnect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &ADSBDemod::networkManagerFinished
    );
    delete m_networkManager;
    m_deviceAPI->removeChannelSinkAPI(this);
    m_deviceAPI->removeChannelSink(this, true);
    stop();
    delete m_basebandSink;
    delete m_thread;

    // Nothing pushes to the tracker any more, so the thread can go. The tracker and
    // the worker delete themselves when it finishes
    m_workerThread->quit();
    m_workerThread->wait();
    if (m_workerThread->thread() == QThread::currentThread()) {
        delete m_workerThread;
    } else {
        m_workerThread->deleteLater();
    }
    m_tracker = nullptr;
    m_worker = nullptr;
    m_workerThread = nullptr;
}

void ADSBDemod::setMessageQueueToGUI(MessageQueue* queue)
{
    ChannelAPI::setMessageQueueToGUI(queue);
    m_basebandSink->setMessageQueueToGUI(queue);
    m_tracker->setMessageQueueToGUI(queue);
}

void ADSBDemod::setDeviceAPI(DeviceAPI *deviceAPI)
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

uint32_t ADSBDemod::getNumberOfDeviceStreams() const
{
    return m_deviceAPI->getNbSourceStreams();
}

void ADSBDemod::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end, bool firstOfBurst)
{
    (void) firstOfBurst;
    m_basebandSink->feed(begin, end);
}

void ADSBDemod::start()
{
    qDebug() << "ADSBDemod::start";

    m_basebandSink->reset();
    m_basebandSink->startWork();
    m_thread->start();

    DSPSignalNotification *dspMsg = new DSPSignalNotification(m_basebandSampleRate, m_centerFrequency);
    m_basebandSink->getInputMessageQueue()->push(dspMsg);

    ADSBDemodWorker::MsgConfigureADSBDemodWorker *msg = ADSBDemodWorker::MsgConfigureADSBDemodWorker::create(m_settings, QStringList(), true);
    m_worker->getInputMessageQueue()->push(msg);

    ADSBDemodTracker::MsgConfigureADSBDemodTracker *trackerMsg = ADSBDemodTracker::MsgConfigureADSBDemodTracker::create(m_settings, QStringList(), true);
    m_tracker->getInputMessageQueue()->push(trackerMsg);
}

void ADSBDemod::stop()
{
    qDebug() << "ADSBDemod::stop";
    m_thread->exit();
#ifndef __EMSCRIPTEN__
    m_thread->wait();
#endif
    m_basebandSink->stopWork();
}

bool ADSBDemod::handleMessage(const Message& cmd)
{
    if (MsgConfigureADSBDemod::match(cmd))
    {
        MsgConfigureADSBDemod& cfg = (MsgConfigureADSBDemod&) cmd;
        qDebug() << "ADSBDemod::handleMessage: MsgConfigureADSBDemod";

        applySettings(cfg.getSettings(), cfg.getSettingsKeys(), cfg.getForce());

        return true;
    }
    else if (DSPSignalNotification::match(cmd))
    {
        DSPSignalNotification& notif = (DSPSignalNotification&) cmd;
        m_basebandSampleRate = notif.getSampleRate();
        m_centerFrequency = notif.getCenterFrequency();
        // Forward to the sink
        DSPSignalNotification* rep = new DSPSignalNotification(notif); // make a copy
        qDebug() << "ADSBDemod::handleMessage: DSPSignalNotification";
        m_basebandSink->getInputMessageQueue()->push(rep);
        // Forward to GUI if any
        if (m_guiMessageQueue) {
            m_guiMessageQueue->push(new DSPSignalNotification(notif));
        }
        // And to the tracker, which needs the frequency for the reports it sends
        m_tracker->getInputMessageQueue()->push(new DSPSignalNotification(notif));

        return true;
    }
    else if (MsgAircraftReport::match(cmd))
    {
        MsgAircraftReport& msg = (MsgAircraftReport&) cmd;
        m_aircraftReport = msg.getReport();
        return true;
    }
    else if (MsgResetStats::match(cmd))
    {
        MsgResetStats& msg = (MsgResetStats&) cmd;
        MsgResetStats* rep = new MsgResetStats(msg);
        m_basebandSink->getInputMessageQueue()->push(rep);
        return true;
    }
    else
    {
        return false;
    }
}

void ADSBDemod::applySettings(const ADSBDemodSettings& settings, const QStringList& settingsKeys, bool force)
{
    qDebug() << "ADSBDemod::applySettings:"
            << settings.getDebugString(settingsKeys, force)
            << " force: " << force;

    if (m_settings.m_streamIndex != settings.m_streamIndex)
    {
        if (m_deviceAPI->getSampleMIMO()) // change of stream is possible for MIMO devices only
        {
            m_deviceAPI->removeChannelSinkAPI(this);
            m_deviceAPI->removeChannelSink(this, m_settings.m_streamIndex);
            m_deviceAPI->addChannelSink(this, settings.m_streamIndex);
            m_deviceAPI->addChannelSinkAPI(this);
            m_settings.m_streamIndex = settings.m_streamIndex; // make sure ChannelAPI::getStreamIndex() is consistent
            emit streamIndexChanged(settings.m_streamIndex);
        }
    }

    ADSBDemodBaseband::MsgConfigureADSBDemodBaseband *msg = ADSBDemodBaseband::MsgConfigureADSBDemodBaseband::create(settings, settingsKeys, force);
    m_basebandSink->getInputMessageQueue()->push(msg);

    ADSBDemodWorker::MsgConfigureADSBDemodWorker *workerMsg = ADSBDemodWorker::MsgConfigureADSBDemodWorker::create(settings, settingsKeys, force);
    m_worker->getInputMessageQueue()->push(workerMsg);

    ADSBDemodTracker::MsgConfigureADSBDemodTracker *trackerMsg = ADSBDemodTracker::MsgConfigureADSBDemodTracker::create(settings, settingsKeys, force);
    m_tracker->getInputMessageQueue()->push(trackerMsg);

    if (settings.m_useReverseAPI)
    {
        bool fullUpdate = (settingsKeys.contains("useReverseAPI") && settings.m_useReverseAPI) ||
            settingsKeys.contains("reverseAPIAddress") ||
            settingsKeys.contains("reverseAPIPort") ||
            settingsKeys.contains("reverseAPIDeviceIndex") ||
            settingsKeys.contains("reverseAPIChannelIndex");
        webapiReverseSendSettings(settingsKeys, settings, fullUpdate || force);
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }
}

void ADSBDemod::setCenterFrequency(qint64 frequency)
{
    ADSBDemodSettings settings = m_settings;
    settings.m_inputFrequencyOffset = frequency;
    applySettings(settings, {"inputFrequencyOffset"}, false);

    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgConfigureADSBDemod *msgToGUI = MsgConfigureADSBDemod::create(settings, {"inputFrequencyOffset"}, false);
        m_guiMessageQueue->push(msgToGUI);
    }
}

QByteArray ADSBDemod::serialize() const
{
    return m_settings.serialize();
}

bool ADSBDemod::deserialize(const QByteArray& data)
{
    bool success = true;

    if (!m_settings.deserialize(data))
    {
        m_settings.resetToDefaults();
        success = false;
    }

    MsgConfigureADSBDemod *msg = MsgConfigureADSBDemod::create(m_settings, QStringList(), true);
    m_inputMessageQueue.push(msg);

    return success;
}

int ADSBDemod::webapiSettingsGet(
            SWGSDRangel::SWGChannelSettings& response,
            QString& errorMessage)
{
    (void) errorMessage;
    response.setAdsbDemodSettings(new SWGSDRangel::SWGADSBDemodSettings());
    response.getAdsbDemodSettings()->init();
    webapiFormatChannelSettings(response, m_settings);
    return 200;
}

int ADSBDemod::webapiWorkspaceGet(
        SWGSDRangel::SWGWorkspaceInfo& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setIndex(m_settings.m_workspaceIndex);
    return 200;
}

int ADSBDemod::webapiSettingsPutPatch(
            bool force,
            const QStringList& channelSettingsKeys,
            SWGSDRangel::SWGChannelSettings& response,
            QString& errorMessage)
{
    (void) errorMessage;
    ADSBDemodSettings settings = m_settings;
    webapiUpdateChannelSettings(settings, channelSettingsKeys, response);

    MsgConfigureADSBDemod *msg = MsgConfigureADSBDemod::create(settings, channelSettingsKeys, force);
    m_inputMessageQueue.push(msg);

    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgConfigureADSBDemod *msgToGUI = MsgConfigureADSBDemod::create(settings, channelSettingsKeys, force);
        m_guiMessageQueue->push(msgToGUI);
    }

    webapiFormatChannelSettings(response, settings);

    return 200;
}

void ADSBDemod::webapiUpdateChannelSettings(
        ADSBDemodSettings& settings,
        const QStringList& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings& response)
{
    if (channelSettingsKeys.contains("inputFrequencyOffset")) {
        settings.m_inputFrequencyOffset = response.getAdsbDemodSettings()->getInputFrequencyOffset();
    }
    if (channelSettingsKeys.contains("rfBandwidth")) {
        settings.m_rfBandwidth = response.getAdsbDemodSettings()->getRfBandwidth();
    }
    if (channelSettingsKeys.contains("correlationThreshold")) {
        settings.m_correlationThreshold = response.getAdsbDemodSettings()->getCorrelationThreshold();
    }
    if (channelSettingsKeys.contains("samplesPerBit")) {
        settings.m_samplesPerBit = response.getAdsbDemodSettings()->getSamplesPerBit();
    }
    if (channelSettingsKeys.contains("chipsThreshold")) {
        settings.m_chipsThreshold = response.getAdsbDemodSettings()->getChipsThreshold();
    }
    if (channelSettingsKeys.contains("demodModeS")) {
        settings.m_demodModeS = response.getAdsbDemodSettings()->getDemodModeS() != 0;
    }
    if (channelSettingsKeys.contains("interpolatorPhaseSteps")) {
        settings.m_interpolatorPhaseSteps = response.getAdsbDemodSettings()->getInterpolatorPhaseSteps();
    }
    if (channelSettingsKeys.contains("interpolatorTapsPerPhase")) {
        settings.m_interpolatorTapsPerPhase = response.getAdsbDemodSettings()->getInterpolatorTapsPerPhase();
    }
    if (channelSettingsKeys.contains("removeTimeout")) {
        settings.m_removeTimeout = response.getAdsbDemodSettings()->getRemoveTimeout();
    }
    if (channelSettingsKeys.contains("feedEnabled")) {
        settings.m_feedEnabled = response.getAdsbDemodSettings()->getFeedEnabled() != 0;
    }
    if (channelSettingsKeys.contains("exportClientEnabled")) {
        settings.m_exportClientEnabled = response.getAdsbDemodSettings()->getExportClientEnabled() != 0;
    }
    if (channelSettingsKeys.contains("exportClientHost")) {
        settings.m_exportClientHost = *response.getAdsbDemodSettings()->getExportClientHost();
    }
    if (channelSettingsKeys.contains("exportClientPort")) {
        settings.m_exportClientPort = response.getAdsbDemodSettings()->getExportClientPort();
    }
    if (channelSettingsKeys.contains("exportClientFormat")) {
        settings.m_exportClientFormat = (ADSBDemodSettings::FeedFormat) response.getAdsbDemodSettings()->getExportClientFormat();
    }
    if (channelSettingsKeys.contains("exportServerEnabled")) {
        settings.m_exportServerEnabled = response.getAdsbDemodSettings()->getExportServerEnabled() != 0;
    }
    if (channelSettingsKeys.contains("exportServerPort")) {
        settings.m_exportServerPort = response.getAdsbDemodSettings()->getExportServerPort();
    }
    if (channelSettingsKeys.contains("importEnabled")) {
        settings.m_importEnabled = response.getAdsbDemodSettings()->getImportEnabled() != 0;
    }
    if (channelSettingsKeys.contains("importHost")) {
        settings.m_importHost = *response.getAdsbDemodSettings()->getImportHost();
    }
    if (channelSettingsKeys.contains("importUsername")) {
        settings.m_importClientId = *response.getAdsbDemodSettings()->getImportUsername();
    }
    if (channelSettingsKeys.contains("importPassword")) {
        settings.m_importClientSecret = *response.getAdsbDemodSettings()->getImportPassword();
    }
    if (channelSettingsKeys.contains("importParameters")) {
        settings.m_importParameters = *response.getAdsbDemodSettings()->getImportParameters();
    }
    if (channelSettingsKeys.contains("importPeriod")) {
        settings.m_importPeriod = response.getAdsbDemodSettings()->getImportPeriod();
    }
    if (channelSettingsKeys.contains("importMinLatitude")) {
        settings.m_importMinLatitude = *response.getAdsbDemodSettings()->getImportMinLatitude();
    }
    if (channelSettingsKeys.contains("importMaxLatitude")) {
        settings.m_importMaxLatitude = *response.getAdsbDemodSettings()->getImportMaxLatitude();
    }
    if (channelSettingsKeys.contains("importMinLongitude")) {
        settings.m_importMinLongitude = *response.getAdsbDemodSettings()->getImportMinLongitude();
    }
    if (channelSettingsKeys.contains("importMaxLongitude")) {
        settings.m_importMaxLongitude = *response.getAdsbDemodSettings()->getImportMaxLongitude();
    }
    if (channelSettingsKeys.contains("logFilename")) {
        settings.m_logFilename = *response.getAdsbDemodSettings()->getLogFilename();
    }
    if (channelSettingsKeys.contains("logEnabled")) {
        settings.m_logEnabled = response.getAdsbDemodSettings()->getLogEnabled();
    }
    if (channelSettingsKeys.contains("rgbColor")) {
        settings.m_rgbColor = response.getAdsbDemodSettings()->getRgbColor();
    }
    if (channelSettingsKeys.contains("title")) {
        settings.m_title = *response.getAdsbDemodSettings()->getTitle();
    }
    if (channelSettingsKeys.contains("streamIndex")) {
        settings.m_streamIndex = response.getAdsbDemodSettings()->getStreamIndex();
    }
    if (channelSettingsKeys.contains("useReverseAPI")) {
        settings.m_useReverseAPI = response.getAdsbDemodSettings()->getUseReverseApi() != 0;
    }
    if (channelSettingsKeys.contains("reverseAPIAddress")) {
        settings.m_reverseAPIAddress = *response.getAdsbDemodSettings()->getReverseApiAddress();
    }
    if (channelSettingsKeys.contains("reverseAPIPort")) {
        settings.m_reverseAPIPort = response.getAdsbDemodSettings()->getReverseApiPort();
    }
    if (channelSettingsKeys.contains("reverseAPIDeviceIndex")) {
        settings.m_reverseAPIDeviceIndex = response.getAdsbDemodSettings()->getReverseApiDeviceIndex();
    }
    if (channelSettingsKeys.contains("reverseAPIChannelIndex")) {
        settings.m_reverseAPIChannelIndex = response.getAdsbDemodSettings()->getReverseApiChannelIndex();
    }
    if (settings.m_channelMarker && channelSettingsKeys.contains("channelMarker")) {
        settings.m_channelMarker->updateFrom(channelSettingsKeys, response.getAdsbDemodSettings()->getChannelMarker());
    }
    if (settings.m_rollupState && channelSettingsKeys.contains("rollupState")) {
        settings.m_rollupState->updateFrom(channelSettingsKeys, response.getAdsbDemodSettings()->getRollupState());
    }
}

int ADSBDemod::webapiReportGet(
            SWGSDRangel::SWGChannelReport& response,
            QString& errorMessage)
{
    (void) errorMessage;
    response.setAdsbDemodReport(new SWGSDRangel::SWGADSBDemodReport());
    response.getAdsbDemodReport()->init();
    webapiFormatChannelReport(response);
    return 200;
}

int ADSBDemod::webapiActionsPost(
            const QStringList& channelActionsKeys,
            SWGSDRangel::SWGChannelActions& query,
            QString& errorMessage)
{
    SWGSDRangel::SWGADSBDemodActions *actions = query.getAdsbDemodActions();

    if (!actions)
    {
        errorMessage = "Missing ADSBDemodActions in query";
        return 400;
    }

    if (channelActionsKeys.contains("resetStats") && actions->getResetStats() != 0)
    {
        QMetaObject::invokeMethod(m_tracker, "resetStats", Qt::QueuedConnection);
        return 202;
    }

    errorMessage = "Unknown ADSBDemodActions";
    return 400;
}

void ADSBDemod::webapiFormatChannelSettings(SWGSDRangel::SWGChannelSettings& response, const ADSBDemodSettings& settings)
{
    response.getAdsbDemodSettings()->setInputFrequencyOffset(settings.m_inputFrequencyOffset);
    response.getAdsbDemodSettings()->setRfBandwidth(settings.m_rfBandwidth);
    response.getAdsbDemodSettings()->setCorrelationThreshold(settings.m_correlationThreshold);
    response.getAdsbDemodSettings()->setSamplesPerBit(settings.m_samplesPerBit);
    response.getAdsbDemodSettings()->setChipsThreshold(settings.m_chipsThreshold);
    response.getAdsbDemodSettings()->setDemodModeS(settings.m_demodModeS ? 1 : 0);
    response.getAdsbDemodSettings()->setInterpolatorPhaseSteps(settings.m_interpolatorPhaseSteps);
    response.getAdsbDemodSettings()->setInterpolatorTapsPerPhase(settings.m_interpolatorTapsPerPhase);
    response.getAdsbDemodSettings()->setRemoveTimeout(settings.m_removeTimeout);
    response.getAdsbDemodSettings()->setFeedEnabled(settings.m_feedEnabled ? 1 : 0);
    response.getAdsbDemodSettings()->setExportClientEnabled(settings.m_exportClientEnabled ? 1 : 0);
    if (response.getAdsbDemodSettings()->getExportClientHost()) {
        *response.getAdsbDemodSettings()->getExportClientHost() = settings.m_exportClientHost;
    } else {
        response.getAdsbDemodSettings()->setExportClientHost(new QString(settings.m_exportClientHost));
    }
    response.getAdsbDemodSettings()->setExportClientPort(settings.m_exportClientPort);
    response.getAdsbDemodSettings()->setExportClientFormat((int) settings.m_exportClientFormat);
    response.getAdsbDemodSettings()->setExportServerEnabled(settings.m_exportServerEnabled ? 1 : 0);
    response.getAdsbDemodSettings()->setExportServerPort(settings.m_exportServerPort);
    response.getAdsbDemodSettings()->setImportEnabled(settings.m_importEnabled ? 1 : 0);
    if (response.getAdsbDemodSettings()->getImportHost()) {
        *response.getAdsbDemodSettings()->getImportHost() = settings.m_importHost;
    } else {
        response.getAdsbDemodSettings()->setImportHost(new QString(settings.m_importHost));
    }
    if (response.getAdsbDemodSettings()->getImportUsername()) {
        *response.getAdsbDemodSettings()->getImportUsername() = settings.m_importClientId;
    } else {
        response.getAdsbDemodSettings()->setImportUsername(new QString(settings.m_importClientId));
    }
    if (response.getAdsbDemodSettings()->getImportPassword()) {
        *response.getAdsbDemodSettings()->getImportPassword() = settings.m_importClientSecret;
    } else {
        response.getAdsbDemodSettings()->setImportPassword(new QString(settings.m_importClientSecret));
    }
    if (response.getAdsbDemodSettings()->getImportParameters()) {
        *response.getAdsbDemodSettings()->getImportParameters() = settings.m_importParameters;
    } else {
        response.getAdsbDemodSettings()->setImportParameters(new QString(settings.m_importParameters));
    }
    response.getAdsbDemodSettings()->setImportPeriod(settings.m_importPeriod);
    if (response.getAdsbDemodSettings()->getImportMinLatitude()) {
        *response.getAdsbDemodSettings()->getImportMinLatitude() = settings.m_importMinLatitude;
    } else {
        response.getAdsbDemodSettings()->setImportMinLatitude(new QString(settings.m_importMinLatitude));
    }
    if (response.getAdsbDemodSettings()->getImportMaxLatitude()) {
        *response.getAdsbDemodSettings()->getImportMaxLatitude() = settings.m_importMaxLatitude;
    } else {
        response.getAdsbDemodSettings()->setImportMaxLatitude(new QString(settings.m_importMaxLatitude));
    }
    if (response.getAdsbDemodSettings()->getImportMinLongitude()) {
        *response.getAdsbDemodSettings()->getImportMinLongitude() = settings.m_importMinLongitude;
    } else {
        response.getAdsbDemodSettings()->setImportMinLongitude(new QString(settings.m_importMinLongitude));
    }
    if (response.getAdsbDemodSettings()->getImportMaxLongitude()) {
        *response.getAdsbDemodSettings()->getImportMaxLongitude() = settings.m_importMaxLongitude;
    } else {
        response.getAdsbDemodSettings()->setImportMaxLongitude(new QString(settings.m_importMaxLongitude));
    }
    response.getAdsbDemodSettings()->setRgbColor(settings.m_rgbColor);
    if (response.getAdsbDemodSettings()->getLogFilename()) {
        *response.getAdsbDemodSettings()->getLogFilename() = settings.m_logFilename;
    } else {
        response.getAdsbDemodSettings()->setLogFilename(new QString(settings.m_logFilename));
    }
    response.getAdsbDemodSettings()->setLogEnabled(settings.m_logEnabled);

    if (response.getAdsbDemodSettings()->getTitle()) {
        *response.getAdsbDemodSettings()->getTitle() = settings.m_title;
    } else {
        response.getAdsbDemodSettings()->setTitle(new QString(settings.m_title));
    }

    response.getAdsbDemodSettings()->setStreamIndex(settings.m_streamIndex);
    response.getAdsbDemodSettings()->setUseReverseApi(settings.m_useReverseAPI ? 1 : 0);

    if (response.getAdsbDemodSettings()->getReverseApiAddress()) {
        *response.getAdsbDemodSettings()->getReverseApiAddress() = settings.m_reverseAPIAddress;
    } else {
        response.getAdsbDemodSettings()->setReverseApiAddress(new QString(settings.m_reverseAPIAddress));
    }

    response.getAdsbDemodSettings()->setReverseApiPort(settings.m_reverseAPIPort);
    response.getAdsbDemodSettings()->setReverseApiDeviceIndex(settings.m_reverseAPIDeviceIndex);
    response.getAdsbDemodSettings()->setReverseApiChannelIndex(settings.m_reverseAPIChannelIndex);

    if (settings.m_channelMarker)
    {
        if (response.getAdsbDemodSettings()->getChannelMarker())
        {
            settings.m_channelMarker->formatTo(response.getAdsbDemodSettings()->getChannelMarker());
        }
        else
        {
            SWGSDRangel::SWGChannelMarker *swgChannelMarker = new SWGSDRangel::SWGChannelMarker();
            settings.m_channelMarker->formatTo(swgChannelMarker);
            response.getAdsbDemodSettings()->setChannelMarker(swgChannelMarker);
        }
    }

    if (settings.m_rollupState)
    {
        if (response.getAdsbDemodSettings()->getRollupState())
        {
            settings.m_rollupState->formatTo(response.getAdsbDemodSettings()->getRollupState());
        }
        else
        {
            SWGSDRangel::SWGRollupState *swgRollupState = new SWGSDRangel::SWGRollupState();
            settings.m_rollupState->formatTo(swgRollupState);
            response.getAdsbDemodSettings()->setRollupState(swgRollupState);
        }
    }
}

void ADSBDemod::webapiFormatChannelReport(SWGSDRangel::SWGChannelReport& response)
{
    double magsqAvg, magsqPeak;
    int nbMagsqSamples;
    getMagSqLevels(magsqAvg, magsqPeak, nbMagsqSamples);

    response.getAdsbDemodReport()->setChannelPowerDb(CalcDb::dbPower(magsqAvg));
    response.getAdsbDemodReport()->setChannelSampleRate(m_basebandSink->getChannelSampleRate());

    // Demodulator statistics
    ADSBDemodStats stats = m_basebandSink->getDemodStats();
    SWGSDRangel::SWGADSBDemodStats *swgStats = new SWGSDRangel::SWGADSBDemodStats();
    swgStats->setCorrelatorMatches(stats.m_correlatorMatches);
    swgStats->setAdsbFrames(stats.m_adsbFrames);
    swgStats->setModesFrames(stats.m_modesFrames);
    swgStats->setPreambleFails(stats.m_preambleFails);
    swgStats->setCrcFails(stats.m_crcFails);
    swgStats->setTypeFails(stats.m_typeFails);
    swgStats->setInvalidFails(stats.m_invalidFails);
    swgStats->setIcaoFails(stats.m_icaoFails);
    response.getAdsbDemodReport()->setDemodStats(swgStats);

    if (m_targetAzElValid)
    {
        if (response.getAdsbDemodReport()->getTargetName()) {
            *response.getAdsbDemodReport()->getTargetName() = m_targetName;
        } else {
            response.getAdsbDemodReport()->setTargetName(new QString(m_targetName));
        }
        response.getAdsbDemodReport()->setTargetAzimuth(m_targetAzimuth);
        response.getAdsbDemodReport()->setTargetElevation(m_targetElevation);
        response.getAdsbDemodReport()->setTargetRange(m_targetRange);
    }

    QList<SWGSDRangel::SWGADSBDemodAircraftState *> *list = response.getAdsbDemodReport()->getAircraftState();
    for (const auto& report : m_aircraftReport)
    {
        SWGSDRangel::SWGADSBDemodAircraftState *aircraftState = new SWGSDRangel::SWGADSBDemodAircraftState();
        if (aircraftState->getIcao()) {
            *aircraftState->getIcao() = report.m_icao;
        } else {
            aircraftState->setIcao(new QString(report.m_icao));
        }
        if (aircraftState->getCallsign()) {
            *aircraftState->getCallsign() = report.m_callsign;
        } else {
            aircraftState->setCallsign(new QString(report.m_callsign));
        }
        // Only fields that have been received are set, so that unknown ones are left out of the
        // JSON rather than reported as zero, which is a real position, altitude and speed
        if (report.m_positionValid)
        {
            aircraftState->setLatitude(report.m_latitude);
            aircraftState->setLongitude(report.m_longitude);
        }

        if (report.m_altitudeValid) {
            aircraftState->setAltitude(report.m_altitude);
        }

        if (report.m_groundSpeedValid) {
            aircraftState->setGroundSpeed(report.m_groundSpeed);
        }

        // Extended state: only set fields that were actually received
        if (!report.m_flight.isEmpty()) {
            aircraftState->setFlight(new QString(report.m_flight));
        }
        if (report.m_pressureAltitudeValid) {
            aircraftState->setPressureAltitude(report.m_pressureAltitude);
        }
        if (report.m_headingValid) {
            aircraftState->setHeading(report.m_heading);
        }
        if (report.m_trackValid) {
            aircraftState->setTrack(report.m_track);
        }
        if (report.m_verticalRateValid) {
            aircraftState->setVerticalRate(report.m_verticalRate);
        }
        if (!report.m_emitterCategory.isEmpty()) {
            aircraftState->setEmitterCategory(new QString(report.m_emitterCategory));
        }
        if (!report.m_status.isEmpty()) {
            aircraftState->setStatus(new QString(report.m_status));
        }
        if (report.m_squawk >= 0) {
            aircraftState->setSquawk(report.m_squawk);
        }
        aircraftState->setIdent(report.m_spi ? 1 : 0);
        if (report.m_onSurfaceValid) {
            aircraftState->setOnSurface(report.m_onSurface ? 1 : 0);
        }
        if (report.m_selAltitudeValid) {
            aircraftState->setSelectedAltitude(report.m_selAltitude);
        }
        if (report.m_selHeadingValid) {
            aircraftState->setSelectedHeading(report.m_selHeading);
        }
        if (report.m_trueAirspeedValid) {
            aircraftState->setTrueAirspeed(report.m_trueAirspeed);
        }
        if (report.m_indicatedAirspeedValid) {
            aircraftState->setIndicatedAirspeed(report.m_indicatedAirspeed);
        }
        if (report.m_machValid) {
            aircraftState->setMach(report.m_mach);
        }
        if (report.m_rollValid) {
            aircraftState->setRoll(report.m_roll);
        }
        if (report.m_turnRateValid) {
            aircraftState->setTurnRate(report.m_turnRate);
        }
        if (report.m_positionValid) {
            aircraftState->setRange(report.m_range);
            aircraftState->setAzimuth(report.m_azimuth);
            aircraftState->setElevation(report.m_elevation);
        }
        aircraftState->setAdsbFrames(report.m_adsbFrameCount);
        aircraftState->setModesFrames(report.m_modesFrameCount);
        aircraftState->setNonTransponderFrames(report.m_nonTransponderFrameCount);
        aircraftState->setTisBFrames(report.m_tisBFrameCount);
        aircraftState->setAdsRFrames(report.m_adsrFrameCount);
        if (!report.m_lastSeen.isEmpty()) {
            aircraftState->setLastSeen(new QString(report.m_lastSeen));
        }
        aircraftState->setMinCorrelation(report.m_minCorrelation);
        aircraftState->setMaxCorrelation(report.m_maxCorrelation);
        aircraftState->setCorrelation(report.m_correlation);
        if (report.m_rssiValid) {
            aircraftState->setRssi(report.m_rssi);
        }

        list->append(aircraftState);
    }
}

void ADSBDemod::webapiReverseSendSettings(const QList<QString>& channelSettingsKeys, const ADSBDemodSettings& settings, bool force)
{
    SWGSDRangel::SWGChannelSettings *swgChannelSettings = new SWGSDRangel::SWGChannelSettings();
    swgChannelSettings->setDirection(0); // single sink (Rx)
    swgChannelSettings->setOriginatorChannelIndex(getIndexInDeviceSet());
    swgChannelSettings->setOriginatorDeviceSetIndex(getDeviceSetIndex());
    swgChannelSettings->setChannelType(new QString("ADSBDemod"));
    swgChannelSettings->setAdsbDemodSettings(new SWGSDRangel::SWGADSBDemodSettings());
    SWGSDRangel::SWGADSBDemodSettings *swgADSBDemodSettings = swgChannelSettings->getAdsbDemodSettings();

    // transfer data that has been modified. When force is on transfer all data except reverse API data

    if (channelSettingsKeys.contains("inputFrequencyOffset") || force) {
        swgADSBDemodSettings->setInputFrequencyOffset(settings.m_inputFrequencyOffset);
    }
    if (channelSettingsKeys.contains("rfBandwidth") || force) {
        swgADSBDemodSettings->setRfBandwidth(settings.m_rfBandwidth);
    }
    if (channelSettingsKeys.contains("correlationThreshold") || force) {
        swgADSBDemodSettings->setCorrelationThreshold(settings.m_correlationThreshold);
    }
    if (channelSettingsKeys.contains("samplesPerBit") || force) {
        swgADSBDemodSettings->setSamplesPerBit(settings.m_samplesPerBit);
    }
    if (channelSettingsKeys.contains("demodModeS") || force) {
        swgADSBDemodSettings->setDemodModeS(settings.m_demodModeS ? 1 : 0);
    }
    if (channelSettingsKeys.contains("interpolatorPhaseSteps") || force) {
        swgADSBDemodSettings->setInterpolatorPhaseSteps(settings.m_interpolatorPhaseSteps);
    }
    if (channelSettingsKeys.contains("interpolatorTapsPerPhase") || force) {
        swgADSBDemodSettings->setInterpolatorTapsPerPhase(settings.m_interpolatorTapsPerPhase);
    }
    if (channelSettingsKeys.contains("removeTimeout") || force) {
        swgADSBDemodSettings->setRemoveTimeout(settings.m_removeTimeout);
    }
    if (channelSettingsKeys.contains("feedEnabled") || force) {
        swgADSBDemodSettings->setFeedEnabled(settings.m_feedEnabled ? 1 : 0);
    }
    if (channelSettingsKeys.contains("exportClientEnabled") || force) {
        swgADSBDemodSettings->setExportClientEnabled(settings.m_exportClientEnabled ? 1 : 0);
    }
    if (channelSettingsKeys.contains("exportClientHost") || force) {
        swgADSBDemodSettings->setExportClientHost(new QString(settings.m_exportClientHost));
    }
    if (channelSettingsKeys.contains("exportClientPort") || force) {
        swgADSBDemodSettings->setExportClientPort(settings.m_exportClientPort);
    }
    if (channelSettingsKeys.contains("exportClientFormat") || force) {
        swgADSBDemodSettings->setExportClientFormat((int) settings.m_exportClientFormat);
    }
    if (channelSettingsKeys.contains("exportServerEnabled") || force) {
        swgADSBDemodSettings->setExportServerEnabled(settings.m_exportServerEnabled ? 1 : 0);
    }
    if (channelSettingsKeys.contains("exportServerPort") || force) {
        swgADSBDemodSettings->setExportServerPort(settings.m_exportServerPort);
    }
    if (channelSettingsKeys.contains("importEnabled") || force) {
        swgADSBDemodSettings->setImportEnabled(settings.m_importEnabled ? 1 : 0);
    }
    if (channelSettingsKeys.contains("importHost") || force) {
        swgADSBDemodSettings->setImportHost(new QString(settings.m_importHost));
    }
    if (channelSettingsKeys.contains("importUsername") || force) {
        swgADSBDemodSettings->setImportUsername(new QString(settings.m_importClientId));
    }
    if (channelSettingsKeys.contains("importPassword") || force) {
        swgADSBDemodSettings->setImportPassword(new QString(settings.m_importClientSecret));
    }
    if (channelSettingsKeys.contains("importParameters") || force) {
        swgADSBDemodSettings->setImportParameters(new QString(settings.m_importParameters));
    }
    if (channelSettingsKeys.contains("importPeriod") || force) {
        swgADSBDemodSettings->setImportPeriod(settings.m_importPeriod);
    }
    if (channelSettingsKeys.contains("importMinLatitude") || force) {
        swgADSBDemodSettings->setImportMinLatitude(new QString(settings.m_importMinLatitude));
    }
    if (channelSettingsKeys.contains("importMaxLatitude") || force) {
        swgADSBDemodSettings->setImportMaxLatitude(new QString(settings.m_importMaxLatitude));
    }
    if (channelSettingsKeys.contains("importMinLongitude") || force) {
        swgADSBDemodSettings->setImportMinLongitude(new QString(settings.m_importMinLongitude));
    }
    if (channelSettingsKeys.contains("importMaxLongitude") || force) {
        swgADSBDemodSettings->setImportMaxLongitude(new QString(settings.m_importMaxLongitude));
    }
    if (channelSettingsKeys.contains("logFilename") || force) {
        swgADSBDemodSettings->setLogFilename(new QString(settings.m_logFilename));
    }
    if (channelSettingsKeys.contains("logEnabled") || force) {
        swgADSBDemodSettings->setLogEnabled(settings.m_logEnabled);
    }
    if (channelSettingsKeys.contains("rgbColor") || force) {
        swgADSBDemodSettings->setRgbColor(settings.m_rgbColor);
    }
    if (channelSettingsKeys.contains("title") || force) {
        swgADSBDemodSettings->setTitle(new QString(settings.m_title));
    }
    if (channelSettingsKeys.contains("streamIndex") || force) {
        swgADSBDemodSettings->setStreamIndex(settings.m_streamIndex);
    }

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

void ADSBDemod::networkManagerFinished(QNetworkReply *reply)
{
    QNetworkReply::NetworkError replyError = reply->error();

    if (replyError)
    {
        qWarning() << "ADSBDemod::networkManagerFinished:"
                << " error(" << (int) replyError
                << "): " << replyError
                << ": " << reply->errorString();
    }
    else
    {
        QString answer = reply->readAll();
        answer.chop(1); // remove last \n
        qDebug("ADSBDemod::networkManagerFinished: reply:\n%s", answer.toStdString().c_str());
    }

    reply->deleteLater();
}

void ADSBDemod::setTarget(const QString& name, float targetAzimuth, float targetElevation, float targetRange)
{
    m_targetAzimuth = targetAzimuth;
    m_targetElevation = targetElevation;
    m_targetRange = targetRange;
    m_targetName = name;
    m_targetAzElValid = true;

    // Send to Rotator Controllers
    QList<ObjectPipe*> rotatorPipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(this, "target", rotatorPipes);

    for (const auto& pipe : rotatorPipes)
    {
        MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);
        SWGSDRangel::SWGTargetAzimuthElevation *swgTarget = new SWGSDRangel::SWGTargetAzimuthElevation();
        swgTarget->setName(new QString(name));
        swgTarget->setAzimuth(targetAzimuth);
        swgTarget->setElevation(targetElevation);
        messageQueue->push(MainCore::MsgTargetAzimuthElevation::create(this, swgTarget));
    }
}

void ADSBDemod::handleIndexInDeviceSetChanged(int index)
{
    if (index < 0) {
        return;
    }

    QString fifoLabel = QString("%1 [%2:%3]")
        .arg(m_channelId)
        .arg(m_deviceAPI->getDeviceSetIndex())
        .arg(index);
    m_basebandSink->setFifoLabel(fifoLabel);
}

int ADSBDemod::getChannelSampleRate() const
{
    return m_basebandSink ? m_basebandSink->getChannelSampleRate() : 0;
}
