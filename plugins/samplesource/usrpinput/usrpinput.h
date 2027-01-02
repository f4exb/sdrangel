///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2015 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2020, 2022 Jon Beniston, M7RCE <jon@beniston.com>               //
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

#ifndef PLUGINS_SAMPLESOURCE_USRPINPUT_USRPINPUT_H_
#define PLUGINS_SAMPLESOURCE_USRPINPUT_USRPINPUT_H_

#include <stdint.h>

#include <QString>
#include <QRecursiveMutex>
#include <QByteArray>
#include <QNetworkRequest>

#include <uhd/usrp/multi_usrp.hpp>

#include "dsp/devicesamplesource.h"
#include "dsp/replaybuffer.h"
#include "usrp/deviceusrpshared.h"
#include "usrpinputsettings.h"

class DeviceAPI;
class USRPInputThread;
class QNetworkAccessManager;
class QNetworkReply;

class USRPInput : public DeviceSampleSource
{
    Q_OBJECT
public:
    class MsgConfigureUSRP : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        const USRPInputSettings& getSettings() const { return m_settings; }
        const QList<QString>& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureUSRP* create(const USRPInputSettings& settings, const QList<QString>& settingsKeys, bool force) {
            return new MsgConfigureUSRP(settings, settingsKeys, force);
        }

    private:
        USRPInputSettings m_settings;
        QList<QString> m_settingsKeys;
        bool m_force;

        MsgConfigureUSRP(const USRPInputSettings& settings, const QList<QString>& settingsKeys, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        { }
    };

    class MsgGetStreamInfo : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        static MsgGetStreamInfo* create()
        {
            return new MsgGetStreamInfo();
        }

    private:
        MsgGetStreamInfo() :
            Message()
        { }
    };

    class MsgGetDeviceInfo : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        static MsgGetDeviceInfo* create()
        {
            return new MsgGetDeviceInfo();
        }

    private:
        MsgGetDeviceInfo() :
            Message()
        { }
    };

    class MsgReportStreamInfo : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        bool     getSuccess() const { return m_success; }
        bool     getActive() const { return m_active; }
        uint32_t getOverruns() const { return m_overruns; }
        uint32_t getTimeouts() const { return m_timeouts; }

        static MsgReportStreamInfo* create(
                bool     success,
                bool     active,
                uint32_t overruns,
                uint32_t timeouts
                )
        {
            return new MsgReportStreamInfo(
                    success,
                    active,
                    overruns,
                    timeouts
                    );
        }

    private:
        bool     m_success;
        bool     m_active;
        uint32_t m_overruns; //!< FIFO overrun count
        uint32_t m_timeouts; //!< Number of dropped packets by HW

        MsgReportStreamInfo(
                bool     success,
                bool     active,
                uint32_t overruns,
                uint32_t timeouts
                ) :
            Message(),
            m_success(success),
            m_active(active),
            m_overruns(overruns),
            m_timeouts(timeouts)
        { }
    };

    class MsgStartStop : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        bool getStartStop() const { return m_startStop; }

        static MsgStartStop* create(bool startStop) {
            return new MsgStartStop(startStop);
        }

    protected:
        bool m_startStop;

        MsgStartStop(bool startStop) :
            Message(),
            m_startStop(startStop)
        { }
    };

    class MsgSaveReplay : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        QString getFilename() const { return m_filename; }

        static MsgSaveReplay* create(const QString& filename) {
            return new MsgSaveReplay(filename);
        }

    protected:
        QString m_filename;

        MsgSaveReplay(const QString& filename) :
            Message(),
            m_filename(filename)
        { }
    };

    USRPInput(DeviceAPI *deviceAPI);
    virtual ~USRPInput();
    virtual void destroy();

    virtual void init();
    virtual bool start();
    virtual void stop();

    virtual QByteArray serialize() const;
    virtual bool deserialize(const QByteArray& data);

    virtual void setMessageQueueToGUI(MessageQueue *queue) { m_guiMessageQueue = queue; }
    virtual const QString& getDeviceDescription() const;
    virtual int getSampleRate() const;
    virtual void setSampleRate(int sampleRate) { (void) sampleRate; }
    virtual quint64 getCenterFrequency() const;
    virtual void setCenterFrequency(qint64 centerFrequency);

    virtual bool handleMessage(const Message& message);

    virtual int webapiSettingsGet(
                SWGSDRangel::SWGDeviceSettings& response,
                QString& errorMessage);

    virtual int webapiSettingsPutPatch(
                bool force,
                const QStringList& deviceSettingsKeys,
                SWGSDRangel::SWGDeviceSettings& response, // query + response
                QString& errorMessage);

    virtual int webapiReportGet(
            SWGSDRangel::SWGDeviceReport& response,
            QString& errorMessage);

    virtual int webapiRunGet(
            SWGSDRangel::SWGDeviceState& response,
            QString& errorMessage);

    virtual int webapiRun(
            bool run,
            SWGSDRangel::SWGDeviceState& response,
            QString& errorMessage);

    static void webapiFormatDeviceSettings(
            SWGSDRangel::SWGDeviceSettings& response,
            const USRPInputSettings& settings);

    static void webapiUpdateDeviceSettings(
            USRPInputSettings& settings,
            const QStringList& deviceSettingsKeys,
            SWGSDRangel::SWGDeviceSettings& response);

    int getChannelIndex();
    void getLORange(float& minF, float& maxF) const;
    void getSRRange(float& minF, float& maxF) const;
    void getLPRange(float& minF, float& maxF) const;
    void getGainRange(float& minF, float& maxF) const;
    QStringList getRxAntennas() const;
    QStringList getRxGainNames() const;
    QStringList getClockSources() const;

private:
    DeviceAPI *m_deviceAPI;
    QMutex m_mutex;
    USRPInputSettings m_settings;
    USRPInputThread* m_usrpInputThread;
    mutable QRecursiveMutex m_settingsMutex; //!< Protects m_settings, which is written in GUI thread and read in device engine thread (start() and getters) and web API threads
    QMutex m_threadMutex; //!< Protects thread pointer, for access from threads other than the device engine thread
    QString m_deviceDescription;
    bool m_running;
    DeviceUSRPShared m_deviceShared;
    bool m_channelAcquired;
    uhd::rx_streamer::sptr m_streamId;
    size_t m_bufSamples;
    quint64 m_startGeneration; //!< Counts starts: a stream error is acted on only if it comes from the current start's thread
    int m_appliedClockRate; //!< Master clock rate the device's bandwidth and gain were last applied for (0: unknown)
    int m_actualSampleRate; //!< Rate the device runs at, as read back while running (0: not known). m_settings.m_devSampleRate is the rate set. Under m_settingsMutex
    int m_replayRate; //!< Rate the replay buffer holds samples at (0: none yet). Under m_settingsMutex
    QString m_sampleRateError; //!< Why the last rate change was refused (empty: it wasn't). Under m_settingsMutex
    QString m_sampleRateStatus; //!< Last status sent to the GUI, also logged when it changes. Under m_settingsMutex
    QNetworkAccessManager *m_networkManager;
    QNetworkRequest m_networkRequest;
    ReplayBuffer<qint16> m_replayBuffer;

    bool openDevice();
    QString deviceArgs() const;
    bool reopenFailedBuddyDevice();
    void closeDevice();
    void reapplyLostGPIO(USRPInputThread *thread);
    bool acquireChannel(const USRPInputSettings& settings);
    void releaseChannel();
    DeviceUSRPParams *getBuddyDeviceParams() const;
    void suspendRxBuddies();
    void resumeRxBuddies();
    void suspendTxBuddies();
    void resumeTxBuddies();
    bool applySettings(const USRPInputSettings& settings, const QList<QString>& settingsKeys, bool force = false);
    void forwardChangeAllDSP();
    void forwardChangeRxDSP();
    void forwardChangeOwnDSP();
    void forwardClockSource();
    void notifySampleRateChange();
    int deviceSampleRate() const { return m_actualSampleRate > 0 ? m_actualSampleRate : m_settings.m_devSampleRate; } //!< Rate of the samples, the one set until read back. m_settingsMutex must be held
    void reportRatesToGUI();
    void reportSampleRateStatus();
    void forwardDeviceInfo(bool temperatureValid, float temperature);
    void webapiFormatDeviceReport(SWGSDRangel::SWGDeviceReport& response);
    void webapiReverseSendSettings(const QList<QString>& deviceSettingsKeys, const USRPInputSettings& settings, bool force);
    void webapiReverseSendStartStop(bool start);
    QList<QString> changedSettingsKeys(const QList<QString>& settingsKeys, const USRPInputSettings& settings) const;
    void reapplyAfterClockChange(int masterClockRate);
    void retryGPIO(const QList<QString>& settingsKeys, bool force);
    bool stopIfGeneration(quint64 generation);
    void stopLocked();

private Q_SLOTS:
    void networkManagerFinished(QNetworkReply *reply);
};

#endif /* PLUGINS_SAMPLESOURCE_USRPINPUT_USRPINPUT_H_ */
