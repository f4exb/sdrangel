///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2016, 2018-2020 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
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

#ifndef INCLUDE_RTLSDRTHREAD_H
#define INCLUDE_RTLSDRTHREAD_H

#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <QTimer>
#include <QElapsedTimer>
#include <QVector>
#include <atomic>
#include <rtl-sdr.h>

#include "rtlsdrsettings.h"
#include "rtlsdrclipguard.h"
#include "rtlsdradsbrssi.h"
#include "rtlsdrfields.h"
class QJsonObject;

// True when all raw R82xx/RTL2832U register access exports (including the masked R82xx
// write) are present in the loaded librtlsdr; false with a stock librtlsdr (the plugin then
// falls back to the standard API). Callers must also check the tuner is R820T/R828D.
bool rtlsdrRawRegisterAccessAvailable();

#include "dsp/replaybuffer.h"
#include "dsp/samplesinkfifo.h"
#include "dsp/decimatorsu.h"

class RTLSDRThread : public QThread {
	Q_OBJECT

public:
	RTLSDRThread(rtlsdr_dev_t* dev, SampleSinkFifo* sampleFifo, ReplayBuffer<quint8> *replayBuffer, const RTLSDRSettings& settings, QObject* owner = nullptr);
	~RTLSDRThread();

	void startWork();
	void stopWork();
	// Stop and join the control thread. Call before any rtlsdr_close/deinit so a queued
	// SAGC/register write cannot enter libusb on a freed context.
	void shutdownControl();
	MessageQueue *getInputMessageQueue() { return &m_inputMessageQueue; }
    bool errorExit() const { return m_errorExit.load(); }
    // True once librtlsdr reported that the async stream lost its device (dev_lost
    // or a failed submit). Such a handle must not be touched with USB calls again.
    bool deviceLost() const { return m_deviceLost.load(); }
    int rawControlErrors() const;
    // Count of sample blocks delivered by librtlsdr callbacks. Used by the input's
    // stream-liveness watchdog: a worker can stay "running" with no USB error while
    // delivering no samples after a hot unplug/replug.
    quint64 sampleBlockCount() const { return m_sampleBlockCount.load(); }
    float peakDbfs() const { return m_peakDbfs.load(); }
    float rmsDbfs() const { return m_rmsDbfs.load(); }
    float clipPercent() const
    {
        // Report recent clipping, not just the single latest 3 ms USB block: brief pulses or
        // clipping bursts between GUI reads otherwise show 0%.
        const float cur = m_clipPercent.load();
        const float win = m_windowClipPercent.load();
        const float lat = m_latchedClipPercent.load();
        return cur > win ? (cur > lat ? cur : lat) : (win > lat ? win : lat);
    }
    float latchedPeakDbfs() const { return m_latchedPeakDbfs.load(); }
    float latchedRmsDbfs() const { return m_latchedRmsDbfs.load(); }
    float latchedClipPercent() const { return m_latchedClipPercent.load(); }
    // Level over the last complete 500 ms window, including every block in it.
    float windowPeakDbfs() const { return m_windowPeakDbfs.load(); }
    float windowRmsDbfs() const { return m_windowRmsDbfs.load(); }
    float windowClipPercent() const { return m_windowClipPercent.load(); }
    // Same interval level API used by channel and RemoteTCPInput GUI meters:
    // average/peak complex magnitude squared over the samples since the previous call.
    void getMagSqLevels(double& avg, double& peak, int& nbSamples);
    int ifBandwidthHz() const { return m_ifBandwidthHz.load(); }
    static constexpr int kFreqErrorInvalid = -99999;
    static constexpr int kIfFreqRegInvalid = -99999999;
    int freqErrorTenthsHz() const { return m_freqErrorTenthsHz.load(); }
    int ifFreqRegWord() const { return m_ifFreqRegWord.load(); }
    int rtlXtalHz() const { return m_rtlXtalHz.load(); }
    int firSumHalf() const { return m_firSumHalf.load(); }
    bool firTaps(int taps[16]) const;
    int appliedGain() const { return m_appliedGain.load(); }
    float snrDb() const { return m_snrDb.load(); }
    bool deRunning() const { return m_deRunning.load(); }
    void requestDeStart();
    void requestDeStop();
    bool deRan() const { return m_deRan.load(); }
    int deResultVga() const { return m_deResVga.load(); }
    int deResultMix() const { return m_deResMix.load(); }
    int deResultLna() const { return m_deResLna.load(); }
    int deProgress() const { return m_deProgress.load(); }
    int deTotal() const { return m_deTotal.load(); }
    int deStage() const { return m_deStageA.load(); }
    int deStageBest() const { return m_deStageBest.load(); }
    int deBestLna() const { return m_deBestLna.load(); }
    void clearDeResult() { m_deRan.store(false); }
    int reg00() const { return m_reg00.load(); }
    int reg01() const { return m_reg01.load(); }
    int reg02() const { return m_reg02.load(); }
    int reg03() const { return m_reg03.load(); }
    int reg04() const { return m_reg04.load(); }
    int reg05() const { return m_reg05.load(); }
    int reg06() const { return m_reg06.load(); }
    int reg07() const { return m_reg07.load(); }
    int reg08() const { return m_reg08.load(); }
    int reg09() const { return m_reg09.load(); }
    int reg0a() const { return m_reg0a.load(); }
    int reg0b() const { return m_reg0b.load(); }
    int reg0f() const { return m_reg0f.load(); }
    int reg0c() const { return m_reg0c.load(); }
    int reg0d() const { return m_reg0d.load(); }
    int reg0e() const { return m_reg0e.load(); }
    int rtlAgcField(int i) const { return (i >= 0 && i < kRtl2832AgcFieldCount) ? m_rtlAgcVal[i].load() : -1; }
    int rtlAgcIfVal() const { return m_agcIfVal.load(); }
    // Last 14-bit manual value actually written and read back on RTL2832U page 1 0x0C/0x0D.
    // -99999 means none has been verified yet / Software AGC is off.
    int swAgcDriven() const { return m_swAgcDriven.load(); }
    int swAgcLnaApplied() const { return m_swAgcLnaApplied.load(); }
    int swAgcMixApplied() const { return m_swAgcMixApplied.load(); }
    int swAgcAppliedWord() const { return m_swAgcApplied.load(); }
    bool swAgcActive() const { return m_swAgcActive.load(); }
    void requestSwAgcGainOverride(float gainDb);
    // Software AGC loop output command before/independent of the verified pin readback.
    int swAgcOutput() const { return m_swAgcValue.load(); }
    float swAgcGainDb() const { return m_swAgcGainDb.load(); } // floating-point SAGC output gain in dB
    // Device-local ADS-B pulse RSSI measurement (no demodulator dependency).
    float adsbDeviceRssiDb() const { return m_adsbDeviceRssiDb.load(); }
    bool adsbDeviceRssiValid() const { return m_adsbDeviceRssiValid.load(); }
    quint64 adsbDeviceRssiMatches() const { return m_adsbDeviceRssiMatches.load(); }
    int rtlAgcRfVal() const { return m_agcRfVal.load(); }
    int aagcLock() const { return m_aagcLock.load(); }
    int dagcVal() const { return m_dagcVal.load(); }
    int p0_08() const { return m_p0_08.load(); }
    int p0_19() const { return m_p0_19.load(); }
    int p1_b1() const { return m_p1_b1.load(); }
    int p1_0c() const { return m_p1_0c.load(); }
    int p1_0e() const { return m_p1_0e.load(); }
    void requestAgcGainProbe();
    int agcProbeState() const { return m_agcProbeState.load(); } // 0 idle, 1 running, 2 done, 3 failed
    int agcProbeLnaDbTenths() const { return m_agcProbeLnaDbTenths.load(); } // -99999 = unknown
    int agcProbeMixDbTenths() const { return m_agcProbeMixDbTenths.load(); }
    // Live R3 (RF_INDICATOR) AGC gain readback, decoded by librtlsdr's
    // rtlsdr_r82xx_decode_gain() (step indices and dB from the measured step tables).
    // Index -1 / tenths -99999 means not available (stock library, no raw access, read failed).
    int agcR3LnaIndex() const { return m_agcR3LnaIndex.load(); }
    int agcR3MixIndex() const { return m_agcR3MixIndex.load(); }
    int agcR3LnaDbTenths() const { return m_agcR3LnaDbTenths.load(); }
    int agcR3MixDbTenths() const { return m_agcR3MixDbTenths.load(); }

private:
	QMutex m_startWaitMutex;
	QWaitCondition m_startWaiter;
	bool m_running;
    std::atomic<bool> m_errorExit{false}; //!< the read ended with a USB error, not a requested stop
    std::atomic<bool> m_deviceLost{false}; //!< librtlsdr reported the handle's device gone (dev_lost)
    std::atomic<bool> m_stopping{false}; //!< control-thread work must not touch the device after this
    QMutex m_shutdownMutex; //!< serialises control-thread shutdown from worker and owner threads

	rtlsdr_dev_t* m_dev;
	SampleVector m_convertBuffer;
	SampleSinkFifo* m_sampleFifo;
	ReplayBuffer<quint8> *m_replayBuffer;

	RTLSDRSettings m_settings;
	MessageQueue m_inputMessageQueue;  //!< Queue for asynchronous inbound communication
	// Dedicated control-plane thread. Device settings, raw register writes, SAGC updates and
	// timers must not run on the DSP engine thread (stalls sample FIFO consumption) nor on the
	// librtlsdr read-loop thread (control transfers do not complete there).
	QThread *m_controlThread = nullptr;
	QObject *m_controlContext = nullptr;

    std::atomic<int> m_rawControlErrors{0}; //!< consecutive failed SAGC raw control writes
    QObject *m_owner = nullptr; //!< input object to notify when a settings change could not be applied

    // Level of the raw 8-bit samples, measured per block. A sample at 0 or 255 is railed,
    // so the ADC is overloaded: that is the one thing about gain that is a fact and not an
    // impression, and it is what the GUI shows next to the gain.
    std::atomic<quint64> m_sampleBlockCount{0}; //!< sample blocks delivered by the async read callback
    std::atomic<float> m_peakDbfs{0.0f};    //!< peak magnitude of the last block, 0 dBFS = full scale
    std::atomic<float> m_rmsDbfs{0.0f};     //!< RMS of the last block; falls while peak stays up if the tuner compresses
    std::atomic<float> m_clipPercent{0.0f}; //!< percentage of samples at a rail in the last block
    // Interval meter levels accumulated from every callback block and consumed by the GUI.
    QMutex m_magSqMutex;
    double m_magSqSum{0.0};
    double m_magSqPeak{0.0};
    int m_magSqCount{0};
    double m_magSqLevel{1e-12};
    double m_magSqPeakLevel{1e-12};
    // Worst values over the current 10 s window. A one-pulse clip can sit between 500 ms GUI reads;
    // latching it catches it. Window length is 10 s of device samples, reset by the callback.
    std::atomic<float> m_latchedPeakDbfs{-120.0f};
    std::atomic<float> m_latchedRmsDbfs{-120.0f};
    std::atomic<float> m_latchedClipPercent{0.0f};
    float m_latchCurPeakDbfs{-120.0f};
    float m_latchCurRmsDbfs{-120.0f};
    float m_latchCurClipPercent{0.0f};
    qint64 m_latchBytes{0};
    // 500 ms window latched from every block. Published only when a window completes, so a
    // channel polling this at a slower rate (for example the ADS-B slow auto gain) always
    // receives a whole window and cannot miss a short pulse clip between live reads.
    static const int kWindowMs = 500;
    std::atomic<float> m_windowPeakDbfs{-120.0f};
    std::atomic<float> m_windowRmsDbfs{-120.0f};
    std::atomic<float> m_windowClipPercent{0.0f};
    std::atomic<quint32> m_windowSeq{0}; // incremented each time a 500 ms window completes
    double m_windowBlockPeakMagsq{0.0};
    double m_windowSumSq{0.0};
    qint64 m_windowSamples{0};
    qint64 m_windowClipped{0};
    std::atomic<int> m_appliedGain{0};
    // Live readback of the R82xx block, straight from the chip: reads always stream from
    // register 0, so one 16 byte transfer covers R00..R0F and every field below lives there.
    // Auto gain: sweeps the LNA index 0..15 once with fixed mixer/VGA trims, driven by a timer
    // in the thread that owns the device handle, where USB control transfers work. Candidate
    // values are written straight to the registers; level/clip come from the callback atomics.
    static const int kDeSteps = 16;
    QTimer m_deTimer;
    QElapsedTimer m_deClock;
    std::atomic<bool> m_deRunning{false};
    std::atomic<bool> m_deStopRequested{false};
    std::atomic<bool> m_deStartRequested{false};
    std::atomic<bool> m_deRan{false};
    std::atomic<int> m_deResVga{-1};
    std::atomic<int> m_deResMix{-1};
    std::atomic<int> m_deResLna{-1};
    std::atomic<int> m_deProgress{0};
    std::atomic<int> m_deTotal{kDeSteps};
    std::atomic<int> m_deStageA{0};
    std::atomic<int> m_deStageBest{-1};
    std::atomic<int> m_deBestLna{-1};
    int    m_deStage{0};        // 0 = LNA, 1 = mixer, 2 = VGA
    int    m_deStageStart{0};
    int    m_deStageEnd{kDeSteps - 1};
    int    m_deIdx{0};
    // Worst sample/rail over the current sweep step, updated inside accumulateLevel for every
    // block. Short ADS-B pulses are missed by sampling the instantaneous RMS at timer ticks;
    // latching the peak over the whole dwell captures them.
    std::atomic<float> m_dePeakHoldDbfs{-120.0f};
    std::atomic<float> m_deClipHoldPercent{0.0f};
    std::atomic<qint64> m_deDwellBytes{0};
    bool   m_deMeasuring{false};
    bool   m_deApplyOk{true};
    float  m_deScore[kDeSteps];
    bool   m_deValid[kDeSteps];
    int    m_deBest[3]{0, 0, 0};
    int    m_deBestIndex{-1};
    float  m_deBestFit{-1000.0f};
    uint8_t m_deOrig05{0};
    uint8_t m_deOrig07{0};
    uint8_t m_deOrig0c{0};
    uint8_t m_deBase05{0x90};
    uint8_t m_deBase07{0x60};
    uint8_t m_deBase0c{0x60};
    bool   m_deOrigValid{false};
    bool   m_deRestoreSwAgc{false}; // Software AGC was enabled when A was pressed: restore after sweep
    int    m_deVgaBase{8};
    void deStart();
    void deStop(bool restore);
    void deTick();
    void deFinalize();
    void deBeginStage(int stage);
    void deApplyStageCandidate(int index);
    bool deApplyCandidate(const int *v);

    bool swAgcStart();
    void swAgcStop(bool vgaMode);
    bool swAgcApplyValue(int val);
    bool swAgcApplyValueFast(int val);
    bool swAgcApplyStages(int lna, int mix, int val, bool live = false);
    void swAgcStep(float rmsDb, float clipPct, float peakDb);
    RtlSdrAdsbClipGuard m_adsbClipGuard;
    RtlSdrAdsbRssiEstimator m_adsbRssiEstimator;
    // One-shot probe of the hardware LNA/MIX AGC gains: temporarily makes the stages manual,
    // lets SAGC settle, enables each hardware AGC in turn, and derives its actual gain from the
    // VAGC word change while SAGC holds the output level.
    QTimer m_agcProbeTimer;
    QTimer m_chipReadbackTimer; //!< periodic R00..R0F readback so live gain/AGC state stays current
    QElapsedTimer m_agcProbeClock;
    std::atomic<bool> m_agcProbeRequested{false};
    std::atomic<int> m_agcProbeState{0};
    std::atomic<int> m_agcProbeLnaDbTenths{-99999};
    std::atomic<int> m_agcProbeMixDbTenths{-99999};
    int m_agcProbePhase{0};
    int m_agcProbeStableTicks{0};
    int m_agcProbeLastWord{0};
    bool m_agcProbeUseVga{false};
    int m_agcProbeRefLnaIdx{0};
    int m_agcProbeRefMixIdx{0};
    float m_agcProbeRefDb{0.0f};
    float m_agcProbeRefVgaDb{0.0f};
    float m_agcProbeRefRmsDb{0.0f};
    float m_agcProbeLastRms{-120.0f};
    quint32 m_agcProbeLastWindowSeq{0};
    double m_agcProbeWordSum{0.0};
    double m_agcProbeRmsSum{0.0};
    int m_agcProbeSampleCount{0};
    QElapsedTimer m_agcProbeAdjustClock;
    uint8_t m_agcProbeOrig05{0};
    uint8_t m_agcProbeOrig07{0};
    uint8_t m_agcProbeOrig0c{0x60};
    int m_agcProbeOrigPinWord{0};
    bool m_agcProbeOrigIfAgcEnabled{false};
    int m_agcProbeOrigIfAgcWord{0};
    int agcProbeLevel(float targetDb, int *wordOut, float *rmsOut);
    void agcProbeRestoreVga();
    void agcProbeTick();
    bool agcProbeWriteModes(bool lnaAgc, bool mixAgc);
    void agcProbeFinish(bool ok);
    // AGC mode selector helpers: front-end centring for Software AGC 50% and the slow ADS-B
    // VGA loop. Timers run in the thread object's event loop, where USB transfers work.
    void centerTick();
    void adsbAgcStart();
    void adsbAgcStop();
    void adsbAgcTick();
    bool adsbAgcWriteVga(int code);
    int  frontEndSliderPos() const;
    bool applyFrontEndSliderPos(int pos, bool dryRun, int *lnaOut, int *mixOut);
    QTimer m_centerTimer;
    QTimer m_adsbAgcTimer;
    QElapsedTimer m_adsbAgcClock;
    bool m_adsbAgcRunning{false};
    int m_adsbAgcVga{8};
    qint64 m_adsbAgcSettleUntil{0};
    qint64 m_adsbAgcUpHoldUntil{0};
    qint64 m_adsbAgcLowSince{-1};

    // Device-side SNR: signal power in the FM channel against the noise floor in the outer
    // passband, computed from the raw baseband samples. No demodulator data is involved.
    std::atomic<float> m_snrDb{-1.0f};
    static const int kSnrN = 1024;
    float m_snrRe[kSnrN];
    float m_snrIm[kSnrN];
    int m_snrFill{0};
    float m_snrHist[5]{0,0,0,0,0};
    int m_snrHistPos{0};
    void snrAccumulate(const quint8 *inBuf, qint32 len);
    void snrEstimate();
    void accumulateLevel(const quint8 *inBuf, qint32 len);

    std::atomic<int> m_reg00{-1};
    std::atomic<int> m_reg01{-1};
    std::atomic<int> m_reg02{-1};
    std::atomic<int> m_reg03{-1};
    std::atomic<int> m_reg04{-1};
    std::atomic<int> m_reg05{-1};
    std::atomic<int> m_reg06{-1};
    std::atomic<int> m_reg07{-1};
    std::atomic<int> m_reg08{-1};
    std::atomic<int> m_reg09{-1};
    std::atomic<int> m_reg0a{-1};
    std::atomic<int> m_reg0b{-1};
    std::atomic<int> m_reg0c{-1};
    std::atomic<int> m_reg0d{-1};
    std::atomic<int> m_reg0e{-1};
    std::atomic<int> m_reg0f{-1};
    std::atomic<int> m_agcR3LnaIndex{-1};      //!< live AGC LNA gain index from R3 (rtlsdr_r82xx_decode_gain)
    std::atomic<int> m_agcR3MixIndex{-1};      //!< live AGC mixer gain index from R3
    std::atomic<int> m_agcR3LnaDbTenths{-99999};
    std::atomic<int> m_agcR3MixDbTenths{-99999};
    std::atomic<int> m_ifBandwidthHz{-1}; //!< actual R820T IF filter bandwidth from R0A/R0B
    std::atomic<int> m_freqErrorTenthsHz{kFreqErrorInvalid}; //!< programmed LO/IF error in 0.1 Hz
    std::atomic<int> m_ifFreqRegWord{kIfFreqRegInvalid}; //!< programmed RTL2832 IF NCO 22-bit word
    std::atomic<int> m_rtlXtalHz{0}; //!< corrected RTL2832 crystal frequency in Hz
    std::atomic<int> m_firSumHalf{-1};    //!< sum of the 16 half-taps read back from page 1 0x1c..0x2f
    std::atomic<int> m_firTaps[16];       //!< last readback of the 16 half-taps (or kInvalidTap)
    std::atomic<int> m_rtlAgcVal[kRtl2832AgcFieldCount];
    std::atomic<int> m_agcIfVal{-1};
    std::atomic<int> m_swAgcDriven{-99999};
    // Actual IF_AGC_MAN word currently written in the chip (manual pin value or AGC output).
    std::atomic<int> m_pinWordActual{0};
    std::atomic<int> m_agcRfVal{-1};
    std::atomic<int> m_aagcLock{-1};
    std::atomic<int> m_dagcVal{-1};
    std::atomic<int> m_p0_08{-1};
    std::atomic<int> m_p0_19{-1};
    std::atomic<int> m_p1_b1{-1};
    std::atomic<int> m_p1_0c{-1};
    std::atomic<int> m_p1_0e{-1};
    // Direct sampling bypasses the R820T tuner. Keep raw tuner control (SAGC, readback,
    // gain writes) paused while it is active instead of chasing register failures.
    std::atomic<bool> m_directSamplingActive{false};
    // After a direct-sampling transition, ignore SAGC steps briefly and reset the clip guard:
    // the tuner reinit produces a full-scale transient that would otherwise trigger a large
    // false gain backoff and long holdoff.
    std::atomic<qint64> m_swAgcDsSettleUntilMs{0};
    std::atomic<bool> m_swAgcDsResetGuard{false};
    // software AGC: measures the samples and drives the RTL2832U IF_AGC pin (IF_AGC_MAN value)
    std::atomic<bool> m_swAgcActive{false};
    std::atomic<int> m_swAgcValue{0};
    std::atomic<float> m_swAgcGainDb{0.0f}; // SAGC total-gain output in dB
    float m_swAgcStartGainDb{-1.0f}; // saved overall gain to resume from on reopen/reload
    std::atomic<int> m_swAgcLnaTarget{0};
    std::atomic<int> m_swAgcMixTarget{0};
    std::atomic<int> m_swAgcLnaApplied{-1};
    std::atomic<int> m_swAgcMixApplied{-1};
    std::atomic<int> m_swAgcTargetTenths{-100}; // target in tenths of dBFS (-600..0)
    std::atomic<int> m_swAgcProfile{0};
    // Custom SAGC profile parameters (m_swAgcProfile == SWAGC_PROFILE_CUSTOM), parsed on the
    // control thread and read from the callback thread.
    std::atomic<int> m_customSwAgcMode{0};
    std::atomic<float> m_customSwAgcRmsTargetDb{-12.0f};
    std::atomic<float> m_customSwAgcRmsTauMs{100.0f};
    std::atomic<float> m_customSwAgcAttackTauMs{400.0f};
    std::atomic<float> m_customSwAgcReleaseTauMs{600.0f};
    std::atomic<float> m_customSwAgcDeadbandDb{0.05f};
    std::atomic<float> m_customSwAgcMaxStepDb{0.8f};
    std::atomic<float> m_customSwAgcClipBackoffDb{0.7f};
    std::atomic<float> m_customSwAgcClipThresholdPct{0.1f};
    std::atomic<float> m_customSwAgcPeakGuardDb{-1.0f};
    std::atomic<float> m_customSwAgcTargetPeakDb{-6.5f};
    std::atomic<float> m_customSwAgcPeakDecayPerStepDb{0.004f};
    std::atomic<float> m_customSwAgcMaxRiseStepDb{20.0f / 750.0f};
    std::atomic<float> m_customSwAgcRiseGain{0.2f};
    std::atomic<int> m_customSwAgcHoldoffSteps{8};
    std::atomic<float> m_adsbDeviceRssiDb{-120.0f};
    std::atomic<bool> m_adsbDeviceRssiValid{false};
    std::atomic<quint64> m_adsbDeviceRssiMatches{0};
    std::atomic<bool> m_adsbRssiResetRequested{true};
    // Callback-thread-only ADS-B RSSI loop session state.
    int m_adsbLastObservedMode{-1};
    quint64 m_swAgcAdsbLastMatches{0};
    int m_swAgcAdsbStaleSteps{0};
    int m_swAgcAdsbHoldoffSteps{0};
    int m_swAgcAdsbPendingDropSteps{0};
    float m_swAgcAdsbPendingDropDb{0.0f};
    std::atomic<int> m_gainDistribution{0};
    std::atomic<bool> m_swAgcGainOverridePending{false};
    std::atomic<float> m_swAgcGainOverrideDb{0.0f};
    std::atomic<int> m_swAgcApplied{0};
    std::atomic<bool> m_swAgcApplyPending{false};
    float m_swAgcRmsSmooth{-120.0f};
    int m_swAgcBlocks{0};
    float m_swAgcStepPeakDb{-120.0f};
    qint64 m_swAgcStepClipped{0};
    qint64 m_swAgcStepSamples{0};
    RtlSdrSwAgcCustomProfile customSwAgcProfile() const;
    bool swAgcProfileIsClipGuard(int profileIdx) const;
    void updateFreqError();
    void readChipRegisters();
    void readRtl2832AgcRegisters();
    bool writeFirTaps(const int *taps);
    void readFirTaps();

	DecimatorsU<qint32, quint8, SDR_RX_SAMP_SZ, 8, 127, true> m_decimatorsIQ;
	DecimatorsU<qint32, quint8, SDR_RX_SAMP_SZ, 8, 127, false> m_decimatorsQI;

	void run();
	void callbackIQ(const quint8* buf, qint32 len);
	void callbackQI(const quint8* buf, qint32 len);

	bool handleMessage(const Message& cmd);
	bool applySettings(const RTLSDRSettings& settings, const QStringList& settingsKeys, bool force);
	void notifySettingsRollback(const RTLSDRSettings& attempted, const RTLSDRSettings& accepted,
			const QStringList& failedKeys);

#ifndef __EMSCRIPTEN__
	static void callbackHelper(unsigned char* buf, uint32_t len, void* ctx);
#endif

private slots:
	void handleInputMessages();
};

#endif // INCLUDE_RTLSDRTHREAD_H
