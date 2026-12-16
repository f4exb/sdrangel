///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2020 Kacper Michajłow <kasper93@gmail.com>                      //
// Copyright (C) 2022 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#include "boost/format.hpp"
#include "util/rds.h"

#include <QTime>
#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QBuffer>
#include <QThread>

#include "SWGChannelSettings.h"
#include "SWGWorkspaceInfo.h"
#include "SWGBFMDemodSettings.h"
#include "SWGChannelReport.h"
#include "SWGBFMDemodReport.h"
#include "SWGRDSReport.h"
#include "SWGBFMDemodSCASettings.h"
#include "SWGBFMDemodSCAReport.h"

#include "dsp/dspcommands.h"
#include "dsp/devicesamplemimo.h"
#include "device/deviceapi.h"
#include "util/db.h"
#include "maincore.h"

#include "bfmdemod.h"

MESSAGE_CLASS_DEFINITION(BFMDemod::MsgConfigureBFMDemod, Message)

const char* const BFMDemod::m_channelIdURI = "sdrangel.channel.bfm";
const char* const BFMDemod::m_channelId = "BFMDemod";
const int BFMDemod::m_udpBlockSize = 512;

BFMDemod::BFMDemod(DeviceAPI *deviceAPI) :
    ChannelAPI(m_channelIdURI, ChannelAPI::StreamSingleSink),
    m_deviceAPI(deviceAPI),
    m_thread(nullptr),
    m_basebandSink(nullptr),
    m_running(false),
    m_spectrumVis(SDR_RX_SCALEF),
    m_basebandSampleRate(0)
{
	setObjectName(m_channelId);
	applySettings(QStringList(), m_settings, true);

    m_deviceAPI->addChannelSink(this);
    m_deviceAPI->addChannelSinkAPI(this);

    m_networkManager = new QNetworkAccessManager();
    QObject::connect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &BFMDemod::networkManagerFinished
    );
    QObject::connect(
        this,
        &ChannelAPI::indexInDeviceSetChanged,
        this,
        &BFMDemod::handleIndexInDeviceSetChanged
    );
}

BFMDemod::~BFMDemod()
{
    QObject::disconnect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &BFMDemod::networkManagerFinished
    );
    delete m_networkManager;

    m_deviceAPI->removeChannelSinkAPI(this);
    m_deviceAPI->removeChannelSink(this, true);
    stop();
}

void BFMDemod::setDeviceAPI(DeviceAPI *deviceAPI)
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

uint32_t BFMDemod::getNumberOfDeviceStreams() const
{
    return m_deviceAPI->getNbSourceStreams();
}

void BFMDemod::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end, bool firstOfBurst)
{
    (void) firstOfBurst;
    m_basebandSink->feed(begin, end);
}

void BFMDemod::start()
{
    if (m_running) {
        return;
    }

    QMutexLocker locker(&m_sinkMutex);

    qDebug() << "BFMDemod::start";
    m_thread = new QThread();
    m_thread->setObjectName("BFMDemod");
    m_basebandSink = new BFMDemodBaseband();
    m_basebandSink->setSpectrumSink(&m_spectrumVis);
    m_basebandSink->setChannel(this);
    m_basebandSink->moveToThread(m_thread);
    m_basebandSink->setMessageQueueToGUI(getMessageQueueToGUI());

    QObject::connect(m_thread, &QThread::finished, m_basebandSink, &QObject::deleteLater);

    m_basebandSink->reset();
    m_basebandSink->startWork();
    m_thread->start();

    DSPSignalNotification *dspMsg = new DSPSignalNotification(m_basebandSampleRate, 0);
    m_basebandSink->getInputMessageQueue()->push(dspMsg);

    BFMDemodBaseband::MsgConfigureBFMDemodBaseband *msg = BFMDemodBaseband::MsgConfigureBFMDemodBaseband::create(QStringList(), m_settings, true);
    m_basebandSink->getInputMessageQueue()->push(msg);

    SpectrumSettings spectrumSettings = m_spectrumVis.getSettings();
    spectrumSettings.m_ssb = true;
    SpectrumVis::MsgConfigureSpectrumVis *visMsg = SpectrumVis::MsgConfigureSpectrumVis::create(spectrumSettings, false);
    m_spectrumVis.getInputMessageQueue()->push(visMsg);

    m_running = true;
}

void BFMDemod::stop()
{
    if (!m_running) {
        return;
    }

    QMutexLocker locker(&m_sinkMutex);

    qDebug() << "BFMDemod::stop";
    m_running = false;
    m_thread->quit();
    m_thread->wait();
    if (m_thread->thread() == QThread::currentThread()) {
        delete m_thread;
    } else {
        m_thread->deleteLater();
    }
    m_thread = nullptr;
    m_basebandSink = nullptr; // Freed by deleteLater when the thread finished
}

bool BFMDemod::copyRDSParser(RDSParser& out)
{
    QMutexLocker locker(&m_sinkMutex);

    if (!m_running || !m_basebandSink) {
        return false;
    }

    m_basebandSink->copyRDSParser(out); // Under the sink's parser mutex: the decoder writes it meanwhile
    return true;
}

bool BFMDemod::takeRDSStationChanged()
{
    QMutexLocker locker(&m_sinkMutex);

    if (!m_running || !m_basebandSink) {
        return false;
    }

    return m_basebandSink->takeRDSStationChanged();
}

void BFMDemod::clearRDSParser()
{
    QMutexLocker locker(&m_sinkMutex);

    if (m_running && m_basebandSink) {
        m_basebandSink->clearRDSParser();
    }
}

bool BFMDemod::handleMessage(const Message& cmd)
{
    if (MsgConfigureBFMDemod::match(cmd))
    {
        MsgConfigureBFMDemod& cfg = (MsgConfigureBFMDemod&) cmd;
        qDebug() << "BFMDemod::handleMessage: MsgConfigureBFMDemod";

        applySettings(cfg.getSettingsKeys(), cfg.getSettings(), cfg.getForce());

        return true;
    }
    else if (DSPSignalNotification::match(cmd))
    {
        DSPSignalNotification& notif = (DSPSignalNotification&) cmd;
        m_basebandSampleRate = notif.getSampleRate();
        // Forward to the sink
        withSink([&notif](BFMDemodBaseband *sink) {
            qDebug() << "BFMDemod::handleMessage: DSPSignalNotification";
            sink->getInputMessageQueue()->push(new DSPSignalNotification(notif)); // make a copy
        });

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
	else
	{
    	return false;
	}
}

void BFMDemod::sendSampleRateToDemodAnalyzer()
{
    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(this, "reportdemod", pipes);

    for (const auto& pipe : pipes)
    {
        MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);
        if (messageQueue) {
            messageQueue->push(MainCore::MsgChannelDemodReport::create(this, getAudioSampleRate()));
        }
    }
}

void BFMDemod::setCenterFrequency(qint64 frequency)
{
    BFMDemodSettings settings = m_settings;
    settings.m_inputFrequencyOffset = frequency;
    applySettings(QStringList({"inputFrequencyOffset"}), settings, false);

    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgConfigureBFMDemod *msgToGUI = MsgConfigureBFMDemod::create(QStringList({"inputFrequencyOffset"}), settings, false);
        m_guiMessageQueue->push(msgToGUI);
    }
}

void BFMDemod::applySettings(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force)
{
    qDebug() << "BFMDemod::applySettings: MsgConfigureBFMDemod:" << settings.getDebugString(settingsKeys, force);

    if (settingsKeys.contains("streamIndex") && (settings.m_streamIndex != m_settings.m_streamIndex))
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

    withSink([&settingsKeys, &settings, force](BFMDemodBaseband *sink) {
        sink->getInputMessageQueue()->push(BFMDemodBaseband::MsgConfigureBFMDemodBaseband::create(settingsKeys, settings, force));
    });

    if (settings.m_useReverseAPI)
    {
        bool fullUpdate = ((settingsKeys.contains("useReverseAPI") && (m_settings.m_useReverseAPI != settings.m_useReverseAPI)) && settings.m_useReverseAPI) ||
                (settingsKeys.contains("reverseAPIAddress") && (m_settings.m_reverseAPIAddress != settings.m_reverseAPIAddress)) ||
                (settingsKeys.contains("reverseAPIPort") && (m_settings.m_reverseAPIPort != settings.m_reverseAPIPort)) ||
                (settingsKeys.contains("reverseAPIDeviceIndex") && (m_settings.m_reverseAPIDeviceIndex != settings.m_reverseAPIDeviceIndex)) ||
                (settingsKeys.contains("reverseAPIChannelIndex") && (m_settings.m_reverseAPIChannelIndex != settings.m_reverseAPIChannelIndex));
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

QByteArray BFMDemod::serialize() const
{
    return m_settings.serialize();
}

bool BFMDemod::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data))
    {
        MsgConfigureBFMDemod *msg = MsgConfigureBFMDemod::create(QStringList(), m_settings, true);
        m_inputMessageQueue.push(msg);
        return true;
    }
    else
    {
        m_settings.resetToDefaults();
        MsgConfigureBFMDemod *msg = MsgConfigureBFMDemod::create(QStringList(), m_settings, true);
        m_inputMessageQueue.push(msg);
        return false;
    }
}

int BFMDemod::webapiSettingsGet(
        SWGSDRangel::SWGChannelSettings& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setBfmDemodSettings(new SWGSDRangel::SWGBFMDemodSettings());
    response.getBfmDemodSettings()->init();
    webapiFormatChannelSettings(response, m_settings);
    return 200;
}

int BFMDemod::webapiWorkspaceGet(
        SWGSDRangel::SWGWorkspaceInfo& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setIndex(m_settings.m_workspaceIndex);
    return 200;
}

int BFMDemod::webapiSettingsPutPatch(
        bool force,
        const QStringList& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings& response,
        QString& errorMessage)
{
    (void) errorMessage;
    BFMDemodSettings settings = m_settings;
    webapiUpdateChannelSettings(settings, channelSettingsKeys, response);
    // The API names SCA receiver i "sca[i]" and the settings name it "sca1", "sca2"
    QStringList keys = channelSettingsKeys;

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        if (channelSettingsKeys.contains(QString("sca[%1]").arg(i))) {
            keys.append(BFMDemodSettings::scaKey(i));
        }
    }

    MsgConfigureBFMDemod *msg = MsgConfigureBFMDemod::create(keys, settings, force);
    m_inputMessageQueue.push(msg);

    qDebug("BFMDemod::webapiSettingsPutPatch: forward to GUI: %p", m_guiMessageQueue);
    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgConfigureBFMDemod *msgToGUI = MsgConfigureBFMDemod::create(keys, settings, force);
        m_guiMessageQueue->push(msgToGUI);
    }

    webapiFormatChannelSettings(response, settings);

    return 200;
}

void BFMDemod::webapiUpdateChannelSettings(
        BFMDemodSettings& settings,
        const QStringList& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings& response)
{
    if (channelSettingsKeys.contains("inputFrequencyOffset")) {
        settings.m_inputFrequencyOffset = response.getBfmDemodSettings()->getInputFrequencyOffset();
    }
    if (channelSettingsKeys.contains("rfBandwidth")) {
        settings.m_rfBandwidth = response.getBfmDemodSettings()->getRfBandwidth();
    }
    if (channelSettingsKeys.contains("afBandwidth")) {
        settings.m_afBandwidth = response.getBfmDemodSettings()->getAfBandwidth();
    }
    if (channelSettingsKeys.contains("deEmphasis"))
    {
        int deEmphasis = response.getBfmDemodSettings()->getDeEmphasis();
        if (deEmphasis >= 0 && deEmphasis < 2) {
            settings.m_deEmphasis = static_cast<BFMDemodSettings::DeEmphasis>(deEmphasis);
        }
    }
    if (channelSettingsKeys.contains("volume")) {
        settings.m_volume = response.getBfmDemodSettings()->getVolume();
    }
    if (channelSettingsKeys.contains("squelch")) {
        settings.m_squelch = response.getBfmDemodSettings()->getSquelch();
    }
    if (channelSettingsKeys.contains("audioMute")) {
        settings.m_audioMute = response.getBfmDemodSettings()->getAudioMute() != 0;
    }
    if (channelSettingsKeys.contains("audioStereo")) {
        settings.m_audioStereo = response.getBfmDemodSettings()->getAudioStereo() != 0;
    }
    if (channelSettingsKeys.contains("lsbStereo")) {
        settings.m_lsbStereo = response.getBfmDemodSettings()->getLsbStereo() != 0;
    }
    if (channelSettingsKeys.contains("stereoBlend")) {
        settings.m_stereoBlend = response.getBfmDemodSettings()->getStereoBlend() != 0;
    }
    if (channelSettingsKeys.contains("highBlend")) {
        settings.m_highBlend = response.getBfmDemodSettings()->getHighBlend() != 0;
    }
    if (channelSettingsKeys.contains("softMute")) {
        settings.m_softMute = response.getBfmDemodSettings()->getSoftMute() != 0;
    }
    if (channelSettingsKeys.contains("blendStereoCNR")) {
        settings.m_blendStereoCNR = response.getBfmDemodSettings()->getBlendStereoCnr();
    }
    if (channelSettingsKeys.contains("blendMonoCNR")) {
        settings.m_blendMonoCNR = response.getBfmDemodSettings()->getBlendMonoCnr();
    }
    if (channelSettingsKeys.contains("highBlendMonoCNR")) {
        settings.m_highBlendMonoCNR = response.getBfmDemodSettings()->getHighBlendMonoCnr();
    }
    if (channelSettingsKeys.contains("softMuteCNR")) {
        settings.m_softMuteCNR = response.getBfmDemodSettings()->getSoftMuteCnr();
    }
    if (channelSettingsKeys.contains("blendAttack")) {
        settings.m_blendAttack = response.getBfmDemodSettings()->getBlendAttack();
    }
    if (channelSettingsKeys.contains("blendRelease")) {
        settings.m_blendRelease = response.getBfmDemodSettings()->getBlendRelease();
    }
    if (channelSettingsKeys.contains("showPilot")) {
        settings.m_showPilot = response.getBfmDemodSettings()->getShowPilot() != 0;
    }
    if (channelSettingsKeys.contains("rdsActive")) {
        settings.m_rdsActive = response.getBfmDemodSettings()->getRdsActive() != 0;
    }

    QList<SWGSDRangel::SWGBFMDemodSCASettings*> *scaList = response.getBfmDemodSettings()->getSca();

    for (int i = 0; scaList && (i < std::min((int) scaList->size(), (int) BFMDemodSettings::m_nbSCA)); i++)
    {
        SWGSDRangel::SWGBFMDemodSCASettings *swg = scaList->at(i);
        BFMDemodSCASettings& sca = settings.m_sca[i];
        auto has = [&](const char *field) { return channelSettingsKeys.contains(QString("sca[%1].%2").arg(i).arg(field)); };

        if (has("enabled")) {
            sca.m_subcarrier.m_enabled = swg->getEnabled() != 0;
        }
        if (has("frequency")) {
            sca.m_subcarrier.m_frequency = swg->getFrequency();
        }
        if (has("deviation")) {
            sca.m_subcarrier.m_deviation = swg->getDeviation();
        }
        if (has("audioBandwidth")) {
            sca.m_subcarrier.m_audioBandwidth = swg->getAudioBandwidth();
        }
        if (has("emphasis")) {
            sca.m_subcarrier.m_emphasis = swg->getEmphasis();
        }
        if (has("audioDeviceName") && swg->getAudioDeviceName()) {
            sca.m_audioDeviceName = *swg->getAudioDeviceName();
        }
        if (has("audioChannel")) {
            sca.m_audioChannel = (BFMDemodSCASettings::AudioChannel) std::clamp(swg->getAudioChannel(), 0, 2);
        }
        if (has("audioMute")) {
            sca.m_audioMute = swg->getAudioMute() != 0;
        }

        sca.m_subcarrier.bound();
    }

    if (channelSettingsKeys.contains("rgbColor")) {
        settings.m_rgbColor = response.getBfmDemodSettings()->getRgbColor();
    }
    if (channelSettingsKeys.contains("title")) {
        settings.m_title = *response.getBfmDemodSettings()->getTitle();
    }
    if (channelSettingsKeys.contains("audioDeviceName")) {
        settings.m_audioDeviceName = *response.getBfmDemodSettings()->getAudioDeviceName();
    }
    if (channelSettingsKeys.contains("streamIndex")) {
        settings.m_streamIndex = response.getBfmDemodSettings()->getStreamIndex();
    }
    if (channelSettingsKeys.contains("useReverseAPI")) {
        settings.m_useReverseAPI = response.getBfmDemodSettings()->getUseReverseApi() != 0;
    }
    if (channelSettingsKeys.contains("reverseAPIAddress")) {
        settings.m_reverseAPIAddress = *response.getBfmDemodSettings()->getReverseApiAddress();
    }
    if (channelSettingsKeys.contains("reverseAPIPort")) {
        settings.m_reverseAPIPort = response.getBfmDemodSettings()->getReverseApiPort();
    }
    if (channelSettingsKeys.contains("reverseAPIDeviceIndex")) {
        settings.m_reverseAPIDeviceIndex = response.getBfmDemodSettings()->getReverseApiDeviceIndex();
    }
    if (channelSettingsKeys.contains("reverseAPIChannelIndex")) {
        settings.m_reverseAPIChannelIndex = response.getBfmDemodSettings()->getReverseApiChannelIndex();
    }
    if (settings.m_spectrumGUI && channelSettingsKeys.contains("spectrumConfig")) {
        settings.m_spectrumGUI->updateFrom(channelSettingsKeys, response.getBfmDemodSettings()->getSpectrumConfig());
    }
    if (settings.m_channelMarker && channelSettingsKeys.contains("channelMarker")) {
        settings.m_channelMarker->updateFrom(channelSettingsKeys, response.getBfmDemodSettings()->getChannelMarker());
    }
    if (settings.m_rollupState && channelSettingsKeys.contains("rollupState")) {
        settings.m_rollupState->updateFrom(channelSettingsKeys, response.getBfmDemodSettings()->getRollupState());
    }
}

void BFMDemod::webapiFormatSCASettings(SWGSDRangel::SWGBFMDemodSettings *swg, const BFMDemodSettings& settings)
{
    QList<SWGSDRangel::SWGBFMDemodSCASettings*> *list = swg->getSca();

    if (list)
    {
        qDeleteAll(*list);
        list->clear();
    }
    else
    {
        list = new QList<SWGSDRangel::SWGBFMDemodSCASettings*>();
    }

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        const BFMDemodSCASettings& sca = settings.m_sca[i];
        SWGSDRangel::SWGBFMDemodSCASettings *s = new SWGSDRangel::SWGBFMDemodSCASettings();
        s->init();
        s->setEnabled(sca.m_subcarrier.m_enabled ? 1 : 0);
        s->setFrequency(sca.m_subcarrier.m_frequency);
        s->setDeviation(sca.m_subcarrier.m_deviation);
        s->setAudioBandwidth(sca.m_subcarrier.m_audioBandwidth);
        s->setEmphasis(sca.m_subcarrier.m_emphasis);
        *s->getAudioDeviceName() = sca.m_audioDeviceName;
        s->setAudioChannel((int) sca.m_audioChannel);
        s->setAudioMute(sca.m_audioMute ? 1 : 0);
        list->append(s);
    }

    swg->setSca(list);
}

int BFMDemod::webapiReportGet(
        SWGSDRangel::SWGChannelReport& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setBfmDemodReport(new SWGSDRangel::SWGBFMDemodReport());
    response.getBfmDemodReport()->init();
    webapiFormatChannelReport(response);
    return 200;
}

void BFMDemod::webapiFormatChannelSettings(SWGSDRangel::SWGChannelSettings& response, const BFMDemodSettings& settings)
{
    response.getBfmDemodSettings()->setInputFrequencyOffset(settings.m_inputFrequencyOffset);
    response.getBfmDemodSettings()->setRfBandwidth(settings.m_rfBandwidth);
    response.getBfmDemodSettings()->setAfBandwidth(settings.m_afBandwidth);
    response.getBfmDemodSettings()->setDeEmphasis(static_cast<int>(settings.m_deEmphasis));
    response.getBfmDemodSettings()->setVolume(settings.m_volume);
    response.getBfmDemodSettings()->setSquelch(settings.m_squelch);
    response.getBfmDemodSettings()->setAudioMute(settings.m_audioMute ? 1 : 0);
    response.getBfmDemodSettings()->setAudioStereo(settings.m_audioStereo ? 1 : 0);
    response.getBfmDemodSettings()->setLsbStereo(settings.m_lsbStereo ? 1 : 0);
    response.getBfmDemodSettings()->setStereoBlend(settings.m_stereoBlend ? 1 : 0);
    response.getBfmDemodSettings()->setHighBlend(settings.m_highBlend ? 1 : 0);
    response.getBfmDemodSettings()->setSoftMute(settings.m_softMute ? 1 : 0);
    response.getBfmDemodSettings()->setBlendStereoCnr(settings.m_blendStereoCNR);
    response.getBfmDemodSettings()->setBlendMonoCnr(settings.m_blendMonoCNR);
    response.getBfmDemodSettings()->setHighBlendMonoCnr(settings.m_highBlendMonoCNR);
    response.getBfmDemodSettings()->setSoftMuteCnr(settings.m_softMuteCNR);
    response.getBfmDemodSettings()->setBlendAttack(settings.m_blendAttack);
    response.getBfmDemodSettings()->setBlendRelease(settings.m_blendRelease);
    response.getBfmDemodSettings()->setShowPilot(settings.m_showPilot ? 1 : 0);
    response.getBfmDemodSettings()->setRdsActive(settings.m_rdsActive ? 1 : 0);
    webapiFormatSCASettings(response.getBfmDemodSettings(), settings);
    response.getBfmDemodSettings()->setRgbColor(settings.m_rgbColor);

    if (response.getBfmDemodSettings()->getTitle()) {
        *response.getBfmDemodSettings()->getTitle() = settings.m_title;
    } else {
        response.getBfmDemodSettings()->setTitle(new QString(settings.m_title));
    }

    if (response.getBfmDemodSettings()->getAudioDeviceName()) {
        *response.getBfmDemodSettings()->getAudioDeviceName() = settings.m_audioDeviceName;
    } else {
        response.getBfmDemodSettings()->setAudioDeviceName(new QString(settings.m_audioDeviceName));
    }

    response.getBfmDemodSettings()->setStreamIndex(settings.m_streamIndex);
    response.getBfmDemodSettings()->setUseReverseApi(settings.m_useReverseAPI ? 1 : 0);

    if (response.getBfmDemodSettings()->getReverseApiAddress()) {
        *response.getBfmDemodSettings()->getReverseApiAddress() = settings.m_reverseAPIAddress;
    } else {
        response.getBfmDemodSettings()->setReverseApiAddress(new QString(settings.m_reverseAPIAddress));
    }

    response.getBfmDemodSettings()->setReverseApiPort(settings.m_reverseAPIPort);
    response.getBfmDemodSettings()->setReverseApiDeviceIndex(settings.m_reverseAPIDeviceIndex);
    response.getBfmDemodSettings()->setReverseApiChannelIndex(settings.m_reverseAPIChannelIndex);

    if (settings.m_spectrumGUI)
    {
        if (response.getBfmDemodSettings()->getSpectrumConfig())
        {
            settings.m_spectrumGUI->formatTo(response.getBfmDemodSettings()->getSpectrumConfig());
        }
        else
        {
            SWGSDRangel::SWGGLSpectrum *swgGLSpectrum = new SWGSDRangel::SWGGLSpectrum();
            settings.m_spectrumGUI->formatTo(swgGLSpectrum);
            response.getBfmDemodSettings()->setSpectrumConfig(swgGLSpectrum);
        }
    }

    if (settings.m_channelMarker)
    {
        if (response.getBfmDemodSettings()->getChannelMarker())
        {
            settings.m_channelMarker->formatTo(response.getBfmDemodSettings()->getChannelMarker());
        }
        else
        {
            SWGSDRangel::SWGChannelMarker *swgChannelMarker = new SWGSDRangel::SWGChannelMarker();
            settings.m_channelMarker->formatTo(swgChannelMarker);
            response.getBfmDemodSettings()->setChannelMarker(swgChannelMarker);
        }
    }

    if (settings.m_rollupState)
    {
        if (response.getBfmDemodSettings()->getRollupState())
        {
            settings.m_rollupState->formatTo(response.getBfmDemodSettings()->getRollupState());
        }
        else
        {
            SWGSDRangel::SWGRollupState *swgRollupState = new SWGSDRangel::SWGRollupState();
            settings.m_rollupState->formatTo(swgRollupState);
            response.getBfmDemodSettings()->setRollupState(swgRollupState);
        }
    }
}

void BFMDemod::webapiFormatChannelReport(SWGSDRangel::SWGChannelReport& response)
{
    if (!m_running) {
        return;
    }

    double magsqAvg, magsqPeak;
    int nbMagsqSamples;
    getMagSqLevels(magsqAvg, magsqPeak, nbMagsqSamples);

    response.getBfmDemodReport()->setChannelPowerDb(CalcDb::dbPower(magsqAvg));
    response.getBfmDemodReport()->setSquelch(fromSink(0, [](const BFMDemodBaseband *sink) { return sink->getSquelchState(); }) > 0 ? 1 : 0);
    response.getBfmDemodReport()->setAudioSampleRate(getAudioSampleRate());
    response.getBfmDemodReport()->setChannelSampleRate(getChannelSampleRate());
    response.getBfmDemodReport()->setPilotLocked(getPilotLock() ? 1 : 0);
    response.getBfmDemodReport()->setPilotPowerDb(CalcDb::dbPower(getPilotLevel()));

    if (m_settings.m_rdsActive)
    {
        response.getBfmDemodReport()->setRdsReport(new SWGSDRangel::SWGRDSReport());
        webapiFormatRDSReport(response.getBfmDemodReport()->getRdsReport());
    }
    else
    {
        response.getBfmDemodReport()->setRdsReport(0);
    }

    QList<SWGSDRangel::SWGBFMDemodSCAReport*> *scaReport = response.getBfmDemodReport()->getScaReport();

    if (scaReport)
    {
        qDeleteAll(*scaReport);
        scaReport->clear();
    }
    else
    {
        scaReport = new QList<SWGSDRangel::SWGBFMDemodSCAReport*>();
        response.getBfmDemodReport()->setScaReport(scaReport);
    }

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        SCAStatus st = getSCAStatus(i);
        SWGSDRangel::SWGBFMDemodSCAReport *r = new SWGSDRangel::SWGBFMDemodSCAReport();
        r->init();
        r->setDecoding(st.decoding ? 1 : 0);
        r->setInjection(st.injection);
        r->setFrequencyOffset(st.offset);
        r->setDeviationRms(st.deviationRms);
        scaReport->append(r);
    }
}

void BFMDemod::webapiFormatRDSReport(SWGSDRangel::SWGRDSReport *report)
{
    RDSParser parser;

    if (copyRDSParser(parser))
    {
        report->setDemodStatus(round(getDemodQua()));
        report->setDecodStatus(round(getDecoderQua()));
        report->setRdsDemodAccumDb(CalcDb::dbPower(std::fabs(getDemodAcc())));
        report->setRdsDemodFrequency(getDemodFclk());
        report->setPid(new QString(str(boost::format("%04X") % parser.m_pi_program_identification).c_str()));
        report->setPiType(new QString(RDS::m_programmeTypes[parser.m_pi_program_type]));
        report->setPiCoverage(new QString(parser.coverage_area_codes[parser.m_pi_area_coverage_index].c_str()));
        // RDS pads these to a fixed width, which is a transport detail rather than part of the
        // name, and the radio text ends with a carriage return
        report->setProgServiceName(new QString(RDS::toQString(parser.m_g0_program_service_name_complete, 8).trimmed()));
        report->setMusicSpeech(new QString((parser.m_g0_music_speech ? "Music" : "Speech")));
        report->setMonoStereo(new QString((parser.m_g0_mono_stereo ? "Stereo" : "Mono")));
        report->setRadioText(new QString(RDS::toQString(parser.m_g2_radiotext, 64, true).trimmed()));
        std::string time = str(boost::format("%4i-%02i-%02i %02i:%02i (UTC%+.1fh)")\
            % (1900 + parser.m_g4_year) % parser.m_g4_month % parser.m_g4_day % parser.m_g4_hours % parser.m_g4_minutes % parser.m_g4_local_time_offset);
        report->setTime(new QString(time.c_str()));
        report->setAltFrequencies(new QList<SWGSDRangel::SWGRDSReport_altFrequencies*>);

        for (std::set<double>::iterator it = parser.m_g0_alt_freq.begin(); it != parser.m_g0_alt_freq.end(); ++it)
        {
            if (*it > 76.0)
            {
                report->getAltFrequencies()->append(new SWGSDRangel::SWGRDSReport_altFrequencies);
                report->getAltFrequencies()->back()->setFrequency(*it);
            }
        }
    }
}

void BFMDemod::webapiReverseSendSettings(const QStringList& channelSettingsKeys, const BFMDemodSettings& settings, bool force)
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

void BFMDemod::sendChannelSettings(
    const QList<ObjectPipe*>& pipes,
    const QStringList& channelSettingsKeys,
    const BFMDemodSettings& settings,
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

void BFMDemod::webapiFormatChannelSettings(
        const QStringList& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings *swgChannelSettings,
        const BFMDemodSettings& settings,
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
    swgChannelSettings->setBfmDemodSettings(new SWGSDRangel::SWGBFMDemodSettings());
    SWGSDRangel::SWGBFMDemodSettings *swgBFMDemodSettings = swgChannelSettings->getBfmDemodSettings();

    // transfer data that has been modified. When force is on transfer all data except reverse API data

    if (channelSettingsKeys.contains("inputFrequencyOffset") || force) {
        swgBFMDemodSettings->setInputFrequencyOffset(settings.m_inputFrequencyOffset);
    }
    if (channelSettingsKeys.contains("rfBandwidth") || force) {
        swgBFMDemodSettings->setRfBandwidth(settings.m_rfBandwidth);
    }
    if (channelSettingsKeys.contains("afBandwidth") || force) {
        swgBFMDemodSettings->setAfBandwidth(settings.m_afBandwidth);
    }
    if (channelSettingsKeys.contains("deEmphasis") || force) {
        swgBFMDemodSettings->setDeEmphasis(static_cast<int>(settings.m_deEmphasis));
    }
    if (channelSettingsKeys.contains("volume") || force) {
        swgBFMDemodSettings->setVolume(settings.m_volume);
    }
    if (channelSettingsKeys.contains("squelch") || force) {
        swgBFMDemodSettings->setSquelch(settings.m_squelch);
    }
    if (channelSettingsKeys.contains("audioMute") || force) {
        swgBFMDemodSettings->setAudioMute(settings.m_audioMute ? 1 : 0);
    }
    if (channelSettingsKeys.contains("audioStereo") || force) {
        swgBFMDemodSettings->setAudioStereo(settings.m_audioStereo ? 1 : 0);
    }
    if (channelSettingsKeys.contains("lsbStereo") || force) {
        swgBFMDemodSettings->setLsbStereo(settings.m_lsbStereo ? 1 : 0);
    }
    if (channelSettingsKeys.contains("stereoBlend") || force) {
        swgBFMDemodSettings->setStereoBlend(settings.m_stereoBlend ? 1 : 0);
    }
    if (channelSettingsKeys.contains("highBlend") || force) {
        swgBFMDemodSettings->setHighBlend(settings.m_highBlend ? 1 : 0);
    }
    if (channelSettingsKeys.contains("softMute") || force) {
        swgBFMDemodSettings->setSoftMute(settings.m_softMute ? 1 : 0);
    }
    if (channelSettingsKeys.contains("blendStereoCNR") || force) {
        swgBFMDemodSettings->setBlendStereoCnr(settings.m_blendStereoCNR);
    }
    if (channelSettingsKeys.contains("blendMonoCNR") || force) {
        swgBFMDemodSettings->setBlendMonoCnr(settings.m_blendMonoCNR);
    }
    if (channelSettingsKeys.contains("highBlendMonoCNR") || force) {
        swgBFMDemodSettings->setHighBlendMonoCnr(settings.m_highBlendMonoCNR);
    }
    if (channelSettingsKeys.contains("softMuteCNR") || force) {
        swgBFMDemodSettings->setSoftMuteCnr(settings.m_softMuteCNR);
    }
    if (channelSettingsKeys.contains("blendAttack") || force) {
        swgBFMDemodSettings->setBlendAttack(settings.m_blendAttack);
    }
    if (channelSettingsKeys.contains("blendRelease") || force) {
        swgBFMDemodSettings->setBlendRelease(settings.m_blendRelease);
    }
    if (channelSettingsKeys.contains("showPilot") || force) {
        swgBFMDemodSettings->setShowPilot(settings.m_showPilot ? 1 : 0);
    }
    if (channelSettingsKeys.contains("rdsActive") || force) {
        swgBFMDemodSettings->setRdsActive(settings.m_rdsActive ? 1 : 0);
    }

    bool scaChanged = force;

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++) {
        scaChanged = scaChanged || channelSettingsKeys.contains(BFMDemodSettings::scaKey(i));
    }

    if (scaChanged) {
        webapiFormatSCASettings(swgBFMDemodSettings, settings);
    }
    if (channelSettingsKeys.contains("rgbColor") || force) {
        swgBFMDemodSettings->setRgbColor(settings.m_rgbColor);
    }
    if (channelSettingsKeys.contains("title") || force) {
        if (swgBFMDemodSettings->getTitle()) {
            *swgBFMDemodSettings->getTitle() = settings.m_title;
        } else {
            swgBFMDemodSettings->setTitle(new QString(settings.m_title));
        }
    }
    if (channelSettingsKeys.contains("audioDeviceName") || force) {
        if (swgBFMDemodSettings->getAudioDeviceName()) {
            *swgBFMDemodSettings->getAudioDeviceName() = settings.m_audioDeviceName;
        } else {
            swgBFMDemodSettings->setAudioDeviceName(new QString(settings.m_audioDeviceName));
        }
    }
    if (channelSettingsKeys.contains("streamIndex") || force) {
        swgBFMDemodSettings->setStreamIndex(settings.m_streamIndex);
    }

    if (settings.m_spectrumGUI && (channelSettingsKeys.contains("spectrunConfig") || force))
    {
        SWGSDRangel::SWGGLSpectrum *swgGLSpectrum = new SWGSDRangel::SWGGLSpectrum();
        settings.m_spectrumGUI->formatTo(swgGLSpectrum);
        swgBFMDemodSettings->setSpectrumConfig(swgGLSpectrum);
    }

    if (settings.m_channelMarker && (channelSettingsKeys.contains("channelMarker") || force))
    {
        SWGSDRangel::SWGChannelMarker *swgChannelMarker = new SWGSDRangel::SWGChannelMarker();
        settings.m_channelMarker->formatTo(swgChannelMarker);
        swgBFMDemodSettings->setChannelMarker(swgChannelMarker);
    }

    if (settings.m_rollupState && (channelSettingsKeys.contains("rollupState") || force))
    {
        SWGSDRangel::SWGRollupState *swgRollupState = new SWGSDRangel::SWGRollupState();
        settings.m_rollupState->formatTo(swgRollupState);
        swgBFMDemodSettings->setRollupState(swgRollupState);
    }
}

void BFMDemod::networkManagerFinished(QNetworkReply *reply)
{
    QNetworkReply::NetworkError replyError = reply->error();

    if (replyError)
    {
        qWarning() << "BFMDemod::networkManagerFinished:"
                << " error(" << (int) replyError
                << "): " << replyError
                << ": " << reply->errorString();
    }
    else
    {
        QString answer = reply->readAll();
        answer.chop(1); // remove last \n
        qDebug("BFMDemod::networkManagerFinished: reply:\n%s", answer.toStdString().c_str());
    }

    reply->deleteLater();
}

void BFMDemod::handleIndexInDeviceSetChanged(int index)
{
    if (index < 0) {
        return;
    }

    QString fifoLabel = QString("%1 [%2:%3]")
        .arg(m_channelId)
        .arg(m_deviceAPI->getDeviceSetIndex())
        .arg(index);
    withSink([&fifoLabel](BFMDemodBaseband *sink) {
        sink->setFifoLabel(fifoLabel);
        sink->setAudioFifoLabel(fifoLabel);
    });
}

int BFMDemod::getChannelSampleRate() const
{
    return fromSink(0, [](const BFMDemodBaseband *sink) { return sink->getChannelSampleRate(); });
}
