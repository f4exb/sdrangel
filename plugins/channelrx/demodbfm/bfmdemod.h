///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2020 Kacper Michajłow <kasper93@gmail.com>                      //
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

#ifndef INCLUDE_BFMDEMOD_H
#define INCLUDE_BFMDEMOD_H

#include <vector>

#include <QMutex>
#include <QNetworkRequest>

#include "dsp/basebandsamplesink.h"
#include "dsp/spectrumvis.h"
#include "channel/channelapi.h"
#include "util/message.h"

#include "bfmdemodbaseband.h"
#include "bfmdemodsettings.h"

class QNetworkAccessManager;
class QNetworkReply;
class QThread;
class DeviceAPI;
class ObjectPipe;

namespace SWGSDRangel {
    class SWGRDSReport;
}

class BFMDemod : public BasebandSampleSink, public ChannelAPI {
public:
    class MsgConfigureBFMDemod : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        const BFMDemodSettings& getSettings() const { return m_settings; }
        const QStringList& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureBFMDemod* create(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force)
        {
            return new MsgConfigureBFMDemod(settingsKeys, settings, force);
        }

    private:
        BFMDemodSettings m_settings;
        QStringList m_settingsKeys;
        bool m_force;

        MsgConfigureBFMDemod(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        { }
    };

	BFMDemod(DeviceAPI *deviceAPI);
	virtual ~BFMDemod();
    virtual void destroy() { delete this; }
    virtual void setDeviceAPI(DeviceAPI *deviceAPI);
    virtual DeviceAPI *getDeviceAPI() { return m_deviceAPI; }
    SpectrumVis *getSpectrumVis() { return &m_spectrumVis; }

    using BasebandSampleSink::feed;
    virtual void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end, bool po);
	virtual void start();
	virtual void stop();
    virtual void pushMessage(Message *msg) { m_inputMessageQueue.push(msg); }
    virtual QString getSinkName() { return objectName(); }

    virtual void getIdentifier(QString& id) { id = objectName(); }
    virtual QString getIdentifier() const { return objectName(); }
    virtual void getTitle(QString& title) { title = m_settings.m_title; }
    virtual qint64 getCenterFrequency() const { return m_settings.m_inputFrequencyOffset; }
    int getChannelSampleRate() const override;
    virtual void setCenterFrequency(qint64 frequency);

    virtual QByteArray serialize() const;
    virtual bool deserialize(const QByteArray& data);

    virtual int getNbSinkStreams() const { return 1; }
    virtual int getNbSourceStreams() const { return 0; }
    virtual int getStreamIndex() const { return m_settings.m_streamIndex; }

    virtual qint64 getStreamCenterFrequency(int streamIndex, bool sinkElseSource) const
    {
        (void) streamIndex;
        (void) sinkElseSource;
        return m_settings.m_inputFrequencyOffset;
    }

	double getMagSq() const { return m_running ? m_basebandSink->getMagSq() : 0.0; }

	bool getPilotLock() const { return m_running ? m_basebandSink->getPilotLock() : false; }
	Real getPilotLevel() const { return m_running ? m_basebandSink->getPilotLevel() : 0.0f; }
	double getCNR() const { return m_running ? m_basebandSink->getCNR() : -1.0; }
	bool getCNRAvailable() const { return m_running ? m_basebandSink->getCNRAvailable() : true; }
	Real getStereoBlend() const { return m_running ? m_basebandSink->getStereoBlend() : 0.0f; }
	Real getHighBlend() const { return m_running ? m_basebandSink->getHighBlend() : 0.0f; }
	Real getSoftMuteDB() const { return m_running ? m_basebandSink->getSoftMuteDB() : 0.0f; }

	Real getDecoderQua() const { return m_running ? m_basebandSink->getDecoderQua() : 0.0f; }
	bool getDecoderSynced() const { return m_running ? m_basebandSink->getDecoderSynced() : false; }
	int getDecoderCorrectedBlocks() const { return m_running ? m_basebandSink->getDecoderCorrectedBlocks() : 0; }
	int getDecoderBadBlocks() const { return m_running ? m_basebandSink->getDecoderBadBlocks() : 0; }
	float getDecoderBER() const { return m_running ? m_basebandSink->getDecoderBER() : 0.0f; }
	Real getDemodAcc() const { return m_running ? m_basebandSink->getDemodAcc() : 0.0f; }
	Real getDemodQua() const { return m_running ? m_basebandSink->getDemodQua() : 0.0f; }
	Real getDemodFclk() const { return m_running ? m_basebandSink->getDemodFclk() : 0.0f; }
    bool getSquelchOpen() const { return m_running && m_basebandSink->getSquelchOpen(); }
    int getAudioSampleRate() const override { return m_running ? m_basebandSink->getAudioSampleRate() : 0; }

    void getMagSqLevels(double& avg, double& peak, int& nbSamples) {
        if (m_running) {
            m_basebandSink->getMagSqLevels(avg, peak, nbSamples);
        } else {
            avg = 0.0; peak = 0.0; nbSamples = 1;
        }
    }

    /** Copy of the RDS parser as it stands now.
     *
     * The copy is taken under the same lock that start() and stop() replace the
     * baseband sink under, so the sink cannot be destroyed between a null check
     * and the use. Callers work on their own copy instead of on a pointer into
     * the sink, which can go stale on a preset load or a stop.
     *
     * @return true when a copy was taken, false when the channel is not running.
     */
    bool copyRDSParser(RDSParser& out);

    /** Consume the "another station" flag from the live parser. */
    bool takeRDSStationChanged();

    /** Clear the live parser's fields. */
    void clearRDSParser();

    virtual int webapiSettingsGet(
            SWGSDRangel::SWGChannelSettings& response,
            QString& errorMessage);

    virtual int webapiWorkspaceGet(
            SWGSDRangel::SWGWorkspaceInfo& response,
            QString& errorMessage);

    virtual int webapiSettingsPutPatch(
            bool force,
            const QStringList& channelSettingsKeys,
            SWGSDRangel::SWGChannelSettings& response,
            QString& errorMessage);

    virtual int webapiReportGet(
            SWGSDRangel::SWGChannelReport& response,
            QString& errorMessage);

    static void webapiFormatChannelSettings(
            SWGSDRangel::SWGChannelSettings& response,
            const BFMDemodSettings& settings);

    static void webapiUpdateChannelSettings(
            BFMDemodSettings& settings,
            const QStringList& channelSettingsKeys,
            SWGSDRangel::SWGChannelSettings& response);

    uint32_t getNumberOfDeviceStreams() const;

    static const char* const m_channelIdURI;
    static const char* const m_channelId;

private:
	DeviceAPI *m_deviceAPI;
    QThread *m_thread;
    BFMDemodBaseband* m_basebandSink;
    bool m_running;
    QMutex m_sinkMutex; //!< Guards replacing m_basebandSink in start()/stop() and copying from it
	BFMDemodSettings m_settings;
    SpectrumVis m_spectrumVis;
    int m_basebandSampleRate; //!< stored from device message used when starting baseband sink

    static const int m_udpBlockSize;

    QNetworkAccessManager *m_networkManager;
    QNetworkRequest m_networkRequest;

	virtual bool handleMessage(const Message& cmd);
	void sendSampleRateToDemodAnalyzer();
	void applySettings(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force = false);

    void webapiFormatChannelReport(SWGSDRangel::SWGChannelReport& response);
    void webapiFormatRDSReport(SWGSDRangel::SWGRDSReport *report);
    void webapiReverseSendSettings(const QStringList& channelSettingsKeys, const BFMDemodSettings& settings, bool force);
    void sendChannelSettings(
        const QList<ObjectPipe*>& pipes,
        const QStringList& channelSettingsKeys,
        const BFMDemodSettings& settings,
        bool force
    );
    void webapiFormatChannelSettings(
        const QStringList& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings *swgChannelSettings,
        const BFMDemodSettings& settings,
        bool force
    );

private slots:
    void networkManagerFinished(QNetworkReply *reply);
    void handleIndexInDeviceSetChanged(int index);
};

#endif // INCLUDE_BFMDEMOD_H
