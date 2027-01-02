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

#ifndef PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMOD_H_
#define PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMOD_H_

#include <QNetworkRequest>

#include "dsp/basebandsamplesink.h"
#include "channel/channelapi.h"
#include "util/message.h"

#include "tetrademodsettings.h"
#include "tetrademodbaseband.h"

class QNetworkAccessManager;
class QNetworkReply;
class QThread;
class ObjectPipe;

class TetraDemod : public BasebandSampleSink, public ChannelAPI
{
public:
    class MsgConfigureTetraDemod : public Message
    {
        MESSAGE_CLASS_DECLARATION

    public:
        const TetraDemodSettings& getSettings() const { return m_settings; }
        const QList<QString>& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureTetraDemod* create(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force) {
            return new MsgConfigureTetraDemod(settings, settingsKeys, force);
        }

    private:
        TetraDemodSettings m_settings;
        QList<QString> m_settingsKeys;
        bool m_force;

        MsgConfigureTetraDemod(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        { }
    };

    class MsgReportSDS : public Message
    {
        MESSAGE_CLASS_DECLARATION

    public:
        const QString& getFrom() const { return m_from; }
        const QString& getTo() const { return m_to; }
        const QString& getText() const { return m_text; }

        static MsgReportSDS* create(const QString& from, const QString& to, const QString& text) {
            return new MsgReportSDS(from, to, text);
        }

    private:
        QString m_from;
        QString m_to;
        QString m_text;

        MsgReportSDS(const QString& from, const QString& to, const QString& text) :
            Message(),
            m_from(from),
            m_to(to),
            m_text(text)
        { }
    };

    class MsgReportCall : public Message
    {
        MESSAGE_CLASS_DECLARATION

    public:
        const QString& getTime() const { return m_time; }
        const QString& getState() const { return m_state; }
        int getCallId() const { return m_callId; }
        const QString& getSrc() const { return m_src; }
        const QString& getDst() const { return m_dst; }
        bool isGroup() const { return m_group; }
        bool isEncrypted() const { return m_encrypted; }
        unsigned int getTimeslots() const { return m_timeslots; }
        int getCause() const { return m_cause; }

        static MsgReportCall* create(
            const QString& time,
            const QString& state,
            int callId,
            const QString& src,
            const QString& dst,
            bool group,
            bool encrypted,
            unsigned int timeslots,
            int cause
        ) {
            return new MsgReportCall(time, state, callId, src, dst, group, encrypted, timeslots, cause);
        }

    private:
        QString m_time;
        QString m_state;
        int m_callId;
        QString m_src;
        QString m_dst;
        bool m_group;
        bool m_encrypted;
        unsigned int m_timeslots;
        int m_cause;

        MsgReportCall(
            const QString& time,
            const QString& state,
            int callId,
            const QString& src,
            const QString& dst,
            bool group,
            bool encrypted,
            unsigned int timeslots,
            int cause
        ) :
            Message(),
            m_time(time),
            m_state(state),
            m_callId(callId),
            m_src(src),
            m_dst(dst),
            m_group(group),
            m_encrypted(encrypted),
            m_timeslots(timeslots),
            m_cause(cause)
        { }
    };

    class MsgReportCell : public Message
    {
        MESSAGE_CLASS_DECLARATION

    public:
        int getMcc() const { return m_mcc; }
        int getMnc() const { return m_mnc; }
        int getColourCode() const { return m_colourCode; }
        int getLocationArea() const { return m_locationArea; }
        quint32 getDlFreqHz() const { return m_dlFreqHz; }
        quint32 getUlFreqHz() const { return m_ulFreqHz; }
        bool getHaveSysinfo() const { return m_haveSysinfo; }
        bool getAirEncryption() const { return m_airEncryption; }

        static MsgReportCell* create(
            int mcc,
            int mnc,
            int colourCode,
            int locationArea,
            quint32 dlFreqHz,
            quint32 ulFreqHz,
            bool haveSysinfo,
            bool airEncryption
        ) {
            return new MsgReportCell(mcc, mnc, colourCode, locationArea, dlFreqHz, ulFreqHz, haveSysinfo, airEncryption);
        }

    private:
        int m_mcc;
        int m_mnc;
        int m_colourCode;
        int m_locationArea;
        quint32 m_dlFreqHz;
        quint32 m_ulFreqHz;
        bool m_haveSysinfo;
        bool m_airEncryption;

        MsgReportCell(
            int mcc,
            int mnc,
            int colourCode,
            int locationArea,
            quint32 dlFreqHz,
            quint32 ulFreqHz,
            bool haveSysinfo,
            bool airEncryption
        ) :
            Message(),
            m_mcc(mcc),
            m_mnc(mnc),
            m_colourCode(colourCode),
            m_locationArea(locationArea),
            m_dlFreqHz(dlFreqHz),
            m_ulFreqHz(ulFreqHz),
            m_haveSysinfo(haveSysinfo),
            m_airEncryption(airEncryption)
        { }
    };

    class MsgReportInfo : public Message
    {
        MESSAGE_CLASS_DECLARATION

    public:
        const QString& getText() const { return m_text; }

        static MsgReportInfo* create(const QString& text) {
            return new MsgReportInfo(text);
        }

    private:
        QString m_text;

        MsgReportInfo(const QString& text) :
            Message(),
            m_text(text)
        { }
    };

    TetraDemod(DeviceAPI *deviceAPI);
    virtual ~TetraDemod();
    virtual void destroy() { delete this; }
    virtual void setDeviceAPI(DeviceAPI *deviceAPI);
    virtual DeviceAPI *getDeviceAPI() { return m_deviceAPI; }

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
        const TetraDemodSettings& settings);

    static void webapiUpdateChannelSettings(
            TetraDemodSettings& settings,
            const QStringList& channelSettingsKeys,
            SWGSDRangel::SWGChannelSettings& response);

    uint32_t getNumberOfDeviceStreams() const;
    int getAudioSampleRate() const override { return m_running ? m_basebandSink->getAudioSampleRate() : 0; }
    bool isRunning() const { return m_running; }

    void getMagSqLevels(double& avg, double& peak, int& nbSamples)
    {
        if (m_running) {
            m_basebandSink->getMagSqLevels(avg, peak, nbSamples);
        } else {
            avg = 0.0; peak = 0.0; nbSamples = 1;
        }
    }

    bool isLocked() const { return m_running && m_basebandSink->isLocked(); }
    uint32_t getCrcOk() const { return m_running ? m_basebandSink->getCrcOk() : 0; }
    long getFramesDecoded() const { return m_running ? m_basebandSink->getFramesDecoded() : 0; }
    long getFramesBad() const { return m_running ? m_basebandSink->getFramesBad() : 0; }
    bool isModemUsable() const { return !m_running || m_basebandSink->isModemUsable(); }

    static const char* const m_channelIdURI;
    static const char* const m_channelId;

private:
    DeviceAPI *m_deviceAPI;
    QThread *m_thread;
    TetraDemodBaseband *m_basebandSink;
    bool m_running;
    TetraDemodSettings m_settings;
    int m_basebandSampleRate; //!< stored from device message used when starting baseband sink
    qint64 m_centerFrequency;
    QNetworkAccessManager *m_networkManager;
    QNetworkRequest m_networkRequest;

    virtual bool handleMessage(const Message& cmd);
    void applySettings(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force = false);
    void sendSampleRateToDemodAnalyzer();
    void webapiFormatChannelReport(SWGSDRangel::SWGChannelReport& response);
    void webapiReverseSendSettings(const QList<QString>& channelSettingsKeys, const TetraDemodSettings& settings, bool force);
    void sendChannelSettings(
        const QList<ObjectPipe*>& pipes,
        const QList<QString>& channelSettingsKeys,
        const TetraDemodSettings& settings,
        bool force
    );
    void webapiFormatChannelSettings(
        const QList<QString>& channelSettingsKeys,
        SWGSDRangel::SWGChannelSettings *swgChannelSettings,
        const TetraDemodSettings& settings,
        bool force
    );

private Q_SLOTS:
    void networkManagerFinished(QNetworkReply *reply);
    void handleIndexInDeviceSetChanged(int index);
};

#endif /* PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMOD_H_ */
