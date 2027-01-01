///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2023 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#ifndef INCLUDE_RTLSDRINPUT_H
#define INCLUDE_RTLSDRINPUT_H

#include <QString>
#include <QByteArray>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include <QElapsedTimer>
#include <atomic>

#include "dsp/devicesamplesource.h"
#include "dsp/replaybuffer.h"
#include "rtlsdrsettings.h"
#include <rtl-sdr.h>

class DeviceAPI;
class RTLSDRThread;
class QThread;
class QNetworkAccessManager;
class QNetworkReply;

class RTLSDRInput : public DeviceSampleSource {
    Q_OBJECT
    friend class RTLSDRThread;
    Q_PROPERTY(bool deviceOpen READ isDeviceOpen)
    Q_PROPERTY(bool deviceUnavailable READ isDeviceUnavailable)
public:
    bool isDeviceOpen() const { return m_handleOpen.load(); }
    //!< true when the last open/stream failed and explicit operator action is required
    bool isDeviceUnavailable() const { return m_deviceUnavailable.load(); }
    // Live R82xx readback straight from the chip (one 16 byte block read covers R00..R0F)
    float getSnrDb() const;
    float getAdsbDeviceRssiDb() const;
    bool isAdsbDeviceRssiValid() const;
    quint64 getAdsbDeviceRssiMatches() const;
    bool isDeRunning() const;
    void requestDeStart();
    void requestDeStop();
    bool deRan() const;
    int deResultVga() const;
    int deResultMix() const;
    int deResultLna() const;
    int getDeProgress() const;
    int getDeTotal() const;
    int getDeStage() const;
    int getDeStageBest() const;
    int getDeBestLna() const;
    int getIfBandwidthHz() const;
    int getFreqErrorTenthsHz() const;
    int getIfFreqRegWord() const;
    int getRtlXtalHz() const;
    int getFirSumHalf() const;
    bool getFirTaps(int taps[16]) const;
    bool hasRawRegisterAccess() const;
    void clearDeResult();
    int getReg00() const;
    int getReg01() const;
    int getReg02() const;
    int getReg03() const;
    int getReg04() const;
    int getReg05() const;
    int getReg06() const;
    int getReg07() const;
    int getReg08() const;
    int getReg09() const;
    int getReg0a() const;
    int getReg0b() const;
    int getReg0c() const;
    int getReg0d() const;
    int getReg0e() const;
    int getReg0f() const;
    int getRtlAgcField(int index) const;
    int getRtlAgcIfVal() const;
    int getSwAgcDriven() const;
    int getSwAgcLnaApplied() const;
    int getSwAgcMixApplied() const;
    int getSwAgcAppliedWord() const;
    int getSwAgcOutput() const;
    float getSwAgcOutputDb() const;
    void requestSwAgcGainOverride(float gainDb);
    void requestAgcGainProbe();
    int getAgcProbeState() const;
    int getAgcProbeLnaDbTenths() const;
    int getAgcProbeMixDbTenths() const;
    // Live R3 (RF_INDICATOR) AGC gain readback decoded by librtlsdr.
    int getAgcR3LnaIndex() const;
    int getAgcR3MixIndex() const;
    int getAgcR3LnaDbTenths() const;
    int getAgcR3MixDbTenths() const;
    int getRtlAgcRfVal() const;
    int getRtlAgcLock() const;
    int getRtlAgcDagcVal() const;
    int getP0_08() const;
    int getP0_19() const;
    int getP1_b1() const;
    int getP1_0c() const;
    int getP1_0e() const;

	class MsgConfigureRTLSDR : public Message {
		MESSAGE_CLASS_DECLARATION

	public:
		const RTLSDRSettings& getSettings() const { return m_settings; }
        const QList<QString>& getSettingsKeys() const { return m_settingsKeys; }
		bool getForce() const { return m_force; }

		static MsgConfigureRTLSDR* create(const RTLSDRSettings& settings, const QList<QString>& settingsKeys, bool force)
		{
			return new MsgConfigureRTLSDR(settings, settingsKeys, force);
		}

	private:
		RTLSDRSettings m_settings;
        QList<QString> m_settingsKeys;
		bool m_force;

		MsgConfigureRTLSDR(const RTLSDRSettings& settings, const QList<QString>& settingsKeys, bool force) :
			Message(),
			m_settings(settings),
            m_settingsKeys(settingsKeys),
			m_force(force)
		{ }
	};

    class MsgStartStop : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        bool getStartStop() const { return m_startStop; }

        static MsgStartStop* create(bool startStop) {
            return new MsgStartStop(startStop);
        }

    private:
        bool m_startStop;

        explicit MsgStartStop(bool startStop) :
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

    private:
        QString m_filename;

        explicit MsgSaveReplay(const QString& filename) :
            Message(),
            m_filename(filename)
        { }
    };

	explicit RTLSDRInput(DeviceAPI *deviceAPI);
	~RTLSDRInput() final;
	void destroy() final;

	void init() final;
	bool start() final;
	void stop() final;

    QByteArray serialize() const final;
    bool deserialize(const QByteArray& data) final;

    void setMessageQueueToGUI(MessageQueue *queue) final { m_guiMessageQueue = queue; }
	const QString& getDeviceDescription() const final;
	int getSampleRate() const final;
    void setSampleRate(int sampleRate) final { (void) sampleRate; }
	quint64 getCenterFrequency() const final;
    void setCenterFrequency(qint64 centerFrequency) final;

	bool handleMessage(const Message& message) final;

    int webapiSettingsGet(
        SWGSDRangel::SWGDeviceSettings& response,
        QString& errorMessage) final;

    int webapiSettingsPutPatch(
        bool force,
        const QStringList& deviceSettingsKeys,
        SWGSDRangel::SWGDeviceSettings& response, // query + response
        QString& errorMessage) final;

    int webapiReportGet(
        SWGSDRangel::SWGDeviceReport& response,
        QString& errorMessage) final;

    int webapiRunGet(
        SWGSDRangel::SWGDeviceState& response,
        QString& errorMessage) final;

    int webapiRun(
        bool run,
        SWGSDRangel::SWGDeviceState& response,
        QString& errorMessage) final;

	static void webapiFormatDeviceSettings(
        SWGSDRangel::SWGDeviceSettings& response,
        const RTLSDRSettings& settings);
	static void webapiFormatDeviceSettings(
        SWGSDRangel::SWGDeviceSettings& response,
        const RTLSDRSettings& settings,
        bool rawRegisterAccess);

    static void webapiUpdateDeviceSettings(
        RTLSDRSettings& settings,
        const QStringList& deviceSettingsKeys,
        SWGSDRangel::SWGDeviceSettings& response);

	const std::vector<int>& getGains() const { return m_gains; }
    float getPeakDbfs() const;
    float getRmsDbfs() const;
    float getClipPercent() const;
    void getMagSqLevels(double& avg, double& peak, int& nbSamples);
    float getLatchedPeakDbfs() const;
    float getLatchedRmsDbfs() const;
    float getLatchedClipPercent() const;
    float getWindowPeakDbfs() const;
    float getWindowRmsDbfs() const;
    float getWindowClipPercent() const;
    int getAppliedGain() const;
    rtlsdr_tuner getTunerType() const { return m_tunerType; }
    QString getTunerName() const;
	void set_ds_mode(int on);
    quint64 getFrequencyHighRangeMin() const { return m_frequencyHighRangeMin; }

	static const quint64 frequencyLowRangeMin;
	static const quint64 frequencyLowRangeMax;
    static const quint64 frequencyHighRangeMax;
	static const int sampleRateLowRangeMin;
    static const int sampleRateLowRangeMax;
    static const int sampleRateHighRangeMin;
    static const int sampleRateHighRangeMax;

private:
	DeviceAPI *m_deviceAPI;
	QMutex m_mutex;
	RTLSDRSettings m_settings;
	rtlsdr_dev_t* m_dev;
	QPointer<RTLSDRThread> m_rtlSDRThread;
	quint64 m_workerGeneration; //!< bumped whenever a worker is created or stopped, so a late finished() from a deleted worker is ignored
	bool m_deviceNeedsReopen;   //!< set when the worker exits on a USB error; the device handle must not be reused
	bool m_handleLost;          //!< handle's device reported dev_lost; do not touch it with USB calls, abandon it
	quint64 m_lastSampleBlockCount; //!< worker callback block counter at the previous health tick
	int m_sampleStallSeconds;   //!< consecutive health ticks with no new sample blocks while running
	QTimer m_healthTimer;       //!< periodic control-link health check while streaming
	std::atomic<bool> m_handleOpen;  //!< true while m_dev owns a live librtlsdr handle
	std::atomic<bool> m_deviceUnavailable; //!< last open/stream failed; operator must replug/check the dongle and press Run
	QElapsedTimer m_workerElapsed; //!< how long the current worker has been streaming
	QString m_deviceDescription;
	std::vector<int> m_gains;
    rtlsdr_tuner m_tunerType;
	std::atomic<bool> m_running;
    QNetworkAccessManager *m_networkManager;
    QNetworkRequest m_networkRequest;
    quint64 m_frequencyHighRangeMin;
    ReplayBuffer<quint8> m_replayBuffer;

	bool openDevice();
	void closeDevice();
	void startWorkerLocked();
	void rollbackThreadSettings(const RTLSDRSettings& attempted, const RTLSDRSettings& accepted,
			const QStringList& failedKeys);
    void checkDeviceResponsive();
    void reportDeviceFailure(const QString& errorMessage);
	bool applySettings(const RTLSDRSettings& settingsIn, const QList<QString>& settingsKeys, bool force);
    void webapiFormatDeviceReport(SWGSDRangel::SWGDeviceReport& response) const;
    void webapiReverseSendSettings(const QList<QString>& deviceSettingsKeys, const RTLSDRSettings& settings, bool force);
    void webapiReverseSendStartStop(bool start);

private slots:
    void networkManagerFinished(QNetworkReply *reply) const;
};

#endif // INCLUDE_RTLSDRINPUT_H
