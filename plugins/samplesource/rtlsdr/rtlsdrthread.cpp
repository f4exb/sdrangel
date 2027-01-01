///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2020 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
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

#include <QDebug>

#include <errno.h>
#include <cmath>

#ifdef _WIN32
# ifndef NOMINMAX
#  define NOMINMAX
# endif
# include <windows.h>
#else
# include <dlfcn.h>
#endif

#include "rtlsdrthread.h"
#include "rtlsdrfir.h"
#include "rtlsdrgainmap.h"
#include "rtlsdrvgain.h"

#include <algorithm>
#include <cstring>
#include <QVector>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDateTime>
#include <QMutexLocker>
#include "rtlsdrgaincurve.h"
#include "rtlsdrinput.h"

#include "dsp/devicesamplesource.h"
#include "dsp/samplesinkfifo.h"

#define FCD_BLOCKSIZE 16384

// SAGC loop constants selected by the profile dropdown. Times are time constants in ms:
// rmsTau averages the measured dBFS level, attackTau reduces gain when the output is too high,
// releaseTau increases gain when it is too low, and deadbandDb is the error ignored before
// moving the VGA word. FM starts near the measured DAGC response (~45 ms attack, ~75 ms
// release); AM uses a long average because its envelope follows programme modulation; SSB
// uses fast attack and slow release for speech.
struct SwAgcProfile
{
    float rmsTauMs;
    float attackTauMs;
    float releaseTauMs;
    float deadbandDb;
    float maxStepDb;
    float clipBackoffDb;
};

static const SwAgcProfile kSwAgcProfiles[] = {
    // The gain update reaches the tuner through a queued USB register write and the level is
    // measured through the asynchronous sample path, so the loop has roughly 100-150 ms of
    // lag. Time constants shorter than that, or a 3 dB/20 ms slew, make the loop limit-cycle
    // by +/-15 dB around the target. Keep the integral time constant well above the lag,
    // cap each step below 1 dB and spread the clip backoff over several steps.
    // The linear-dB ladder has a constant 0.996 dB-per-percent slope. With a 0.05 dB deadband
    // the integral time constants must stay long (400/550 ms) relative to the ~100-150 ms
    // write/measure path or the loop hunts; the old 0.5 dB deadband hid this by freezing the
    // output, which also made tenths target changes do nothing.
    // FM broadcast: constant envelope.
    {60.0f,   400.0f,  550.0f,  0.05f, 0.8f, 0.7f},
    // NFM voice: constant envelope, slower release
    {80.0f,   350.0f,  650.0f,  0.05f, 0.8f, 0.7f},
    // AM broadcast: programme envelope must not pump the loop
    {1000.0f, 600.0f,  1100.0f, 0.10f, 0.7f, 0.7f},
    // Ham SSB: faster attack on speech peaks, slow release between syllables
    {100.0f,  300.0f,  700.0f,  0.05f, 0.8f, 0.7f},
    // DAGC match: measured setpoint about -11.7 dBFS; 0.05 dB deadband lets the SAGC output
    // match that level with the target set to -11.7 dBFS.
    {50.0f,   400.0f,  500.0f,  0.05f, 0.8f, 0.7f},
    // ADS-B clip guard: ignores the RMS target (pulse RMS is low even for strong aircraft);
    // on ANY ADC clipping or a step peak at/above -3 dBFS it immediately decreases gain by
    // the calculated overload amount (profile backoff plus excess above the clip-band edge,
    // accounting for already-commanded drops from stale samples so there is no overshoot);
    // otherwise it creeps up at 20 dB per 15 s (~1.33 dB/s) as soon as the recent peak is
    // below -9.0 dBFS; the peak tracker releases at 2.5 dB/s so pulsed ADS-B peaks are
    // remembered across gaps (no creep/hunt between pulses) yet low gain recovers promptly.
    {50.0f,   200.0f,  400.0f,  0.0f,  2.0f, 2.0f}
};
static const int kSwAgcProfileCount = (int) (sizeof(kSwAgcProfiles) / sizeof(kSwAgcProfiles[0]));

// Control-link health shared with RTLSDRInput's periodic health check. Each logical raw
// register operation reports its final result (after its single bounded retry); failures are
// counted and a short run of consecutive unrecovered failures latches a fault so no timer or
// loop keeps hammering a stalled control endpoint. This is a per-stream session counter,
// cleared in the RTLSDRThread constructor.
static std::atomic<int> g_controlFailures{0};
static std::atomic<int> g_consecutiveControlFailures{0};
static std::atomic<bool> g_controlFault{false};
static const int kControlFaultConsecutive = 4;

static inline void noteControlResult(bool ok)
{
    if (ok) {
        if (!g_controlFault.load(std::memory_order_relaxed)) {
            g_consecutiveControlFailures.store(0, std::memory_order_relaxed);
        }
        return;
    }
    g_controlFailures.fetch_add(1, std::memory_order_relaxed);
    const int consecutive = g_consecutiveControlFailures.fetch_add(1, std::memory_order_relaxed) + 1;
    if (consecutive >= kControlFaultConsecutive) {
        g_controlFault.store(true, std::memory_order_relaxed);
    }
}

static inline bool controlFaulted()
{
    return g_controlFault.load(std::memory_order_relaxed);
}

int RTLSDRThread::rawControlErrors() const
{
    // Consecutive unrecovered control failures; a single recovered stall resets the count
    // (g_controlFault stays latched once the threshold is reached).
    return std::max(m_rawControlErrors.load(), g_consecutiveControlFailures.load());
}

static const SwAgcProfile& swAgcProfileFor(int idx)
{
    if (idx < 0 || idx >= kSwAgcProfileCount) idx = 0;
    return kSwAgcProfiles[idx];
}

RtlSdrSwAgcCustomProfile RTLSDRThread::customSwAgcProfile() const
{
    RtlSdrSwAgcCustomProfile p;
    p.mode = m_customSwAgcMode.load();
    p.rmsTargetDb = m_customSwAgcRmsTargetDb.load();
    p.rmsTauMs = m_customSwAgcRmsTauMs.load();
    p.attackTauMs = m_customSwAgcAttackTauMs.load();
    p.releaseTauMs = m_customSwAgcReleaseTauMs.load();
    p.deadbandDb = m_customSwAgcDeadbandDb.load();
    p.maxStepDb = m_customSwAgcMaxStepDb.load();
    p.clipBackoffDb = m_customSwAgcClipBackoffDb.load();
    p.clipThresholdPct = m_customSwAgcClipThresholdPct.load();
    p.peakGuardDb = m_customSwAgcPeakGuardDb.load();
    p.targetPeakDb = m_customSwAgcTargetPeakDb.load();
    p.peakDecayPerStepDb = m_customSwAgcPeakDecayPerStepDb.load();
    p.maxRiseStepDb = m_customSwAgcMaxRiseStepDb.load();
    p.riseGain = m_customSwAgcRiseGain.load();
    p.holdoffSteps = m_customSwAgcHoldoffSteps.load();
    p.clamp();
    return p;
}

bool RTLSDRThread::swAgcProfileIsClipGuard(int profileIdx) const
{
    (void) profileIdx;
    return m_customSwAgcMode.load() == RtlSdrSwAgcCustomProfile::SENSOR_PEAK;
}

// RTL2832U 32-tap symmetric baseband FIR (16 unique taps, outer to inner) running at 28.8 MHz.
// Default is librtlsdr's DAB/FM set; Wide flat trades some stopband at 2 MHz for a flatter
// passband to ~1.05 MHz and deeper rejection beyond 2.2 MHz (sum 2048, ±0.9 dB to 1.05 MHz).
RTLSDRThread::RTLSDRThread(rtlsdr_dev_t* dev, SampleSinkFifo* sampleFifo, ReplayBuffer<quint8> *replayBuffer, const RTLSDRSettings& settings, QObject* owner) :
	QThread(),
	m_running(false),
	m_dev(dev),
	m_convertBuffer(FCD_BLOCKSIZE),
	m_sampleFifo(sampleFifo),
	m_replayBuffer(replayBuffer),
	m_owner(owner)
{
    setObjectName("RTLSDR");
    m_swAgcStartGainDb = settings.m_swAgcGainDb;
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        m_rtlAgcVal[f].store(-1);
    }
    for (int i = 0; i < RtlSdrFir::kTapCount; i++) {
        m_firTaps[i].store(RtlSdrFir::kInvalidTap);
    }

    // New worker/session: clear the per-session control-link failure counters.
    g_controlFailures.store(0);
    g_consecutiveControlFailures.store(0);
    g_controlFault.store(false);
    m_directSamplingActive.store(false);
    m_stopping.store(false);

    // Keep all USB control-plane work off the DSP engine thread (which consumes the sample
    // FIFO) and off the librtlsdr read-loop thread (where control transfers do not land).
    m_controlThread = new QThread();
    m_controlThread->setObjectName("RTLSDRControl");
    m_controlContext = new QObject();
    m_controlContext->moveToThread(m_controlThread);
    m_deTimer.moveToThread(m_controlThread);
    m_centerTimer.moveToThread(m_controlThread);
    m_adsbAgcTimer.moveToThread(m_controlThread);
    m_agcProbeTimer.moveToThread(m_controlThread);
    m_chipReadbackTimer.moveToThread(m_controlThread);
    m_controlThread->start();

    connect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, m_controlContext, [this]() { handleInputMessages(); });
    m_deTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_deTimer, &QTimer::timeout, m_controlContext, [this]() { deTick(); });
    connect(&m_centerTimer, &QTimer::timeout, m_controlContext, [this]() { centerTick(); });
    connect(&m_adsbAgcTimer, &QTimer::timeout, m_controlContext, [this]() { adsbAgcTick(); });
    m_agcProbeTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_agcProbeTimer, &QTimer::timeout, m_controlContext, [this]() { agcProbeTick(); });
    connect(&m_chipReadbackTimer, &QTimer::timeout, m_controlContext, [this]() {
        if (!m_stopping.load() && !controlFaulted() && !m_directSamplingActive.load()) {
            readChipRegisters();
        }
    });

    // Initial settings already include USB register writes; run them in the control thread.
    QMetaObject::invokeMethod(m_controlContext, [this, settings]() {
        applySettings(settings, QStringList(), true);
        // Operational readback for live gain/AGC state and reporting (10 Hz).
        m_chipReadbackTimer.start(100);
    }, Qt::BlockingQueuedConnection);
}

RTLSDRThread::~RTLSDRThread()
{
    qDebug() << "RTLSDRThread::~RTLSDRThread";
    if (m_running) {
        stopWork();
    }
    shutdownControl();
    delete m_controlContext;
    m_controlContext = nullptr;
    delete m_controlThread;
    m_controlThread = nullptr;
}

void RTLSDRThread::startWork()
{
    m_startWaitMutex.lock();
    start();
    while (!m_running) {
        m_startWaiter.wait(&m_startWaitMutex, 100);
    }
	m_startWaitMutex.unlock();
}

void RTLSDRThread::stopWork()
{
    m_stopping.store(true);     // no queued callback/timer may issue another control transfer
    m_deRunning.store(false);   // a run cannot continue without samples
    m_swAgcActive.store(false);
    // Join the control thread BEFORE cancelling the async read. This guarantees that no
    // libusb control transfer is in flight while rtlsdr_read_async() frees its async
    // transfers; doing it the other way round crashed in libusb's critical section when
    // the device was closed/reloaded after a USB error.
    shutdownControl();

    if (m_running)
    {
        m_running = false; // Cause run() to finish
#ifndef __EMSCRIPTEN__
        // Cancel from this side as well. The callback also cancels, but that only
        // works while transfers keep completing: if the device stalls (worn port,
        // USB error, driver glitch) no callback ever runs again and wait() below
        // blocks forever, freezing the GUI thread that called stop() with no way
        // out short of unplugging the dongle. rtlsdr_cancel_async() is safe to
        // call from another thread and forces rtlsdr_read_async() to return.
        if (m_dev) {
            rtlsdr_cancel_async(m_dev);
        }

        // The cancel only acts on a read that is already active: a stop that lands
        // between the run loop and rtlsdr_read_async() is lost, and a plain wait()
        // would then block until a USB error. Keep cancelling while waiting.
        while (!wait(100))
        {
            if (m_dev) {
                rtlsdr_cancel_async(m_dev);
            }
        }
#endif
    }
}

void RTLSDRThread::run()
{
	int res;

	m_running = true;
	m_startWaiter.wakeAll();

    while (m_running)
    {
#ifndef __EMSCRIPTEN__
        if ((res = rtlsdr_read_async(m_dev, &RTLSDRThread::callbackHelper, this, 32, FCD_BLOCKSIZE)) < 0)
        {
            // Our librtlsdr returns LIBUSB_ERROR_IO (-1) when dev_lost was set, even when
            // a cancel/stop made m_running false first. A failed submit after removal
            // returns LIBUSB_ERROR_NO_DEVICE (-4). Remember that the handle itself is
            // poisoned, not merely stopped, so the owner does not call rtlsdr_close() on it.
            if (res == -1 || res == -4) {
                m_deviceLost.store(true);
            }
            if (m_running) {
                // res is the code the library returned: the only record of why the read stopped
                qCritical("RTLSDRThread: async read error: %d", res);
                m_errorExit = true; // a USB error, not the stop the owner asked for
            }
            break;
        }
#else
        int len = 0;
        unsigned char buf[FCD_BLOCKSIZE];

        if ((res = rtlsdr_read_sync(m_dev, buf, sizeof(buf), &len)) < 0)
        {
            qCritical("RTLSDRThread: read error: %s", strerror(errno));
            break;
        }
        else
        {
            if (m_settings.m_iqOrder) {
                callbackIQ(buf, len);
            } else {
                callbackQI(buf, len);
            }
        }
#endif
    }

    m_stopping.store(true);
    m_swAgcActive.store(false);
    // Stop the control thread before this worker finishes: Qt's finished() handler may
    // immediately delete this object, and the RTLSDRInput teardown may close the device.
    shutdownControl();
    m_running = false;
}

void RTLSDRThread::shutdownControl()
{
    QMutexLocker shutdownLocker(&m_shutdownMutex);
    m_stopping.store(true);
    m_swAgcActive.store(false);
    if (!m_controlThread) {
        return;
    }
    auto stopTimers = [this]() {
        m_deTimer.stop();
        m_centerTimer.stop();
        m_adsbAgcTimer.stop();
        m_agcProbeTimer.stop();
        m_chipReadbackTimer.stop();
        m_adsbAgcRunning = false;
    };
    if (m_controlThread->isRunning()) {
        if (QThread::currentThread() == m_controlThread) {
            stopTimers();
            return;
        }
        if (m_controlContext) {
            // BlockingQueued runs behind any lambda already queued on the control thread.
            // Those lambdas see m_stopping and return without touching m_dev; one already
            // inside a transfer finishes before this returns.
            QMetaObject::invokeMethod(m_controlContext, stopTimers, Qt::BlockingQueuedConnection);
        }
    }
    if (QThread::currentThread() != m_controlThread) {
        m_controlThread->quit();
        m_controlThread->wait();
    }
}

//  Decimate according to specified log2 (ex: log2=4 => decim=16)
//  Len is total samples (i.e. one I and Q pair will have len=2)
void RTLSDRThread::callbackIQ(const quint8* inBuf, qint32 len)
{
    if (len > 0) m_sampleBlockCount.fetch_add(1, std::memory_order_relaxed);
    snrAccumulate(inBuf, len);
    accumulateLevel(inBuf, len);

    SampleVector::iterator it = m_convertBuffer.begin();

    // Save data to replay buffer
    m_replayBuffer->lock();
    bool replayEnabled = m_replayBuffer->getSize() > 0;
    if (replayEnabled) {
        m_replayBuffer->write(inBuf, len);
    }

    const quint8* buf = inBuf;
    qint32 remaining = len;

    while (remaining > 0)
    {
        // Choose between live data or replayed data
        if (replayEnabled && m_replayBuffer->useReplay()) {
            len = m_replayBuffer->read(remaining, buf);
        } else {
            len = remaining;
        }
        remaining -= len;

        if (m_settings.m_log2Decim == 0)
        {
            m_decimatorsIQ.decimate1(&it, buf, len);
        }
        else
        {
            if (m_settings.m_fcPos == 0) // Infradyne
            {
                switch (m_settings.m_log2Decim)
                {
                case 1:
                    m_decimatorsIQ.decimate2_inf(&it, buf, len);
                    break;
                case 2:
                    m_decimatorsIQ.decimate4_inf(&it, buf, len);
                    break;
                case 3:
                    m_decimatorsIQ.decimate8_inf(&it, buf, len);
                    break;
                case 4:
                    m_decimatorsIQ.decimate16_inf(&it, buf, len);
                    break;
                case 5:
                    m_decimatorsIQ.decimate32_inf(&it, buf, len);
                    break;
                case 6:
                    m_decimatorsIQ.decimate64_inf(&it, buf, len);
                    break;
                default:
                    break;
                }
            }
            else if (m_settings.m_fcPos == 1) // Supradyne
            {
                switch (m_settings.m_log2Decim)
                {
                case 1:
                    m_decimatorsIQ.decimate2_sup(&it, buf, len);
                    break;
                case 2:
                    m_decimatorsIQ.decimate4_sup(&it, buf, len);
                    break;
                case 3:
                    m_decimatorsIQ.decimate8_sup(&it, buf, len);
                    break;
                case 4:
                    m_decimatorsIQ.decimate16_sup(&it, buf, len);
                    break;
                case 5:
                    m_decimatorsIQ.decimate32_sup(&it, buf, len);
                    break;
                case 6:
                    m_decimatorsIQ.decimate64_sup(&it, buf, len);
                    break;
                default:
                    break;
                }
            }
            else // Centered
            {
                switch (m_settings.m_log2Decim)
                {
                case 1:
                    m_decimatorsIQ.decimate2_cen(&it, buf, len);
                    break;
                case 2:
                    m_decimatorsIQ.decimate4_cen(&it, buf, len);
                    break;
                case 3:
                    m_decimatorsIQ.decimate8_cen(&it, buf, len);
                    break;
                case 4:
                    m_decimatorsIQ.decimate16_cen(&it, buf, len);
                    break;
                case 5:
                    m_decimatorsIQ.decimate32_cen(&it, buf, len);
                    break;
                case 6:
                    m_decimatorsIQ.decimate64_cen(&it, buf, len);
                    break;
                default:
                    break;
                }
            }
        }
    }

    m_replayBuffer->unlock();

    m_sampleFifo->write(m_convertBuffer.begin(), it);

#ifndef __EMSCRIPTEN__
    if (!m_running)
        rtlsdr_cancel_async(m_dev);
#endif
}

void RTLSDRThread::callbackQI(const quint8* inBuf, qint32 len)
{
    if (len > 0) m_sampleBlockCount.fetch_add(1, std::memory_order_relaxed);
    accumulateLevel(inBuf, len);
    SampleVector::iterator it = m_convertBuffer.begin();

    // Save data to replay buffer
    m_replayBuffer->lock();
    bool replayEnabled = m_replayBuffer->getSize() > 0;
    if (replayEnabled) {
        m_replayBuffer->write(inBuf, len);
    }

    const quint8* buf = inBuf;
    qint32 remaining = len;

    while (remaining > 0)
    {
        // Choose between live data or replayed data
        if (replayEnabled && m_replayBuffer->useReplay()) {
            len = m_replayBuffer->read(remaining, buf);
        } else {
            len = remaining;
        }
        remaining -= len;

        if (m_settings.m_log2Decim == 0)
        {
            m_decimatorsQI.decimate1(&it, buf, len);
        }
        else
        {
            if (m_settings.m_fcPos == 0) // Infradyne
            {
                switch (m_settings.m_log2Decim)
                {
                case 1:
                    m_decimatorsQI.decimate2_inf(&it, buf, len);
                    break;
                case 2:
                    m_decimatorsQI.decimate4_inf(&it, buf, len);
                    break;
                case 3:
                    m_decimatorsQI.decimate8_inf(&it, buf, len);
                    break;
                case 4:
                    m_decimatorsQI.decimate16_inf(&it, buf, len);
                    break;
                case 5:
                    m_decimatorsQI.decimate32_inf(&it, buf, len);
                    break;
                case 6:
                    m_decimatorsQI.decimate64_inf(&it, buf, len);
                    break;
                default:
                    break;
                }
            }
            else if (m_settings.m_fcPos == 1) // Supradyne
            {
                switch (m_settings.m_log2Decim)
                {
                case 1:
                    m_decimatorsQI.decimate2_sup(&it, buf, len);
                    break;
                case 2:
                    m_decimatorsQI.decimate4_sup(&it, buf, len);
                    break;
                case 3:
                    m_decimatorsQI.decimate8_sup(&it, buf, len);
                    break;
                case 4:
                    m_decimatorsQI.decimate16_sup(&it, buf, len);
                    break;
                case 5:
                    m_decimatorsQI.decimate32_sup(&it, buf, len);
                    break;
                case 6:
                    m_decimatorsQI.decimate64_sup(&it, buf, len);
                    break;
                default:
                    break;
                }
            }
            else // Centered
            {
                switch (m_settings.m_log2Decim)
                {
                case 1:
                    m_decimatorsQI.decimate2_cen(&it, buf, len);
                    break;
                case 2:
                    m_decimatorsQI.decimate4_cen(&it, buf, len);
                    break;
                case 3:
                    m_decimatorsQI.decimate8_cen(&it, buf, len);
                    break;
                case 4:
                    m_decimatorsQI.decimate16_cen(&it, buf, len);
                    break;
                case 5:
                    m_decimatorsQI.decimate32_cen(&it, buf, len);
                    break;
                case 6:
                    m_decimatorsQI.decimate64_cen(&it, buf, len);
                    break;
                default:
                    break;
                }
            }
        }
    }

    m_replayBuffer->unlock();

    m_sampleFifo->write(m_convertBuffer.begin(), it);

#ifndef __EMSCRIPTEN__
    if (!m_running)
        rtlsdr_cancel_async(m_dev);
#endif
}

#ifndef __EMSCRIPTEN__
void RTLSDRThread::callbackHelper(unsigned char* buf, uint32_t len, void* ctx)
{
	RTLSDRThread* thread = (RTLSDRThread*) ctx;

    if (thread->m_settings.m_iqOrder) {
    	thread->callbackIQ(buf, len);
    } else {
        thread->callbackQI(buf, len);
    }
}
#endif

void RTLSDRThread::handleInputMessages()
{
    Message* message;

    while ((message = m_inputMessageQueue.pop()))
    {
        if (!handleMessage(*message)) {
            qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
        }
        delete message;
    }
}

bool RTLSDRThread::handleMessage(const Message& cmd)
{
    if (RTLSDRInput::MsgConfigureRTLSDR::match(cmd))
    {
        auto& conf = (const RTLSDRInput::MsgConfigureRTLSDR&) cmd;

        applySettings(conf.getSettings(), conf.getSettingsKeys(), conf.getForce());

        return true;
    }
    else
    {
        return false;
    }
}

/*
 * Raw tuner/demodulator register access lives in librtlsdr forks that export it
 * (rtlsdrblog/rtl-sdr-blog). Resolve those symbols at runtime rather than at link time, so
 * this plugin still builds and runs against a stock librtlsdr: the added register controls
 * then simply have no backing registers to read or write.
 */
typedef int (*R82xxReadBlockFn)(rtlsdr_dev_t *, uint8_t, uint8_t *, int);
typedef int (*R82xxWriteRegForcedFn)(rtlsdr_dev_t *, uint8_t, uint8_t);
typedef int (*R82xxWriteRegMaskedFn)(rtlsdr_dev_t *, uint8_t, uint8_t, uint8_t);
typedef int (*Rtl2832ReadRegFn)(rtlsdr_dev_t *, uint8_t, uint16_t, uint8_t *);
typedef int (*Rtl2832WriteRegFn)(rtlsdr_dev_t *, uint8_t, uint16_t, uint8_t);
typedef int (*R82xxCenterFreqErrorFn)(rtlsdr_dev_t *, double *);
typedef int (*R82xxIfFreqRegFn)(rtlsdr_dev_t *, int32_t *);

// Layout matches rtlsdr_r82xx_gain_t / r82xx_agc_gain_t in the librtlsdr fork.
struct R82xxAgcGain
{
    uint8_t lna_index;
    uint8_t mixer_index;
    int lna_gain_tenths_db;
    int mixer_gain_tenths_db;
    int total_gain_tenths_db;
};
typedef int (*R82xxDecodeGainFn)(uint8_t, R82xxAgcGain *);

struct R82xxRawApi
{
    R82xxReadBlockFn    readBlock;
    R82xxWriteRegForcedFn writeRegForced;
    R82xxWriteRegMaskedFn writeRegMasked;
    Rtl2832ReadRegFn    rtl2832Read;
    Rtl2832WriteRegFn   rtl2832Write;
    R82xxDecodeGainFn   decodeGain;
    R82xxCenterFreqErrorFn centerFreqError;
    R82xxIfFreqRegFn    ifFreqReg;

    R82xxRawApi()
        : readBlock(nullptr),
          writeRegForced(nullptr),
          writeRegMasked(nullptr),
          rtl2832Read(nullptr),
          rtl2832Write(nullptr),
          decodeGain(nullptr),
          centerFreqError(nullptr),
          ifFreqReg(nullptr)
    {
        readBlock      = (R82xxReadBlockFn) resolve("rtlsdr_r82xx_read_block");
        writeRegForced = (R82xxWriteRegForcedFn) resolve("rtlsdr_r82xx_write_reg_forced");
        writeRegMasked = (R82xxWriteRegMaskedFn) resolve("rtlsdr_r82xx_write_reg");
        rtl2832Read    = (Rtl2832ReadRegFn) resolve("rtlsdr_rtl2832_read_reg");
        rtl2832Write   = (Rtl2832WriteRegFn) resolve("rtlsdr_rtl2832_write_reg");
        decodeGain     = (R82xxDecodeGainFn) resolve("rtlsdr_r82xx_decode_gain");
        centerFreqError = (R82xxCenterFreqErrorFn) resolve("rtlsdr_get_center_freq_error");
        ifFreqReg      = (R82xxIfFreqRegFn) resolve("rtlsdr_get_if_freq_reg");
    }

    bool available() const
    {
        return readBlock && writeRegForced && writeRegMasked && rtl2832Read && rtl2832Write;
    }

    static void *resolve(const char *name)
    {
#ifdef _WIN32
        static HMODULE module = nullptr;
        if (!module) {
            const char *names[] = { "rtlsdr.dll", "librtlsdr.dll", "librtlsdr-0.dll", nullptr };
            for (int i = 0; names[i] && !module; i++) {
                module = GetModuleHandleA(names[i]);
            }
            if (!module) {
                module = GetModuleHandleA(nullptr); // statically linked fallback
            }
        }
        return module ? (void *) GetProcAddress(module, name) : nullptr;
#else
        void *sym = dlsym(RTLD_DEFAULT, name);
        if (sym) {
            return sym;
        }
        static void *handle = nullptr;
        if (!handle) {
            const char *libs[] = {
                "librtlsdr.so.0", "librtlsdr.so",
                "librtlsdr.dylib", "librtlsdr.0.dylib", nullptr
            };
            for (int i = 0; libs[i] && !handle; i++) {
                handle = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
            }
        }
        return handle ? dlsym(handle, name) : nullptr;
#endif
    }
};

static R82xxRawApi &r82xxRawApi()
{
    static R82xxRawApi api;
    return api;
}

bool rtlsdrRawRegisterAccessAvailable()
{
    return r82xxRawApi().available();
}

/*
 * Read the R82xx register block through the RTL2832 bridge. Single transfers fail
 * occasionally at high sample rates (about one in five at 3.2 MS/s), and a settings change
 * must not be dropped because one USB control transfer misbehaved, so retry briefly.
 */
static bool r82xxReadBlock(rtlsdr_dev_t *dev, uint8_t *block)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.readBlock || controlFaulted()) {
        return false;
    }
    // One bounded retry: a USB EP0 STALL (LIBUSB_ERROR_PIPE, -9) is self-clearing on the
    // next SETUP. Never loop on it: persistent failures are surfaced to the link health guard.
    if (api.readBlock(dev, 0, block, 16) == 0) {
        noteControlResult(true);
        return true;
    }
    QThread::msleep(2);
    if (!controlFaulted() && api.readBlock(dev, 0, block, 16) == 0) {
        noteControlResult(true);
        return true;
    }
    noteControlResult(false);
    return false;
}

static bool r82xxWriteForced(rtlsdr_dev_t *dev, uint8_t reg, uint8_t val)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.writeRegForced || controlFaulted()) {
        return false;
    }
    if (api.writeRegForced(dev, reg, val) == 0) {
        noteControlResult(true);
        return true;
    }
    QThread::msleep(2);
    if (!controlFaulted() && api.writeRegForced(dev, reg, val) == 0) {
        noteControlResult(true);
        return true;
    }
    noteControlResult(false);
    return false;
}

/*
 * Masked write through librtlsdr's shadow-bound path. Unlike the forced whole-byte write,
 * this preserves the other fields of write-only registers (R16, R25, R26) exactly as the
 * driver last programmed them, and keeps the driver's shadow cache in step.
 */
static bool r82xxWriteMasked(rtlsdr_dev_t *dev, uint8_t reg, uint8_t val, uint8_t mask)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.writeRegMasked || controlFaulted()) {
        return false;
    }
    if (api.writeRegMasked(dev, reg, val, mask) == 0) {
        noteControlResult(true);
        return true;
    }
    QThread::msleep(2);
    if (!controlFaulted() && api.writeRegMasked(dev, reg, val, mask) == 0) {
        noteControlResult(true);
        return true;
    }
    noteControlResult(false);
    return false;
}

static bool r82xxDeviceSupported(rtlsdr_dev_t *dev)
{
    if (!dev) {
        return false;
    }
    const int tunerType = rtlsdr_get_tuner_type(dev);
    return (tunerType == RTLSDR_TUNER_R820T) || (tunerType == RTLSDR_TUNER_R828D);
}

static bool rawRegisterAccessForDevice(rtlsdr_dev_t *dev)
{
    return r82xxRawApi().available() && r82xxDeviceSupported(dev);
}

// Demodulator register access goes over the same USB bridge. One bounded retry per logical
// operation, then report failure; persistent stalls must stop the stream, not be hammered.
static bool rtl2832ReadReg(rtlsdr_dev_t *dev, int page, int reg, uint8_t *val)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.rtl2832Read || controlFaulted()) {
        return false;
    }
    if (api.rtl2832Read(dev, (uint8_t) page, (uint16_t) reg, val) == 0) {
        noteControlResult(true);
        return true;
    }
    QThread::msleep(2);
    if (!controlFaulted() && api.rtl2832Read(dev, (uint8_t) page, (uint16_t) reg, val) == 0) {
        noteControlResult(true);
        return true;
    }
    noteControlResult(false);
    return false;
}

static bool rtl2832WriteReg(rtlsdr_dev_t *dev, int page, int reg, uint8_t val)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.rtl2832Write || controlFaulted()) {
        return false;
    }
    if (api.rtl2832Write(dev, (uint8_t) page, (uint16_t) reg, val) == 0) {
        noteControlResult(true);
        return true;
    }
    QThread::msleep(2);
    if (!controlFaulted() && api.rtl2832Write(dev, (uint8_t) page, (uint16_t) reg, val) == 0) {
        noteControlResult(true);
        return true;
    }
    noteControlResult(false);
    return false;
}

struct R82xxRegValue
{
    uint8_t reg;
    uint8_t val;
};

/*
 * Write a set of R82xx registers (R00..R0F) as one verified operation. The previous bytes are
 * read first; every changed register is written with the forced variant, then the whole block
 * is read back. On any failure the original bytes are restored and checked. The library's
 * normal write path skips a register whose shadow copy already matches, so the forced variant
 * is required for fields the chip updates itself (AGC loops).
 */
static bool r82xxApplyRegs(rtlsdr_dev_t *dev, const R82xxRegValue *writes, int count)
{
    if (count <= 0) {
        return true;
    }
    for (int i = 0; i < count; i++) {
        if (writes[i].reg > 0x0f) {
            qWarning("R82xx: refusing unverifiable register 0x%02x", writes[i].reg);
            return false;
        }
        for (int j = 0; j < i; j++) {
            if (writes[j].reg == writes[i].reg && writes[j].val != writes[i].val) {
                qWarning("R82xx: conflicting values for register 0x%02x", writes[i].reg);
                return false;
            }
        }
    }

    uint8_t before[16];
    if (!r82xxReadBlock(dev, before)) {
        qWarning("R82xx: could not read register block before write");
        return false;
    }

    uint8_t current[16];
    std::memcpy(current, before, sizeof(current));
    bool needed = false;
    for (int i = 0; i < count; i++) {
        if (current[writes[i].reg] != writes[i].val) {
            needed = true;
        }
    }
    if (!needed) {
        return true;
    }

    bool verified = false;
    for (int attempt = 0; attempt < 2 && !verified && !controlFaulted(); attempt++) {
        bool writesOk = true;
        for (int i = 0; i < count; i++) {
            if (current[writes[i].reg] != writes[i].val) {
                if (!r82xxWriteForced(dev, writes[i].reg, writes[i].val)) {
                    writesOk = false;
                    break;
                }
            }
        }
        if (writesOk && r82xxReadBlock(dev, current)) {
            verified = true;
            for (int i = 0; i < count; i++) {
                if (current[writes[i].reg] != writes[i].val) {
                    verified = false;
                    break;
                }
            }
        }
        if (!verified && attempt < 1 && !controlFaulted()) {
            QThread::msleep(3);
        }
    }
    if (controlFaulted()) {
        return false;
    }
    if (verified) {
        return true;
    }

    bool rollbackOk = true;
    for (int i = 0; i < count; i++) {
        if (before[writes[i].reg] != writes[i].val) {
            if (!r82xxWriteForced(dev, writes[i].reg, before[writes[i].reg])) {
                rollbackOk = false;
            }
        }
    }
    uint8_t after[16];
    if (!r82xxReadBlock(dev, after)) {
        rollbackOk = false;
    } else {
        for (int i = 0; i < count; i++) {
            if (before[writes[i].reg] != writes[i].val && after[writes[i].reg] != before[writes[i].reg]) {
                rollbackOk = false;
            }
        }
    }
    qWarning("R82xx: register write/readback failed; rollback %s", rollbackOk ? "verified" : "FAILED");
    return false;
}

/*
 * Write one field of one R82xx register with read-modify-write, readback verification and
 * rollback on failure.
 */
static bool r82xxWriteField(rtlsdr_dev_t *dev, uint8_t reg, uint8_t val, uint8_t mask)
{
    if (reg > 0x0f || mask == 0) {
        return false;
    }
    uint8_t block[16];
    if (!r82xxReadBlock(dev, block)) {
        return false;
    }
    const uint8_t nv = (uint8_t) ((block[reg] & ~mask) | (val & mask));
    R82xxRegValue write = { reg, nv };
    return r82xxApplyRegs(dev, &write, 1);
}

/*
 * RTL2832U demodulator register writes are single-byte USB transfers. Verify each write with a
 * readback, retry briefly on failure, and restore the previous byte on an unrecoverable error.
 * This also catches a write that the low-level export reported as successful but the chip did
 * not accept.
 */
static bool rtl2832WriteRegExact(rtlsdr_dev_t *dev, int page, int reg, uint8_t val)
{
    bool verified = false;
    for (int attempt = 0; attempt < 2 && !verified && !controlFaulted(); attempt++) {
        if (rtl2832WriteReg(dev, page, reg, val)) {
            uint8_t got = 0;
            if (rtl2832ReadReg(dev, page, reg, &got) && got == val) {
                verified = true;
                break;
            }
        }
        if (attempt < 1 && !controlFaulted()) {
            QThread::msleep(3);
        }
    }
    return verified;
}

static bool rtl2832WriteRegVerified(rtlsdr_dev_t *dev, int page, int reg, uint8_t val)
{
    uint8_t before = 0;
    if (!rtl2832ReadReg(dev, page, reg, &before)) {
        return false;
    }
    if (before == val) {
        return true;
    }
    if (rtl2832WriteRegExact(dev, page, reg, val)) {
        return true;
    }
    const bool rollbackOk = rtl2832WriteRegExact(dev, page, reg, before);
    qWarning("RTL2832U: write page %d reg 0x%02x = 0x%02x failed; rollback %s",
             page, reg, val, rollbackOk ? "verified" : "FAILED");
    return false;
}

/*
 * Replace one bit field of an RTL2832U register with a clamped value. The other bits in the
 * byte are preserved. The current byte is read fresh for every attempt so a concurrent hardware
 * update of an unrelated bit cannot be overwritten by a stale snapshot.
 */
static bool rtl2832WriteField(
        rtlsdr_dev_t *dev, int page, int reg, int shift, int width,
        int value, int minVal, int maxVal)
{
    if (width <= 0 || width > 8 || shift < 0 || (shift + width) > 8) {
        return false;
    }
    value = qBound(minVal, value, maxVal);
    const int fieldMask = (1 << width) - 1;
    const uint8_t mask = (uint8_t) (fieldMask << shift);
    const uint8_t bits = (uint8_t) (((value & fieldMask) << shift) & 0xff);

    uint8_t before = 0;
    if (!rtl2832ReadReg(dev, page, reg, &before)) {
        return false;
    }

    for (int attempt = 0; attempt < 2 && !controlFaulted(); attempt++) {
        uint8_t current = 0;
        if (!rtl2832ReadReg(dev, page, reg, &current)) {
            if (attempt < 1 && !controlFaulted()) QThread::msleep(3);
            continue;
        }
        const uint8_t want = (uint8_t) ((current & ~mask) | bits);
        if (current == want) {
            return true;
        }
        if (rtl2832WriteRegExact(dev, page, reg, want)) {
            return true;
        }
        if (attempt < 1 && !controlFaulted()) QThread::msleep(3);
    }
    if (controlFaulted()) {
        return false;
    }

    const bool rollbackOk = rtl2832WriteRegExact(dev, page, reg, before);
    qWarning("RTL2832U: field write page %d reg 0x%02x shift %d width %d failed; rollback %s",
             page, reg, shift, width, rollbackOk ? "verified" : "FAILED");
    return false;
}

/*
 * Drive the RTL2832U IF_AGC manual 14-bit value safely. The value occupies page 1 0x0C[5:0]
 * (bits 13:8) and 0x0D (bits 7:0); 0x0C bit 6 enables the manual output. All values are clamped
 * to the signed 14-bit encoding range (-8192..8191) before any byte is written; the full range
 * is supported by the measured R820T VGA response (rtlsdrvgain.h).
 *
 * Enabling the manual output writes the value bytes while the output is disabled and sets the
 * enable bit last. While the output is already enabled, byte changes are ordered and bridged so
 * every intermediate 14-bit word is also inside the signed 14-bit range. A failed transfer rolls
 * back to a valid previous state (never to a previously out-of-range word).
 */
static bool rtl2832SetIfAgcWord(
        rtlsdr_dev_t *dev, int raw, bool enable,
        uint8_t *outHi = nullptr, uint8_t *outLo = nullptr)
{
    raw = r82xxClampIfAgcRaw(raw);
    const int code = raw & 0x3fff;
    const uint8_t targetHiBits = (uint8_t) ((code >> 8) & 0x3f);
    const uint8_t targetLo = (uint8_t) (code & 0xff);

    uint8_t h0 = 0, l0 = 0;
    if (!rtl2832ReadReg(dev, 1, 0x0C, &h0) || !rtl2832ReadReg(dev, 1, 0x0D, &l0)) {
        qWarning("RTL2832U: could not read IF_AGC_MAN state");
        return false;
    }

    const uint8_t hBase = (uint8_t) (h0 & 0x80);
    auto makeHi = [hBase](uint8_t hiBits, bool en) -> uint8_t {
        return (uint8_t) (hBase | (en ? 0x40 : 0) | (hiBits & 0x3f));
    };
    auto wordSafe = [](uint8_t hiBits, uint8_t lo) -> bool {
        int w = ((int) hiBits << 8) | lo;
        if (w & 0x2000) w -= 0x4000;
        return w >= kR82xxIfAgcRawMin && w <= kR82xxIfAgcRawMax;
    };

    const bool oldEnabled = (h0 & 0x40) != 0;
    const int oldCode = ((int) (h0 & 0x3f) << 8) | l0;
    const int oldSigned = (oldCode & 0x2000) ? (oldCode - 0x4000) : oldCode;
    const bool oldSafe = (oldSigned >= kR82xxIfAgcRawMin) && (oldSigned <= kR82xxIfAgcRawMax);
    const uint8_t targetHi = makeHi(targetHiBits, enable);

    if (!enable) {
        if (oldEnabled) {
            // Disconnect the manual drive first. Do not roll back to an unsafe old word.
            if (!rtl2832WriteRegExact(dev, 1, 0x0C, makeHi((uint8_t) (h0 & 0x3f), false))) {
                qWarning("RTL2832U: could not disable IF_AGC manual output");
                return false;
            }
        }
        if (!rtl2832WriteRegVerified(dev, 1, 0x0D, targetLo) ||
            !rtl2832WriteRegVerified(dev, 1, 0x0C, targetHi)) {
            // Manual output remains disabled: a safe state for the tuner.
            qWarning("RTL2832U: could not write disabled IF_AGC manual value");
            return false;
        }
        if (outHi) *outHi = targetHi;
        if (outLo) *outLo = targetLo;
        return true;
    }

    if (!oldEnabled || !oldSafe) {
        if (oldEnabled) {
            // The old word is out of range. Disable first without any rollback that could
            // re-enable it.
            if (!rtl2832WriteRegExact(dev, 1, 0x0C, makeHi((uint8_t) (h0 & 0x3f), false))) {
                qWarning("RTL2832U: could not disable out-of-range IF_AGC manual output");
                return false;
            }
        }
        // Load the target value while manual output is disabled, then enable it last.
        const uint8_t disabledHi = makeHi(targetHiBits, false);
        if (!rtl2832WriteRegExact(dev, 1, 0x0D, targetLo) ||
            !rtl2832WriteRegExact(dev, 1, 0x0C, disabledHi) ||
            !rtl2832WriteRegExact(dev, 1, 0x0C, targetHi)) {
            rtl2832WriteRegExact(dev, 1, 0x0C, disabledHi); // leave manual output off
            qWarning("RTL2832U: could not enable IF_AGC manual output safely");
            return false;
        }
        if (outHi) *outHi = targetHi;
        if (outLo) *outLo = targetLo;
        return true;
    }

    // Already enabled with a safe word: move between safe words one byte at a time.
    struct Step { int reg; uint8_t val; uint8_t oldVal; };
    Step steps[3];
    int count = 0;
    uint8_t curH = h0;
    uint8_t curL = l0;
    auto addLow = [&](uint8_t v) {
        if (v != curL) {
            steps[count++] = { 0x0D, v, curL };
            curL = v;
        }
    };
    auto addHigh = [&](uint8_t v) {
        if (v != curH) {
            steps[count++] = { 0x0C, v, curH };
            curH = v;
        }
    };

    const uint8_t oldHiBits = (uint8_t) (h0 & 0x3f);
    if (oldHiBits == targetHiBits) {
        addLow(targetLo);
    } else if (l0 == targetLo) {
        addHigh(targetHi);
    } else if (wordSafe(oldHiBits, targetLo)) {
        addLow(targetLo);
        addHigh(targetHi);
    } else if (wordSafe(targetHiBits, l0)) {
        addHigh(targetHi);
        addLow(targetLo);
    } else {
        // Both direct orders have an out-of-range intermediate. 0x0F is a high byte for
        // which every low byte is inside the safe range, so bridge through it.
        const uint8_t bridgeHi = makeHi(0x0F, true);
        addHigh(bridgeHi);
        addLow(targetLo);
        addHigh(targetHi);
    }

    for (int i = 0; i < count; i++) {
        if (!rtl2832WriteRegExact(dev, 1, steps[i].reg, steps[i].val)) {
            bool rollbackOk = true;
            for (int j = i; j >= 0; --j) {
                if (!rtl2832WriteRegExact(dev, 1, steps[j].reg, steps[j].oldVal)) {
                    rollbackOk = false;
                }
            }
            if (!rollbackOk) {
                rtl2832WriteRegExact(dev, 1, 0x0C, makeHi(oldHiBits, false));
            }
            qWarning("RTL2832U: IF_AGC_MAN step failed; rollback %s",
                     rollbackOk ? "verified" : "left output disabled");
            return false;
        }
    }
    if (outHi) *outHi = targetHi;
    if (outLo) *outLo = targetLo;
    return true;
}

/*
 * Fast live update of the IF_AGC manual word for the SAGC loop. Once the pin is known to be
 * enabled with a safe cached word, it uses that cache instead of reading both registers on
 * every 20 ms step and writes only the bytes that changed. Any inconsistency or bus failure
 * falls back to the full read/verify/safe-order function above so a failed update cannot be
 * left half-applied.
 */
static bool rtl2832SetIfAgcWordLive(
        rtlsdr_dev_t *dev, int raw, uint8_t curHi, int curWord,
        uint8_t *outHi, int *outWord)
{
    raw = r82xxClampIfAgcRaw(raw);
    const int curCode = curWord & 0x3fff;
    const uint8_t curHiBits = (uint8_t) (curHi & 0x3f);
    if (((curHi & 0x40) == 0) || (curHiBits != (uint8_t) ((curCode >> 8) & 0x3f))
        || (curWord < kR82xxIfAgcRawMin) || (curWord > kR82xxIfAgcRawMax)) {
        uint8_t hi = 0, lo = 0;
        if (!rtl2832SetIfAgcWord(dev, raw, true, &hi, &lo)) {
            return false;
        }
        if (outHi) *outHi = hi;
        if (outWord) *outWord = raw;
        return true;
    }
    if (raw == curWord) {
        if (outHi) *outHi = curHi;
        if (outWord) *outWord = raw;
        return true;
    }

    const int code = raw & 0x3fff;
    const uint8_t targetHiBits = (uint8_t) ((code >> 8) & 0x3f);
    const uint8_t targetLo = (uint8_t) (code & 0xff);
    const uint8_t hBase = (uint8_t) (curHi & 0x80);
    const uint8_t targetHi = (uint8_t) (hBase | 0x40 | targetHiBits);
    const uint8_t curLo = (uint8_t) (curCode & 0xff);
    auto wordSafe = [](uint8_t hiBits, uint8_t lo) -> bool {
        int w = ((int) hiBits << 8) | lo;
        if (w & 0x2000) w -= 0x4000;
        return w >= kR82xxIfAgcRawMin && w <= kR82xxIfAgcRawMax;
    };

    struct Step { int reg; uint8_t val; };
    Step steps[3];
    int count = 0;
    uint8_t curH = curHi;
    uint8_t curL = curLo;
    auto addLow = [&](uint8_t v) {
        if (v != curL) {
            steps[count++] = { 0x0D, v };
            curL = v;
        }
    };
    auto addHigh = [&](uint8_t v) {
        if (v != curH) {
            steps[count++] = { 0x0C, v };
            curH = v;
        }
    };
    if (curHiBits == targetHiBits) {
        addLow(targetLo);
    } else if (curLo == targetLo) {
        addHigh(targetHi);
    } else if (wordSafe(curHiBits, targetLo)) {
        addLow(targetLo);
        addHigh(targetHi);
    } else if (wordSafe(targetHiBits, curLo)) {
        addHigh(targetHi);
        addLow(targetLo);
    } else {
        addHigh((uint8_t) (hBase | 0x40 | 0x0f));
        addLow(targetLo);
        addHigh(targetHi);
    }

    for (int i = 0; i < count; i++) {
        if (!rtl2832WriteRegExact(dev, 1, steps[i].reg, steps[i].val)) {
            // Re-read and apply/repair with the full safe function.
            uint8_t hi = 0, lo = 0;
            if (!rtl2832SetIfAgcWord(dev, raw, true, &hi, &lo)) {
                return false;
            }
            if (outHi) *outHi = hi;
            if (outWord) *outWord = raw;
            return true;
        }
    }
    if (outHi) *outHi = targetHi;
    if (outWord) *outWord = raw;
    return true;
}

// Put the RTL2832U IF_AGC output into a defined safe state before connecting the R820T VAGC
// pin. An enabled out-of-range or disabled manual output is replaced with a clamped, enabled
// manual word; otherwise the pin would see an out-of-spec voltage or an undefined level.
static bool rtl2832EnsureSafeIfAgcDrive(rtlsdr_dev_t *dev, bool *changed = nullptr)
{
    if (changed) *changed = false;
    uint8_t h = 0, l = 0;
    if (!rtl2832ReadReg(dev, 1, 0x0C, &h) || !rtl2832ReadReg(dev, 1, 0x0D, &l)) {
        return false;
    }
    int raw = ((int) (h & 0x3f) << 8) | l;
    if (raw & 0x2000) raw -= 0x4000;
    const bool enabled = (h & 0x40) != 0;
    const bool safe = (raw >= kR82xxIfAgcRawMin) && (raw <= kR82xxIfAgcRawMax);
    if (enabled && safe) {
        return true;
    }
    const int safeWord = r82xxClampIfAgcRaw(raw);
    qWarning("RTL2832U: loading safe IF_AGC_MAN %d (was %d%s) before enabling VAGC pin",
             safeWord, raw, enabled ? ", out of range" : ", disabled");
    const bool ok = rtl2832SetIfAgcWord(dev, safeWord, true);
    if (ok && changed) *changed = true;
    return ok;
}

// ---- device-side SNR --------------------------------------------------------------------
// A radix-2 FFT over 1024 raw samples. Signal power is summed over the FM channel (+-90 kHz),
// noise is the median bin power from 120 to 200 kHz either side - bands that are inside the
// passband but outside the signal - scaled to the signal bandwidth. This is a property of the
// receiver, measured on the same samples the demodulator gets.

static void fftRadix2(float *re, float *im, int n)
{
    for (int i = 1, j = 0; i < n; i++)
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) { j ^= bit; }
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }

    for (int len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * M_PI / (double) len;
        const float wr = (float) std::cos(ang);
        const float wi = (float) std::sin(ang);

        for (int i = 0; i < n; i += len)
        {
            float cr = 1.0f, ci = 0.0f;
            for (int k = 0; k < len / 2; k++)
            {
                const float ur = re[i + k], ui = im[i + k];
                const float xr = re[i + k + len / 2], xi = im[i + k + len / 2];
                const float vr = xr * cr - xi * ci;
                const float vi = xr * ci + xi * cr;
                re[i + k] = ur + vr; im[i + k] = ui + vi;
                re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
                const float ncr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr; cr = ncr;
            }
        }
    }
}

void RTLSDRThread::getMagSqLevels(double& avg, double& peak, int& nbSamples)
{
    QMutexLocker locker(&m_magSqMutex);

    if (m_magSqCount > 0) {
        m_magSqLevel = m_magSqSum / (double) m_magSqCount;
        m_magSqPeakLevel = m_magSqPeak;
    }
    avg = m_magSqLevel;
    peak = m_magSqPeakLevel;
    nbSamples = (m_magSqCount == 0) ? 1 : m_magSqCount;
    m_magSqSum = 0.0;
    m_magSqPeak = 0.0;
    m_magSqCount = 0;
}

void RTLSDRThread::accumulateLevel(const quint8 *inBuf, qint32 len)
{
    if (len <= 0) {
        return;
    }

    // Peak and clipping of the raw samples, before conversion. A byte at 0 or 255 is railed:
    // the converter is overloaded, which is what a gain set too high actually looks like.
    // Peak uses complex magnitude so an overloaded I/Q pair can read above 0 dBFS (up to
    // +3.01 dBFS at both rails); using max(|I|,|Q|) clipped that at 0.1 dBFS and hid overload
    // severity from the Pk loop and the level report.
    qint32 clipped = 0;
    double sumSq = 0.0;
    double blockMagSqSum = 0.0;
    double blockMagSqPeak = 0.0;

    // Process I/Q pairs so the meter uses the same complex magnitude-squared convention as
    // the channel and RemoteTCPInput meters.
    for (qint32 i = 0; i < len; i += 2)
    {
        quint8 vi = inBuf[i];
        int di = 127 - (int) vi;
        if (di < 0) di = -di;
        sumSq += (double) di * (double) di;
        if ((vi == 0) || (vi == 255)) clipped++;

        int dq = 0;
        if (i + 1 < len) {
            quint8 vq = inBuf[i + 1];
            dq = 127 - (int) vq;
            if (dq < 0) dq = -dq;
            sumSq += (double) dq * (double) dq;
            if ((vq == 0) || (vq == 255)) clipped++;
        }

        const double magsq = ((double) di * di + (double) dq * dq) / (127.0 * 127.0);
        blockMagSqSum += magsq;
        if (magsq > blockMagSqPeak) blockMagSqPeak = magsq;
    }

    const double rms = std::sqrt(sumSq / (double) len);
    const float peakDb = blockMagSqPeak > 0.0 ? 10.0f * std::log10((float) blockMagSqPeak) : -120.0f;
    const float rmsDb = rms > 0.0 ? 20.0f * std::log10((float) (rms / 127.0)) : -120.0f;
    const float clipPct = 100.0f * (float) clipped / (float) len;

    const int magSqSamples = (len + 1) / 2;
    if (magSqSamples > 0) {
        QMutexLocker locker(&m_magSqMutex);
        m_magSqSum += blockMagSqSum;
        if (blockMagSqPeak > m_magSqPeak) m_magSqPeak = blockMagSqPeak;
        m_magSqCount += magSqSamples;
    }

    m_peakDbfs.store(peakDb);
    m_rmsDbfs.store(rmsDb);
    m_clipPercent.store(clipPct);

    // Device-local ADS-B pulse RSSI estimator (independent of any demodulator channel).
    // Run it only while the ADS-B RSSI profile is active, so the existing RMS and Peak
    // profiles pay no cost. The session starts fresh whenever SAGC is switched on or the
    // selected profile/sensor changes.
    const int adsbModeNow = m_customSwAgcMode.load();
    if (adsbModeNow != m_adsbLastObservedMode) {
        m_adsbLastObservedMode = adsbModeNow;
        m_adsbRssiResetRequested.store(true);
    }
    const bool adsbRssiSessionActive =
        adsbModeNow == RtlSdrSwAgcCustomProfile::SENSOR_ADSB
        && m_swAgcActive.load();
    if (m_adsbRssiResetRequested.exchange(false)) {
        m_adsbRssiEstimator.reset();
        m_swAgcAdsbLastMatches = 0;
        m_swAgcAdsbStaleSteps = 0;
        m_swAgcAdsbHoldoffSteps = 0;
        m_swAgcAdsbPendingDropSteps = 0;
        m_swAgcAdsbPendingDropDb = 0.0f;
        m_adsbDeviceRssiDb.store(m_adsbRssiEstimator.rssiDb());
        m_adsbDeviceRssiValid.store(false);
        m_adsbDeviceRssiMatches.store(0);
    }
    if (adsbRssiSessionActive) {
        m_adsbRssiEstimator.feed(inBuf, len, m_settings.m_devSampleRate,
                                 (int) m_settings.m_rfBandwidth);
        m_adsbDeviceRssiDb.store(m_adsbRssiEstimator.rssiDb());
        m_adsbDeviceRssiValid.store(m_adsbRssiEstimator.valid());
        m_adsbDeviceRssiMatches.store(m_adsbRssiEstimator.matches());
    } else {
        m_adsbDeviceRssiValid.store(false);
    }
    m_deDwellBytes.fetch_add(len, std::memory_order_relaxed);

    // Latch the worst peak/clip across every block for the auto-gain sweep. ADS-B pulses can
    // be shorter than the timer interval, so reading the instantaneous values misses them.
    float heldPeak = m_dePeakHoldDbfs.load(std::memory_order_relaxed);
    while (peakDb > heldPeak && !m_dePeakHoldDbfs.compare_exchange_weak(heldPeak, peakDb, std::memory_order_relaxed)) {}
    float heldClip = m_deClipHoldPercent.load(std::memory_order_relaxed);
    while (clipPct > heldClip && !m_deClipHoldPercent.compare_exchange_weak(heldClip, clipPct, std::memory_order_relaxed)) {}

    // Latched peak and clip over a 10 s window (device sample rate is complex samples/s,
    // 2 bytes per sample). Publish the running worst so the GUI fills immediately, and start
    // a fresh window every 10 s so a one-off pulse eventually clears.
    if (peakDb > m_latchCurPeakDbfs) {
        m_latchCurPeakDbfs = peakDb;
    }
    if (rmsDb > m_latchCurRmsDbfs) {
        m_latchCurRmsDbfs = rmsDb;
    }
    if (clipPct > m_latchCurClipPercent) {
        m_latchCurClipPercent = clipPct;
    }
    m_latchBytes += len;
    const int rate = std::max(100000, m_settings.m_devSampleRate);
    const qint64 windowBytes = 20LL * (qint64) rate;
    if (m_latchBytes >= windowBytes) {
        m_latchedPeakDbfs.store(m_latchCurPeakDbfs);
        m_latchedRmsDbfs.store(m_latchCurRmsDbfs);
        m_latchedClipPercent.store(m_latchCurClipPercent);
        m_latchCurPeakDbfs = -120.0f;
        m_latchCurRmsDbfs = -120.0f;
        m_latchCurClipPercent = 0.0f;
        m_latchBytes = 0;
    } else {
        m_latchedPeakDbfs.store(m_latchCurPeakDbfs);
        m_latchedRmsDbfs.store(m_latchCurRmsDbfs);
        m_latchedClipPercent.store(m_latchCurClipPercent);
    }

    // 500 ms window over every block, published when the window completes. Peak takes the
    // largest sample in the window, RMS is over the whole window and clip is the percentage of
    // all window samples at a rail. A channel can poll this at any rate without missing a
    // brief pulse: the completed window stays readable until the next one completes.
    m_windowBlockPeakMagsq = std::max(m_windowBlockPeakMagsq, blockMagSqPeak);
    m_windowSumSq += sumSq;
    m_windowSamples += len;
    m_windowClipped += clipped;
    const qint64 fastWindowBytes = 2LL * (qint64) rate * kWindowMs / 1000;
    if (m_windowSamples >= fastWindowBytes)
    {
        const double winRms = m_windowSamples > 0 ? std::sqrt(m_windowSumSq / (double) m_windowSamples) : 0.0;
        const float winPeakDb = m_windowBlockPeakMagsq > 0.0
            ? 10.0f * std::log10((float) m_windowBlockPeakMagsq) : -120.0f;
        const float winRmsDb = winRms > 0.0 ? 20.0f * std::log10((float) (winRms / 127.0)) : -120.0f;
        const float winClipPct = 100.0f * (float) m_windowClipped / (float) m_windowSamples;
        m_windowPeakDbfs.store(winPeakDb);
        m_windowRmsDbfs.store(winRmsDb);
        m_windowClipPercent.store(winClipPct);
        m_windowSeq.fetch_add(1, std::memory_order_relaxed);
        m_windowBlockPeakMagsq = 0.0;
        m_windowSumSq = 0.0;
        m_windowSamples = 0;
        m_windowClipped = 0;
    }

    // Run the Software AGC calculation always so its intended VGA-pin output is visible for
    // troubleshooting even when the loop is disengaged. swAgcStep only writes hardware while
    // m_swAgcActive is true; otherwise m_swAgcValue is the shadow/intended output.
    {
        // Fixed ~20 ms control period at any sample rate: one block is 8192 complex samples,
        // so the number of blocks per control step scales with devSampleRate.
        const double blockMs = 8192.0 * 1000.0 / (double) std::max(1000, m_settings.m_devSampleRate);
        const int blocksPerStep = qMax(1, (int) std::lround(20.0 / blockMs));
        const float swAgcRmsTauMs = m_customSwAgcRmsTauMs.load();
        const float alpha = qBound(0.001f, 1.0f - (float) std::exp(-(float) blockMs / std::max(1.0f, swAgcRmsTauMs)), 1.0f);
        m_swAgcRmsSmooth = (m_swAgcRmsSmooth < -110.0f)
                ? rmsDb
                : m_swAgcRmsSmooth + alpha * (rmsDb - m_swAgcRmsSmooth);
        // SAGC steps run every ~20 ms, which spans several 8192-sample callback blocks at
        // high sample rates. Aggregate the worst peak and all clipped samples over every block
        // in the step; using only the last block made the clip guard miss ~5 of 6 blocks and
        // let short ADS-B pulses clip between seen blocks.
        m_swAgcStepPeakDb = qMax(m_swAgcStepPeakDb, peakDb);
        m_swAgcStepClipped += clipped;
        m_swAgcStepSamples += len;
        if (++m_swAgcBlocks >= blocksPerStep) {
            m_swAgcBlocks = 0;
            const float stepClipPct = m_swAgcStepSamples > 0
                ? 100.0f * (float) m_swAgcStepClipped / (float) m_swAgcStepSamples
                : 0.0f;
            const float stepPeakDb = m_swAgcStepPeakDb;
            m_swAgcStepPeakDb = -120.0f;
            m_swAgcStepClipped = 0;
            m_swAgcStepSamples = 0;
            swAgcStep(rmsDb, stepClipPct, stepPeakDb);
        }
    }
}

void RTLSDRThread::snrAccumulate(const quint8 *inBuf, qint32 len)
{
    for (qint32 i = 0; i + 1 < len; i += 2)
    {
        if (m_snrFill >= kSnrN) {
            snrEstimate();
            m_snrFill = 0;
        }
        m_snrRe[m_snrFill] = ((float) inBuf[i] - 127.4f) / 127.0f;
        m_snrIm[m_snrFill] = ((float) inBuf[i + 1] - 127.4f) / 127.0f;
        m_snrFill++;
    }
}

void RTLSDRThread::snrEstimate()
{
    const int n = kSnrN;
    float re[kSnrN], im[kSnrN];

    for (int i = 0; i < n; i++)
    {
        const float w = 0.5f - 0.5f * (float) std::cos(2.0 * M_PI * i / (n - 1));
        re[i] = m_snrRe[i] * w;
        im[i] = m_snrIm[i] * w;
    }

    fftRadix2(re, im, n);

    float power[kSnrN];
    for (int i = 0; i < n; i++) {
        power[i] = re[i] * re[i] + im[i] * im[i];
    }

    const double binHz = (double) m_settings.m_devSampleRate / (double) n;
    const int dcBins = (int) (15000.0 / binHz);           // the RTL-SDR DC spike: exclude it
    const int sigBins = (int) (90000.0 / binHz);          // +-90 kHz
    const int noiseLo = (int) (120000.0 / binHz);
    const int noiseHi = (int) (200000.0 / binHz);

    if (sigBins < 2 || noiseHi >= n / 2) {
        return;
    }

    double signal = 0.0;
    for (int k = dcBins; k <= sigBins; k++) {
        signal += power[k] + power[n - k];
    }

    QVector<float> band;
    for (int k = noiseLo; k <= noiseHi; k++) {
        band.append(power[k]);
        band.append(power[n - k]);
    }
    std::sort(band.begin(), band.end());
    const double noisePerBin = band.isEmpty() ? 0.0 : band[band.size() / 2];
    const double noise = noisePerBin * 2.0 * (sigBins - dcBins + 1);

    if (noise <= 0.0 || signal <= 0.0) {
        return;
    }

    // Smooth over the last few frames: a single 1024 point estimate swings by several dB,
    // which is more than the differences the optimiser is trying to resolve.
    const float raw = (float) (10.0 * std::log10(signal / noise));
    m_snrHist[m_snrHistPos] = raw;
    m_snrHistPos = 0;
    m_snrDb.store(raw);   // single frame: shortest measurement window
}


// ---- auto gain -------------------------------------------------------------------------
// Deterministic sweep of the gain stages, run in the thread that owns the device handle where
// USB control transfers work. Stage 0 sweeps the LNA index 0..15 with fixed low-noise mixer/VGA
// trims; on weak signals (e.g. ADS-B at 1090 MHz) that whole range can sit below the ADC floor,
// so if the LNA ends at max and the level is still low, stage 1 raises the mixer and then stage
// 2 raises the VGA, keeping the LNA at its best index. This follows the receiver gain order:
// the LNA (lowest noise figure) gets gain first, the mixer conversion stage next, and the IF VGA
// last, with VGA held at the stock driver's fixed code 8 (16.3 dB) while LNA and mixer are swept.
// The same full sweep runs regardless of whether Software AGC was on; the loop is paused for the
// sweep and restored afterwards. Each step latches the peak and clip over all blocks in a 150 ms
// dwell (catching short ADS-B pulses that an instantaneous RMS sample misses), rejects any
// clipped or hot step (peak above -3 dBFS), and picks the highest peak that keeps headroom.

static const int kDeVgaTrim = 8;        // stock driver fixed VGA code (16.3 dB)
static const int kDeMixTrim = 3;        // low mixer trim while sweeping LNA
static const qint64 kDeSettleMs = 20;   // let the new gain reach the samples
static const qint64 kDeMeasureMs = 150; // dwell long enough to latch a short ADS-B pulse
static const qint64 kDeMaxMeasureMs = 500; // extend if USB stalls left too few blocks
static const float kDeClipLimitPct = 0.0f;  // no railed samples tolerated
static const float kDePeakHeadroomDb = -3.0f; // keep this much peak headroom below full scale
static const float kDeTieDb = 0.25f;    // adjacent steps this close: prefer the lower gain
// Continue to the next stage while the best peak is still more than 1 dB below the headroom
// target. The old -12 dBFS gate sat right on the measured baseline level, so a fraction of a
// dB of pulse variation could skip the mixer sweep completely (MIX 3) on one run and run it
// (MIX 10+) on the previous run.
static const float kDeContinueLevelDb = -4.0f;

// One write per register, from the block cached at the start of the sweep: the old code did a
// read-modify-write for each of six fields (12 USB transfers) on every step, which alone made
// a sweep take seconds.
bool RTLSDRThread::deApplyCandidate(const int *v)
{
    const uint8_t r05 = (uint8_t) ((m_deBase05 & ~0x1fu) | 0x10u | (v[2] & 0x0f)); // LNA manual
    const uint8_t r07 = (uint8_t) ((m_deBase07 & ~0x1fu) | (v[1] & 0x0f));         // mixer manual
    const uint8_t r0c = (uint8_t) ((m_deBase0c & ~0x1fu) | (v[0] & 0x0f));         // VGA code

    // USB control transfers fail intermittently at high sample rates. Never measure a step
    // whose gain write was lost or only partly applied: r82xxApplyRegs verifies all three bytes
    // and restores the previous values on failure.
    const R82xxRegValue writes[3] = {
        { 0x05, r05 },
        { 0x07, r07 },
        { 0x0c, r0c }
    };
    if (r82xxApplyRegs(m_dev, writes, 3)) {
        m_reg05.store(r05);
        m_reg07.store(r07);
        m_reg0c.store(r0c);
        return true;
    }

    qWarning("RTLSDRThread::deApplyCandidate: register write/readback failed (want %02x/%02x/%02x)",
             r05, r07, r0c);
    return false;
}

void RTLSDRThread::deApplyStageCandidate(int index)
{
    m_deMeasuring = false;
    int v[3];
    if (m_deStage == 0) {
        v[0] = m_deVgaBase; v[1] = kDeMixTrim; v[2] = index;
    } else if (m_deStage == 1) {
        v[0] = m_deVgaBase; v[1] = index; v[2] = m_deBest[2];
    } else {
        v[0] = index; v[1] = m_deBest[1]; v[2] = m_deBest[2];
    }
    m_deApplyOk = deApplyCandidate(v);
}

void RTLSDRThread::deBeginStage(int stage)
{
    m_deStage = stage;
    m_deStageA.store(stage);
    for (int i = 0; i < kDeSteps; i++) {
        m_deScore[i] = -1000.0f;
        m_deValid[i] = false;
    }

    if (stage == 0) {
        m_deStageStart = 0;
        m_deStageEnd = kDeSteps - 1;
        m_deBest[0] = m_deVgaBase;
        m_deBest[1] = kDeMixTrim;
        m_deStageBest.store(-1);
    } else if (stage == 1) {
        // mixer sweep: keep the stage-0 best as the baseline candidate at the starting trim
        m_deStageStart = kDeMixTrim + 1;
        m_deStageEnd = kDeSteps - 1;
        m_deScore[kDeMixTrim] = m_deBestFit;
        m_deValid[kDeMixTrim] = true;
        m_deStageBest.store(kDeMixTrim);
    } else {
        // VGA sweep: keep the stage-1 best as the baseline candidate at the fixed trim
        m_deStageStart = kDeVgaTrim + 1;
        m_deStageEnd = kDeSteps - 1;
        m_deScore[kDeVgaTrim] = m_deBestFit;
        m_deValid[kDeVgaTrim] = true;
        m_deStageBest.store(kDeVgaTrim);
    }

    m_deTotal.store(m_deStageEnd - m_deStageStart + 1);
    m_deProgress.store(0);
    m_deIdx = m_deStageStart;
    m_deMeasuring = false;
    deApplyStageCandidate(m_deIdx);
    m_deClock.restart();
}

void RTLSDRThread::requestDeStart()
{
    m_deStartRequested.store(true);
    QMetaObject::invokeMethod(m_controlContext, [this]() {
        if (m_stopping.load()) return;
        if (m_deStartRequested.exchange(false) && !m_deRunning.load()) {
            deStart();
        }
    }, Qt::QueuedConnection);
}

void RTLSDRThread::requestDeStop()
{
    m_deStopRequested.store(true);
    QMetaObject::invokeMethod(m_controlContext, [this]() {
        if (m_stopping.load()) return;
        if (m_deStopRequested.exchange(false) && m_deRunning.load()) {
            deStop(true);
        }
    }, Qt::QueuedConnection);
}

void RTLSDRThread::deStart()
{
    if (m_deRunning.load() || !rawRegisterAccessForDevice(m_dev)) {
        return;
    }

    m_deRestoreSwAgc = m_settings.m_swAgc;
    m_deVgaBase = kDeVgaTrim;

    uint8_t block[16];
    m_deOrigValid = r82xxReadBlock(m_dev, block);
    if (m_deOrigValid) {
        m_deOrig05 = block[0x05];
        m_deOrig07 = block[0x07];
        m_deOrig0c = block[0x0c];
        m_deBase05 = block[0x05];
        m_deBase07 = block[0x07];
        m_deBase0c = block[0x0c];
    } else {
        m_deBase05 = (uint8_t) (0x90 | (m_settings.m_lnaGain & 0x0f));
        m_deBase07 = (uint8_t) (0x60 | (m_settings.m_mixGain & 0x0f));
        m_deBase0c = (uint8_t) (0x60 | (m_settings.m_vgaCode & 0x0f));
    }

    // Software AGC drives the VGA from the VAGC pin and would cancel every gain step and
    // override the VGA code found by the sweep. Pause the loop for the sweep and explicitly
    // release the pin (not the saved user mode); deStop restores Software AGC afterward if it
    // was enabled when A was pressed. The sweep itself is identical whether Software AGC or the
    // VGA pin was on before A, so its result does not depend on the prior pin/loop state.
    if (m_swAgcActive.load()) {
        swAgcStop(false);
    }

    const int curLna = m_reg05.load() >= 0 ? (m_reg05.load() & 0x0f)
                                           : (m_settings.m_lnaGain & 0x0f);
    m_deBest[0] = m_deVgaBase;
    m_deBest[1] = kDeMixTrim;
    m_deBest[2] = qBound(0, curLna, kDeSteps - 1);
    m_deBestIndex = -1;
    m_deBestFit = -1000.0f;
    m_deBestLna.store(-1);
    m_deStageBest.store(-1);
    m_deStopRequested.store(false);
    m_deRan.store(false);
    m_deRunning.store(true);

    deBeginStage(0);
    m_deTimer.start(10);
}

void RTLSDRThread::deTick()
{
    if (controlFaulted() || m_stopping.load()) {
        m_deTimer.stop();
        m_deRunning.store(false);
        return;
    }
    if (!m_deRunning.load()) {
        m_deTimer.stop();
        return;
    }
    if (m_deStopRequested.exchange(false)) {
        deStop(true);
        return;
    }

    if (!m_deMeasuring) {
        if (m_deClock.elapsed() < kDeSettleMs) {
            return;
        }
        // Start the dwell only after the new gain has settled, from a clean latch.
        m_dePeakHoldDbfs.store(-120.0f);
        m_deClipHoldPercent.store(0.0f);
        m_deDwellBytes.store(0);
        m_deClock.restart();
        m_deMeasuring = true;
        return;
    }

    if (m_deClock.elapsed() < kDeMeasureMs) {
        return;
    }

    const qint64 dwellBytes = m_deDwellBytes.load(std::memory_order_relaxed);
    const qint64 minBytes = qMax<qint64>(65536, (qint64) m_settings.m_devSampleRate / 8);
    if (dwellBytes < minBytes && m_deClock.elapsed() < kDeMaxMeasureMs) {
        return;
    }

    const float peakDb = m_dePeakHoldDbfs.load();
    const float clip = m_deClipHoldPercent.load();
    const bool valid = m_deApplyOk && (dwellBytes >= minBytes)
                    && (clip <= kDeClipLimitPct) && (peakDb <= kDePeakHeadroomDb);
    const int i = m_deIdx;

    m_deScore[i] = peakDb;
    m_deValid[i] = valid;
    qDebug("RTLSDRThread::deTick stage %d index %d peak %.2f clip %.3f valid %d",
           m_deStage, i, peakDb, clip, valid ? 1 : 0);

    if (valid && peakDb > m_deBestFit) {
        m_deBestFit = peakDb;
        m_deStageBest.store(i);
        m_deBestIndex = i;
        if (m_deStage == 0) {
            m_deBest[2] = i;
            m_deBestLna.store(i);
        } else if (m_deStage == 1) {
            m_deBest[1] = i;
        } else {
            m_deBest[0] = i;
        }
    }

    m_deProgress.store(i - m_deStageStart + 1);
    m_deIdx = i + 1;

    if (m_deIdx > m_deStageEnd) {
        deFinalize();
        return;
    }

    deApplyStageCandidate(m_deIdx);
    m_deClock.restart();
}

void RTLSDRThread::deFinalize()
{
    const int rangeStart = m_deStage == 0 ? 0
                         : (m_deStage == 1 ? kDeMixTrim : kDeVgaTrim);
    float best = -1000.0f;
    for (int i = rangeStart; i <= m_deStageEnd; i++) {
        if (m_deValid[i] && m_deScore[i] > best) {
            best = m_deScore[i];
        }
    }

    int pick = rangeStart;
    if (best > -1000.0f) {
        // If adjacent steps give the same measured level, prefer the lower gain: more headroom
        // and no dithering between them from one run to the next.
        for (int i = rangeStart; i <= m_deStageEnd; i++) {
            if (m_deValid[i] && m_deScore[i] >= best - kDeTieDb) {
                pick = i;
                break;
            }
        }
        m_deBestFit = m_deScore[pick];
    } else {
        m_deBestFit = m_deScore[rangeStart];
    }

    if (m_deStage == 0) {
        m_deBest[2] = pick;
        m_deBest[0] = m_deVgaBase;
        m_deBest[1] = kDeMixTrim;
        m_deBestLna.store(pick);
        m_deBestIndex = pick;
    } else if (m_deStage == 1) {
        m_deBest[1] = pick;
        m_deBestIndex = pick;
    } else {
        m_deBest[0] = pick;
        m_deBestIndex = pick;
    }
    m_deStageBest.store(pick);
    m_deProgress.store(m_deStageEnd - m_deStageStart + 1);
    qDebug("RTLSDRThread::deFinalize stage %d pick %d peak %.2f best (%d,%d,%d)",
           m_deStage, pick, (double) m_deBestFit,
           m_deBest[0], m_deBest[1], m_deBest[2]);

    if (m_deStage == 0 && m_deBestFit < kDeContinueLevelDb) {
        // If even the highest LNA step gave no measurable change, the whole sweep sat at the
        // ADC floor (ADS-B with the tracking filter in path at 1090 MHz): start from max LNA.
        float lo = 1000.0f, hi = -1000.0f;
        for (int i = 0; i < kDeSteps; i++) {
            if (m_deValid[i]) {
                if (m_deScore[i] < lo) lo = m_deScore[i];
                if (m_deScore[i] > hi) hi = m_deScore[i];
            }
        }
        if ((hi - lo) < 1.0f && m_deBest[2] != (kDeSteps - 1)) {
            m_deBest[2] = kDeSteps - 1;
            m_deBestLna.store(m_deBest[2]);
        }
        deBeginStage(1);
        return;
    }
    if (m_deStage == 1 && m_deBestFit < kDeContinueLevelDb) {
        deBeginStage(2);
        return;
    }

    deStop(true);
}

void RTLSDRThread::deStop(bool restore)
{
    m_deTimer.stop();
    m_deMeasuring = false;
    const bool wasRunning = m_deRunning.exchange(false);
    m_deStopRequested.store(false);

    auto restoreOriginalRegisters = [this]() -> bool {
        if (!m_deOrigValid) {
            return false;
        }
        const R82xxRegValue writes[3] = {
            { 0x05, m_deOrig05 },
            { 0x07, m_deOrig07 },
            { 0x0c, m_deOrig0c }
        };
        if (!r82xxApplyRegs(m_dev, writes, 3)) {
            qWarning("RTLSDRThread::deStop: restoring original gain registers failed");
            return false;
        }
        return true;
    };

    if (restore) {
        if (m_deBestIndex >= 0) {
            if (!deApplyCandidate(m_deBest)) {
                qWarning("RTLSDRThread::deStop: applying sweep result failed");
            }
            m_deResVga.store(m_deBest[0]);
            m_deResMix.store(m_deBest[1]);
            m_deResLna.store(m_deBest[2]);
        } else if (m_deOrigValid) {
            // Stopped before any step was measured: put the original registers back.
            restoreOriginalRegisters();
            m_deResVga.store(m_deOrig0c & 0x0f);
            m_deResMix.store(m_deOrig07 & 0x0f);
            m_deResLna.store(m_deOrig05 & 0x0f);
        } else {
            if (!deApplyCandidate(m_deBest)) {
                qWarning("RTLSDRThread::deStop: applying sweep result failed");
            }
            m_deResVga.store(m_deBest[0]);
            m_deResMix.store(m_deBest[1]);
            m_deResLna.store(m_deBest[2]);
        }

        // Software AGC was enabled when A was pressed: restore the loop and its VGA pin mode
        // now that the manual result is applied.
        if (m_deRestoreSwAgc && m_settings.m_swAgc && !m_swAgcActive.load()) {
            if (!swAgcStart()) {
                qWarning("RTLSDRThread::deStop: restoring Software AGC failed");
            }
        }
        readChipRegisters();
        if (wasRunning || m_deProgress.load() > 0) {
            m_deRan.store(true);
        }
    } else {
        if (m_deOrigValid) {
            restoreOriginalRegisters();
        }
        if (m_deRestoreSwAgc && m_settings.m_swAgc && !m_swAgcActive.load()) {
            if (!swAgcStart()) {
                qWarning("RTLSDRThread::deStop: restoring Software AGC failed");
            }
        }
        readChipRegisters();
    }
}

void RTLSDRThread::updateFreqError()
{
    const R82xxRawApi &api = r82xxRawApi();
    double errorHz = 0.0;

    if (api.centerFreqError && m_dev && !m_stopping.load() && api.centerFreqError(m_dev, &errorHz) == 0) {
        m_freqErrorTenthsHz.store((int) std::lround(errorHz * 10.0));
    } else {
        m_freqErrorTenthsHz.store(kFreqErrorInvalid);
    }

    int32_t word = 0;
    uint32_t rtlXtal = 0;
    if (api.ifFreqReg && m_dev && !m_stopping.load() && api.ifFreqReg(m_dev, &word) == 0
            && rtlsdr_get_xtal_freq(m_dev, &rtlXtal, NULL) == 0 && rtlXtal > 0) {
        m_ifFreqRegWord.store((int) word);
        m_rtlXtalHz.store((int) rtlXtal);
    } else {
        m_ifFreqRegWord.store(kIfFreqRegInvalid);
        m_rtlXtalHz.store(0);
    }
}

void RTLSDRThread::readChipRegisters()
{
    uint8_t block[16];

    // Read mode streams from register 0; 16 bytes is what the RTL2832 bridge will carry
    // (24 fails with a USB error), which covers every field this panel exposes.
    if (!r82xxReadBlock(m_dev, block)) {
        return;
    }

    m_reg00.store(block[0x00]);
    m_reg01.store(block[0x01]);
    m_reg02.store(block[0x02]);
    m_reg03.store(block[0x03]);
    m_reg04.store(block[0x04]);
    m_reg05.store(block[0x05]);
    m_reg06.store(block[0x06]);
    m_reg07.store(block[0x07]);
    m_reg08.store(block[0x08]);
    m_reg09.store(block[0x09]);
    m_reg0a.store(block[0x0a]);
    m_reg0b.store(block[0x0b]);
    m_reg0c.store(block[0x0c]);
    m_reg0d.store(block[0x0d]);
    m_reg0e.store(block[0x0e]);
    m_reg0f.store(block[0x0f]);

    // R03 (RF_INDICATOR) carries the step indices the internal hardware AGC has selected:
    // R3[3:0] = LNA index, R3[7:4] = mixer index. Decode them through librtlsdr's
    // rtlsdr_r82xx_decode_gain() (measured step tables -> tenths of dB) so the panel shows the
    // real AGC gain. Only meaningful while the internal AGC clock is on and a stage is in auto.
    R82xxDecodeGainFn decodeGain = r82xxRawApi().decodeGain;
    R82xxAgcGain agcGain;
    if (decodeGain && decodeGain(block[0x03], &agcGain) == 0) {
        m_agcR3LnaIndex.store(agcGain.lna_index);
        m_agcR3MixIndex.store(agcGain.mixer_index);
        m_agcR3LnaDbTenths.store(agcGain.lna_gain_tenths_db);
        m_agcR3MixDbTenths.store(agcGain.mixer_gain_tenths_db);
    } else {
        m_agcR3LnaIndex.store(-1);
        m_agcR3MixIndex.store(-1);
        m_agcR3LnaDbTenths.store(-99999);
        m_agcR3MixDbTenths.store(-99999);
    }

    // R26 (0x1A) holds RF mux/bypass bits 7:6, AGC clock bits 5:4, PLL autotune bits 3:2 and
    // RFFILT band bits 1:0, but R820T read mode always streams from register 0 and the
    // RTL2832 bridge limits that block to 16 bytes (R0..R0F), so R16/R25/R26 are write-only
    // here.

    // Decode the actual R820T IF filter bandwidth from page 0 registers 0x0A and 0x0B,
    // exactly as r82xx_set_bandwidth() programs them. The RF bandwidth control is only the
    // request; the chip quantises it to these low-pass steps plus high-pass corners.
    // In direct sampling the R820T tuner/filter is bypassed, so the readback shows "--";
    // m_rfBandwidth is still kept and is reprogrammed when DS is switched off.
    static const int lowPassBw[] = {
        1700000, 1600000, 1550000, 1450000, 1200000,
        900000, 700000, 550000, 450000, 350000
    };
    const int r0a = block[0x0a];
    const int r0b = block[0x0b];
    int bw = -1;
    if ((r0a & 0x10) != 0) {
        // Wide modes (R0A bit 4 set): exact R0B values written by the driver
        if (r0b == 0x0b) bw = 8000000;
        else if (r0b == 0x2a) bw = 7000000;
        else if (r0b == 0x6b) bw = 6000000;
    } else if ((r0b & 0x80) != 0) {
        const int idx = 15 - (r0b & 0x0f);
        if (idx >= 0 && idx < 10) {
            bw = lowPassBw[idx];
            if ((r0b & 0x40) == 0) bw += 350000; // FILT_HP_BW1 in circuit
            if ((r0b & 0x20) == 0) bw += 380000; // FILT_HP_BW2 in circuit
        }
    }
    m_ifBandwidthHz.store(bw);
}

// RTL2832U AGC fields and state: all readable, so the panel can show the chip's real values.
// The AAGC value registers are 14-bit signed across {LSB, MSB} pairs (datasheet 8.1.5).
void RTLSDRThread::readRtl2832AgcRegisters()
{
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        if (controlFaulted()) {
            return;
        }
        const Rtl2832AgcField &sp = kRtl2832AgcFields[f];
        uint8_t b = 0;
        if (rtl2832ReadReg(m_dev, sp.page, sp.reg, &b)) {
            int raw = (b >> sp.shift) & ((1 << sp.width) - 1);
            if (sp.isSigned && (raw & (1 << (sp.width - 1)))) {
                raw -= (1 << sp.width);
            }
            m_rtlAgcVal[f].store(raw);
        }
    }
    if (controlFaulted()) {
        return;
    }

    // Track the actual IF_AGC_MAN value written in the chip from the field readback.
    {
        int hiIdx = -1, loIdx = -1;
        for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
            const QString key = QString::fromLatin1(kRtl2832AgcFields[f].key);
            if (key == QLatin1String("if_agc_man_hi")) hiIdx = f;
            else if (key == QLatin1String("if_agc_man_lo")) loIdx = f;
        }
        if (hiIdx >= 0 && loIdx >= 0) {
            const int hi = m_rtlAgcVal[hiIdx].load();
            const int lo = m_rtlAgcVal[loIdx].load();
            if (hi >= 0 && lo >= 0) {
                int raw = ((hi & 0x3f) << 8) | (lo & 0xff);
                if (raw & 0x2000) raw -= 0x4000;
                m_pinWordActual.store(raw);
            }
        }
    }

    uint8_t b = 0;
    if (rtl2832ReadReg(m_dev, 3, 0x50, &b)) {
        m_aagcLock.store(b & 0x01);
    }
    if (rtl2832ReadReg(m_dev, 3, 0x05, &b)) {
        m_dagcVal.store(b);
    }

    // if_agc_val / rf_agc_val: MSB-first on real silicon, despite the datasheet's {LSB, MSB}
    // column header (bench derivation: MimoCAD/sdr-rtl findings 4b: 0x59 is the MSB, 0x5A the LSB).
    // Signed 14-bit two's-complement value (as the datasheet's s(14,13f)); more positive means
    // the AGC pin is driving the tuner towards more gain. Between stations it rises, on a
    // station it falls.
    uint8_t msb = 0, lsb = 0;
    if (rtl2832ReadReg(m_dev, 3, 0x59, &msb) && rtl2832ReadReg(m_dev, 3, 0x5A, &lsb)) {
        int v = (((int) msb << 8) | lsb) & 0x3fff;
        if (v & 0x2000) v -= 0x4000;
        // In Software AGC manual mode the report must stay the manual value the loop drove,
        // not the unrelated AAGC status register (which differs from the manual value).
        if (!m_swAgcActive.load()) {
            m_agcIfVal.store(v);
        }
    }
    if (rtl2832ReadReg(m_dev, 3, 0x5B, &msb) && rtl2832ReadReg(m_dev, 3, 0x5C, &lsb)) {
        int v = (((int) msb << 8) | lsb) & 0x3fff;
        if (v & 0x2000) v -= 0x4000;
        m_agcRfVal.store(v);
    }

    // raw demod bytes for the exploration levers and reporting
    uint8_t r = 0;
    if (rtl2832ReadReg(m_dev, 0, 0x08, &r)) { m_p0_08.store(r); }
    if (rtl2832ReadReg(m_dev, 0, 0x19, &r)) { m_p0_19.store(r); }
    if (rtl2832ReadReg(m_dev, 1, 0xB1, &r)) { m_p1_b1.store(r); }
    if (rtl2832ReadReg(m_dev, 1, 0x0C, &r)) { m_p1_0c.store(r); }
    if (rtl2832ReadReg(m_dev, 1, 0x0E, &r)) { m_p1_0e.store(r); }
}

// RTL2832U page 1 registers 0x1C..0x2F: first 8 taps signed 8-bit, then four pairs of signed
// 12-bit taps packed into 3 bytes each (big-endian nibbles), all mirrored by the hardware.
bool RTLSDRThread::writeFirTaps(const int *taps)
{
    uint8_t buf[20];

    for (int i = 0; i < 8; i++) {
        if (taps[i] < -128 || taps[i] > 127) {
            return false;
        }
        buf[i] = (uint8_t) (taps[i] & 0xff);
    }
    for (int i = 0; i < 8; i += 2) {
        const int v0 = taps[8 + i];
        const int v1 = taps[8 + i + 1];
        if (v0 < -2048 || v0 > 2047 || v1 < -2048 || v1 > 2047) {
            return false;
        }
        const int off = 8 + (i * 3) / 2;
        buf[off]     = (uint8_t) ((v0 >> 4) & 0xff);
        buf[off + 1] = (uint8_t) (((v0 << 4) & 0xf0) | ((v1 >> 8) & 0x0f));
        buf[off + 2] = (uint8_t) (v1 & 0xff);
    }

    uint8_t old[20];
    for (int i = 0; i < 20; i++) {
        if (!rtl2832ReadReg(m_dev, 1, 0x1c + i, &old[i])) {
            qWarning("RTLSDRThread::writeFirTaps: could not read existing FIR taps");
            return false;
        }
    }

    bool wrote = true;
    int written = 0;
    for (int i = 0; i < 20; i++) {
        if (!rtl2832WriteReg(m_dev, 1, 0x1c + i, buf[i])) {
            wrote = false;
            break;
        }
        written = i + 1;
    }

    bool verified = wrote;
    if (verified) {
        for (int i = 0; i < 20; i++) {
            uint8_t got = 0;
            if (!rtl2832ReadReg(m_dev, 1, 0x1c + i, &got) || got != buf[i]) {
                verified = false;
                break;
            }
        }
    }
    if (verified) {
        return true;
    }

    // Only roll back the taps that were actually written, and stop at the first transfer
    // failure: a stalled link must not be hammered with another 20+ writes.
    bool rollbackOk = true;
    if (wrote) {
        written = 20;
    }
    for (int i = 0; i < written; i++) {
        if (controlFaulted() || !rtl2832WriteReg(m_dev, 1, 0x1c + i, old[i])) {
            rollbackOk = false;
            break;
        }
    }
    if (rollbackOk && !controlFaulted()) {
        for (int i = 0; i < written; i++) {
            uint8_t got = 0;
            if (!rtl2832ReadReg(m_dev, 1, 0x1c + i, &got) || got != old[i]) {
                rollbackOk = false;
                break;
            }
        }
    } else {
        rollbackOk = false;
    }
    qWarning("RTLSDRThread::writeFirTaps: FIR write/readback failed; rollback %s",
             rollbackOk ? "verified" : "FAILED");
    return false;
}

bool RTLSDRThread::firTaps(int taps[16]) const
{
    bool ok = true;
    for (int i = 0; i < RtlSdrFir::kTapCount; i++) {
        const int v = m_firTaps[i].load();
        if (v == RtlSdrFir::kInvalidTap) ok = false;
        taps[i] = v;
    }
    return ok;
}

void RTLSDRThread::readFirTaps()
{
    uint8_t buf[20];
    int taps[RtlSdrFir::kTapCount];

    for (int i = 0; i < 20; i++) {
        if (!rtl2832ReadReg(m_dev, 1, 0x1c + i, &buf[i])) {
            m_firSumHalf.store(-1);
            for (int t = 0; t < RtlSdrFir::kTapCount; t++) {
                m_firTaps[t].store(RtlSdrFir::kInvalidTap);
            }
            return;
        }
    }

    int sum = 0;
    for (int i = 0; i < 8; i++) {
        int v = buf[i];
        if (v >= 128) v -= 256;
        taps[i] = v;
        sum += v;
    }
    for (int i = 0; i < 8; i += 2) {
        const int off = 8 + (i * 3) / 2;
        int v0 = ((((int) buf[off] << 4) | (buf[off + 1] >> 4)) & 0xfff);
        int v1 = ((((int) buf[off + 1] & 0x0f) << 8) | buf[off + 2]) & 0xfff;
        if (v0 >= 2048) v0 -= 4096;
        if (v1 >= 2048) v1 -= 4096;
        taps[8 + i] = v0;
        taps[8 + i + 1] = v1;
        sum += v0 + v1;
    }
    for (int t = 0; t < RtlSdrFir::kTapCount; t++) {
        m_firTaps[t].store(taps[t]);
    }
    m_firSumHalf.store(sum);
}

// ---- SAGC (software AGC) ---------------------------------------------------------------
// The RTL2832U's own analog AGC loop rails in SDR mode (measured), but its IF_AGC pin can be
// driven directly: IF_AGC_MAN (page 1 0x0C bit 6) + the 14-bit manual value (page 1 0x0C[5:0]
// = bits 13:8, page 1 0x0D = bits 7:0). With the R820T's VGA on the VAGC pin (R0C[4]=1) that
// pin is the tuner's IF VGA gain control. This loop measures the device's own samples (the
// same block level/clip the report exposes) and sets that value.

bool RTLSDRThread::swAgcApplyValue(int val)
{
    const int safe = r82xxClampIfAgcRaw(val);
    uint8_t hi = 0, lo = 0;
    if (!rtl2832SetIfAgcWord(m_dev, safe, true, &hi, &lo)) {
        return false;
    }

    m_p1_0c.store((int) hi);
    m_pinWordActual.store(safe);
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        const QString key = QString::fromLatin1(kRtl2832AgcFields[f].key);
        if (key == QLatin1String("if_agc_man")) {
            m_rtlAgcVal[f].store(1);
        } else if (key == QLatin1String("if_agc_man_hi")) {
            m_rtlAgcVal[f].store((int) (hi & 0x3f));
        } else if (key == QLatin1String("if_agc_man_lo")) {
            m_rtlAgcVal[f].store((int) lo);
        }
    }
    return true;
}

bool RTLSDRThread::swAgcApplyValueFast(int val)
{
    const int safe = r82xxClampIfAgcRaw(val);
    const int curHi = m_p1_0c.load();
    const int curWord = m_pinWordActual.load();
    uint8_t hi = 0;
    int word = curWord;
    if (!rtl2832SetIfAgcWordLive(m_dev, safe, (uint8_t) curHi, curWord, &hi, &word)) {
        return false;
    }

    m_p1_0c.store((int) hi);
    m_pinWordActual.store(word);
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        const QString key = QString::fromLatin1(kRtl2832AgcFields[f].key);
        if (key == QLatin1String("if_agc_man")) {
            m_rtlAgcVal[f].store(1);
        } else if (key == QLatin1String("if_agc_man_hi")) {
            m_rtlAgcVal[f].store((int) (hi & 0x3f));
        } else if (key == QLatin1String("if_agc_man_lo")) {
            m_rtlAgcVal[f].store(word & 0xff);
        }
    }
    return true;
}

bool RTLSDRThread::swAgcApplyStages(int lna, int mix, int val, bool live)
{
    if (m_directSamplingActive.load()) {
        return false;
    }
    // The SAGC loop drives the VGA word on almost every step; reading the whole R82xx block
    // and rewriting LNA/MIX on each step multiplied USB control transfers and made the I2C
    // bridge fail under load. Only touch the front-end registers when their indices actually
    // changed (or when starting/validating with live=false).
    const bool stagesChanged = !live
            || (lna != m_swAgcLnaApplied.load())
            || (mix != m_swAgcMixApplied.load());
    if (stagesChanged) {
        uint8_t block[16];
        if (!r82xxReadBlock(m_dev, block)) {
            return false;
        }
        // LNA/MIX manual mode is R05[4]=1 / R07[4]=0. If a hardware AGC is switched on for a
        // stage, leave that stage's index alone and let the hardware AGC loop own it; SAGC only
        // sets the stages that are in manual mode.
        R82xxRegValue writes[2];
        int count = 0;
        uint8_t r05 = block[0x05];
        if ((r05 & 0x10) != 0) {
            r05 = (uint8_t) ((r05 & ~0x0f) | (lna & 0x0f));
            if (r05 != block[0x05]) writes[count++] = { 0x05, r05 };
        }
        uint8_t r07 = block[0x07];
        if ((r07 & 0x10) == 0) {
            r07 = (uint8_t) ((r07 & ~0x0f) | (mix & 0x0f));
            if (r07 != block[0x07]) writes[count++] = { 0x07, r07 };
        }
        if (count > 0) {
            if (!r82xxApplyRegs(m_dev, writes, count)) {
                return false;
            }
            if ((block[0x05] & 0x10) != 0) m_reg05.store((int) r05);
            if ((block[0x07] & 0x10) == 0) m_reg07.store((int) r07);
        }
    }
    return live ? swAgcApplyValueFast(val) : swAgcApplyValue(val);
}

void RTLSDRThread::requestSwAgcGainOverride(float gainDb)
{
    m_swAgcGainOverrideDb.store(qBound(0.0f, gainDb, kRtlSdrAgcMaxDb));
    m_swAgcGainOverridePending.store(true);
}

bool RTLSDRThread::swAgcStart()
{
    if (!rawRegisterAccessForDevice(m_dev) || controlFaulted() || m_stopping.load()
            || m_directSamplingActive.load()) {
        return false;
    }
    if (m_swAgcActive.load()) {
        return true;
    }

    int lnaCur = qBound(0, m_reg05.load() >= 0 ? (m_reg05.load() & 0x0f) : (m_settings.m_lnaGain & 0x0f), 15);
    int mixCur = qBound(0, m_reg07.load() >= 0 ? (m_reg07.load() & 0x0f) : (m_settings.m_mixGain & 0x0f), 15);
    bool lnaAutoMode = false;
    bool mixAutoMode = false;
    int r3LnaIdx = -1;
    int r3MixIdx = -1;
    // Read the chip's live indices rather than relying on caches that may predate the stage
    // writes earlier in the same applySettings() (initial device start with SAGC already on).
    {
        uint8_t block[16];
        if (r82xxReadBlock(m_dev, block)) {
            lnaCur = qBound(0, block[0x05] & 0x0f, 15);
            mixCur = qBound(0, block[0x07] & 0x0f, 15);
            lnaAutoMode = (block[0x05] & 0x10) == 0;
            mixAutoMode = (block[0x07] & 0x10) != 0;
            r3LnaIdx = block[0x03] & 0x0f;
            r3MixIdx = (block[0x03] >> 4) & 0x0f;
        }
    }
    int wordCur = m_pinWordActual.load();
    if (wordCur < kR82xxIfAgcRawMin || wordCur > kR82xxIfAgcRawMax) {
        wordCur = r82xxClampIfAgcRaw(m_swAgcValue.load());
    }
    // Start exactly at the current hardware stages so enabling SAGC (any profile) does not
    // jump the gain. For a stage in hardware Auto the low nibble of R05/R07 is the stale
    // manual field, not the gain the chip is using: take the live R03 index instead so the
    // SAGC intended-gain seed is truthful.
    int startLna = lnaCur;
    int startMix = mixCur;
    if (lnaAutoMode && r3LnaIdx >= 0) startLna = qBound(0, r3LnaIdx, kRtlSdrGainMaxLnaIndex);
    if (mixAutoMode && r3MixIdx >= 0) startMix = qBound(0, r3MixIdx, 15);
    int startWord = wordCur;

    // On reopen/reload resume from the saved floating overall gain, not from the raw
    // VAGC word. The loop then continues to track/refine from there. Do not resume a saved
    // total when a hardware AGC owns LNA/MIX: the saved total assumed SAGC controlled them and
    // would seed the intended-gain output with a phantom value; start from the live R03 stages.
    if (m_swAgcStartGainDb >= 0.0f && !lnaAutoMode && !mixAutoMode) {
        const int gainDist = rtlSdrEffectiveGainDist(m_gainDistribution.load(),
            swAgcProfileIsClipGuard(m_swAgcProfile.load())
                || m_customSwAgcMode.load() == RtlSdrSwAgcCustomProfile::SENSOR_ADSB);
        const RtlSdrGainStep step = rtlSdrGainStepForDb(
            qBound(0.0f, m_swAgcStartGainDb, kRtlSdrAgcMaxDb), gainDist);
        startLna = step.lna;
        startMix = step.mix;
        startWord = r82xxClampIfAgcRaw(step.vgaWord);
    }
    m_swAgcStartGainDb = -1.0f;

    // Apply the starting stages (unless a hardware AGC owns LNA or MIX), then connect the
    // R820T VAGC pin (R0C[4]=1).
    if (!swAgcApplyStages(startLna, startMix, startWord)) {
        qWarning("RTLSDRThread::swAgcStart: could not write starting gain stages");
        return false;
    }
    if (!r82xxWriteField(m_dev, 0x0c, 0x10, 0x10)) {
        qWarning("RTLSDRThread::swAgcStart: could not enable R820T VAGC pin mode");
        return false;
    }

    m_swAgcGainDb.store(rtlsdrLnaGainDb(startLna) + rtlsdrMixGainDb(startMix)
                        + r82xxIfAgcRawToGainDb(startWord));
    m_swAgcLnaTarget.store(startLna);
    m_swAgcMixTarget.store(startMix);
    m_swAgcLnaApplied.store(startLna);
    m_swAgcMixApplied.store(startMix);
    m_swAgcValue.store(startWord);
    m_swAgcApplied.store(startWord);
    m_swAgcRmsSmooth = -120.0f;
    m_swAgcBlocks = 0;
    m_swAgcStepPeakDb = -120.0f;
    m_swAgcStepClipped = 0;
    m_swAgcStepSamples = 0;
    m_adsbClipGuard.reset();
    m_adsbRssiResetRequested.store(true);
    m_swAgcDriven.store(startWord);
    m_agcIfVal.store(startWord);
    m_rawControlErrors.store(0);
    m_swAgcActive.store(true);
    readChipRegisters();
    m_chipReadbackTimer.start(100);
    return true;
}

void RTLSDRThread::swAgcStop(bool /*vgaMode*/)
{
    m_swAgcActive.store(false);
    m_adsbRssiResetRequested.store(true);
    m_centerTimer.stop();
    m_swAgcDriven.store(-99999);
    // Do not release the VGA pin or IF_AGC_MAN: when Software AGC is switched off, the
    // manual VGA slider word still drives the 14-bit input. applySettings restores that word.
    if (!m_directSamplingActive.load()) {
        readChipRegisters();
    }
}

void RTLSDRThread::swAgcStep(float rmsDb, float clipPct, float peakDb)
{
    // Direct sampling bypasses the R820T tuner: freeze the loop and its gain output instead
    // of issuing raw register writes that cannot take effect and trip the control-fault guard.
    if (m_directSamplingActive.load()) {
        return;
    }
    if (QDateTime::currentMSecsSinceEpoch() < m_swAgcDsSettleUntilMs.load()) {
        if (m_swAgcDsResetGuard.exchange(false)) {
            m_adsbClipGuard.reset();
            m_swAgcRmsSmooth = -120.0f;
            m_swAgcStepPeakDb = -120.0f;
            m_swAgcStepClipped = 0;
            m_swAgcStepSamples = 0;
        }
        return;
    }
    const RtlSdrSwAgcCustomProfile custom = customSwAgcProfile();
    const float target = (float) custom.rmsTargetDb; // per-profile RMS target in dBFS
    const SwAgcProfile prof{
        (float) custom.rmsTauMs,
        (float) custom.attackTauMs,
        (float) custom.releaseTauMs,
        (float) custom.deadbandDb,
        (float) custom.maxStepDb,
        (float) custom.clipBackoffDb };
    const bool clipGuardLoop = custom.mode == RtlSdrSwAgcCustomProfile::SENSOR_PEAK;
    const bool adsbRssiLoop = custom.mode == RtlSdrSwAgcCustomProfile::SENSOR_ADSB;

    // Stage-ordered SAGC allocation for best noise figure: the same ladder used by the
    // manual Gain slider fills LNA first, then MIX, then VGA. At normal operating gain
    // (above LNA+MIX full scale, 49.6 dB reference) LNA and MIX stay at maximum, so small
    // AGC moves and ADS-B clip backoffs act entirely in the continuous VGA pin word and do
    // not cross a discrete LNA/MIX boundary. At lower gain the stages step in LNA-then-MIX
    // order with VGA supplying the fine remainder.
    auto totalDbAtPct = [](float p) -> float {
        return rtlSdrAgcLadderGainDb(p);
    };

    const float currentGainDb = qBound(0.0f, m_swAgcGainDb.load(), kRtlSdrAgcMaxDb);
    const float pct = currentGainDb / kRtlSdrAgcStepDb;
    const float slopeDbPerPct = kRtlSdrAgcStepDb;

    RtlSdrClipGuardParams guardParams;
    guardParams.holdoffSteps = custom.holdoffSteps;
    guardParams.peakDecayPerStepDb = (float) custom.peakDecayPerStepDb;
    guardParams.peakGuardDb = (float) custom.peakGuardDb;
    guardParams.targetPeakDb = (float) custom.targetPeakDb;
    guardParams.maxRiseStepDb = (float) custom.maxRiseStepDb;
    guardParams.riseGain = (float) custom.riseGain;

    float newGainDb = currentGainDb;
    if (m_swAgcGainOverridePending.exchange(false)) {
        // Main Gain slider override / controlled reseed: jump to the requested SAGC gain and
        // arm a full settle holdoff for the new hardware word. Without it the stale samples
        // from before the write are still clipped/peaked and the guard over-compensates,
        // kicking the gain far below the slider value. Hardware AGC stages stay under their
        // own control because swAgcApplyStages() below only writes manual stages.
        newGainDb = qBound(0.0f, m_swAgcGainOverrideDb.load(), kRtlSdrAgcMaxDb);
        if (clipGuardLoop) {
            const float commandedDropDb = std::max(0.0f, currentGainDb - newGainDb);
            m_adsbClipGuard.holdOff(guardParams.holdoffSteps, commandedDropDb);
        }
    } else if (clipGuardLoop) {
        const float newPct = m_adsbClipGuard.apply(pct, slopeDbPerPct, clipPct, peakDb,
                                                   prof.clipBackoffDb,
                                                   [&](float p) { return totalDbAtPct(p); },
                                                   guardParams);
        newGainDb = qBound(0.0f, newPct * kRtlSdrAgcStepDb, kRtlSdrAgcMaxDb);
    } else if (adsbRssiLoop) {
        // ADS-B RSSI profile: the device-local ADS-B pulse RSSI estimator is the loop
        // sensor, with raw sample clipping as the overload backstop and the same post-cut
        // holdoff timing as the tuned ADS-B peak profile.
        const float clipThresholdPct = (float) custom.clipThresholdPct;
        const quint64 matches = m_adsbDeviceRssiMatches.load();
        const bool freshMatches = matches != m_swAgcAdsbLastMatches;
        if (freshMatches) {
            m_swAgcAdsbLastMatches = matches;
            m_swAgcAdsbStaleSteps = 0;
        } else if (m_swAgcAdsbStaleSteps < 1000000) {
            ++m_swAgcAdsbStaleSteps;
        }

        if (m_swAgcAdsbHoldoffSteps > 0) {
            --m_swAgcAdsbHoldoffSteps;
        }
        if (m_swAgcAdsbPendingDropSteps > 0) {
            --m_swAgcAdsbPendingDropSteps;
            if (m_swAgcAdsbPendingDropSteps == 0) {
                m_swAgcAdsbPendingDropDb = 0.0f; // samples are now treated as fresh
            }
        } else {
            m_swAgcAdsbPendingDropDb = 0.0f;
        }

        const bool clipped = clipPct > clipThresholdPct;
        float deltaTotalDb = 0.0f;
        if (clipped) {
            // Actual ADC clipping: cut at least the profile clip backoff (more if the
            // complex peak overshot full scale), with stale-sample credit so one overload
            // is not subtracted twice.
            const float measuredPeakDb = std::max(peakDb, 0.0f);
            const float desiredDropDb = prof.clipBackoffDb + measuredPeakDb;
            const float decreaseDb = std::max(0.0f, desiredDropDb - m_swAgcAdsbPendingDropDb);
            if (decreaseDb > 0.0f) {
                deltaTotalDb = -decreaseDb;
                if (custom.holdoffSteps > 0) {
                    m_swAgcAdsbHoldoffSteps = custom.holdoffSteps;
                    m_swAgcAdsbPendingDropSteps = 10; // ~200 ms stale-sample window
                    m_swAgcAdsbPendingDropDb += decreaseDb;
                } else {
                    m_swAgcAdsbPendingDropSteps = 0;
                    m_swAgcAdsbPendingDropDb = 0.0f;
                }
            }
        } else if (m_swAgcAdsbHoldoffSteps > 0) {
            // Still settling after a cut: hold gain until the holdoff expires.
        } else if (freshMatches && m_adsbDeviceRssiValid.load()) {
            const float err = target - m_adsbDeviceRssiDb.load();
            if (std::fabs(err) > prof.deadbandDb) {
                const float tauMs = (err < 0.0f) ? prof.attackTauMs : prof.releaseTauMs;
                const float coeff = 1.0f - std::exp(-20.0f / std::max(1.0f, tauMs));
                deltaTotalDb = qBound(-prof.maxStepDb, coeff * err, prof.maxStepDb);
            }
        } else if (m_swAgcAdsbStaleSteps >= 25) {
            // No fresh preamble detections for ~0.5 s: creep upward slowly in search of
            // weak pulses, bounded by the tuned slow-creep rate. Clip backoff above still
            // cuts immediately if a strong signal clips.
            deltaTotalDb = (float) custom.maxRiseStepDb;
        }
        newGainDb = qBound(0.0f, currentGainDb + deltaTotalDb, kRtlSdrAgcMaxDb);
    } else {
        // Work directly in dB so the SAGC output is a float and has no integer-percentage
        // quantization or artificial percentage ceiling.
        const float clipThresholdPct = (float) custom.clipThresholdPct;
        float deltaTotalDb = 0.0f;
        if (clipPct > clipThresholdPct) {
            deltaTotalDb = -prof.clipBackoffDb;
        } else {
            const float err = target - m_swAgcRmsSmooth;
            if (std::fabs(err) > prof.deadbandDb) {
                const float tauMs = (err < 0.0f) ? prof.attackTauMs : prof.releaseTauMs;
                const float coeff = 1.0f - std::exp(-20.0f / std::max(1.0f, tauMs));
                deltaTotalDb = qBound(-prof.maxStepDb, coeff * err, prof.maxStepDb);
            }
        }
        newGainDb = qBound(0.0f, currentGainDb + deltaTotalDb, kRtlSdrAgcMaxDb);
    }

    const int gainDist = rtlSdrEffectiveGainDist(m_gainDistribution.load(), clipGuardLoop || adsbRssiLoop);
    int lna = 0;
    int mix = 0;
    int vgaWord = 0;
    float intendedTotalDb = newGainDb;

    // Stages in hardware Auto are owned by the chip AGC, not by SAGC (swAgcApplyStages skips
    // them). Their actual gain comes from the live R03 indices (kept fresh by the readback
    // timer); SAGC's intended total must include those real gains and allocate only the
    // remainder to the stages it actually controls. Without this the Output gain intent ignored
    // the hardware-owned LNA/MIX and was a phantom total unrelated to the stage readbacks.
    const int r05 = m_reg05.load();
    const int r07 = m_reg07.load();
    const int r03 = m_reg03.load();
    const bool lnaHwOwned = (r05 >= 0) && ((r05 & 0x10) == 0);
    const bool mixHwOwned = (r07 >= 0) && ((r07 & 0x10) != 0);

    if (!lnaHwOwned && !mixHwOwned) {
        const RtlSdrGainStep step = rtlSdrGainStepForDb(newGainDb, gainDist);
        lna = step.lna;
        mix = step.mix;
        vgaWord = r82xxClampIfAgcRaw(step.vgaWord);
        intendedTotalDb = rtlsdrLnaGainDb(lna) + rtlsdrMixGainDb(mix)
                        + r82xxIfAgcRawToGainDb(vgaWord);
    } else {
        const int hwLnaIdx = r03 >= 0 ? qBound(0, r03 & 0x0f, 15) : 0;
        const int hwMixIdx = r03 >= 0 ? qBound(0, (r03 >> 4) & 0x0f, 15) : 0;
        // Hardware-owned stages keep their live R03 indices; allocate only the gain
        // still owned by SAGC using the selected distribution plan instead of re-splitting
        // the remainder equally by percentage. That old branch made toggling one hardware AGC
        // checkbox massively rewrite the other manual stage even when the SAGC target had not
        // changed.
        const RtlSdrGainStep step = rtlSdrGainStepForDbLocked(
                newGainDb, gainDist, lnaHwOwned, hwLnaIdx, mixHwOwned, hwMixIdx);
        lna = lnaHwOwned ? hwLnaIdx : step.lna;
        mix = mixHwOwned ? hwMixIdx : step.mix;
        vgaWord = r82xxClampIfAgcRaw(step.vgaWord);
        intendedTotalDb = rtlsdrLnaGainDb(lna) + rtlsdrMixGainDb(mix)
                        + r82xxIfAgcRawToGainDb(vgaWord);
    }
    m_swAgcGainDb.store(intendedTotalDb);

    m_swAgcLnaTarget.store(lna);
    m_swAgcMixTarget.store(mix);
    m_swAgcValue.store(vgaWord);

    // This runs inside the librtlsdr callback (the libusb event thread); USB control transfers
    // issued from there do not land. Hand the write to the thread that owns this object, which
    // is where settings are applied and where transfers work. Coalesce pending writes so a
    // slow USB transfer cannot build up a queue of stale SAGC values. If the write fails,
    // applied values are left unchanged so the next step retries instead of losing it.
    const bool stageChanged = (lna != m_swAgcLnaApplied.load())
                           || (mix != m_swAgcMixApplied.load())
                           || (vgaWord != m_swAgcApplied.load());
    if (m_swAgcActive.load() && !m_stopping.load() && !controlFaulted() && stageChanged
            && !m_swAgcApplyPending.exchange(true)) {
        QMetaObject::invokeMethod(m_controlContext, [this]() {
            m_swAgcApplyPending.store(false);
            if (!m_swAgcActive.load() || m_stopping.load() || controlFaulted()
                    || m_directSamplingActive.load()) {
                return;
            }
            const int l = m_swAgcLnaTarget.load();
            const int m = m_swAgcMixTarget.load();
            const int w = r82xxClampIfAgcRaw(m_swAgcValue.load());
            if (l != m_swAgcLnaApplied.load() || m != m_swAgcMixApplied.load() || w != m_swAgcApplied.load()) {
                if (swAgcApplyStages(l, m, w, true)) {
                    m_rawControlErrors.store(0);
                    m_swAgcLnaApplied.store(l);
                    m_swAgcMixApplied.store(m);
                    m_swAgcApplied.store(w);
                    m_agcIfVal.store(w);
                    m_swAgcDriven.store(w);
                } else {
                    m_rawControlErrors.fetch_add(1);
                }
            }
        }, Qt::QueuedConnection);
    }
}

// ---- AGC gain probe --------------------------------------------------------------------
// Switch a hardware LNA/MIX AGC to manual, let SAGC settle, then switch it back on and let
// SAGC settle again. SAGC holds the output RMS target, so the VAGC word difference (corrected
// for the small RMS residual) is the gain difference between the hardware AGC choice and the
// manual index. Doing all-manual, LNA-AGC-only and MIX-AGC-only in turn yields each AGC gain.

void RTLSDRThread::requestAgcGainProbe()
{
    m_agcProbeRequested.store(true);
    QMetaObject::invokeMethod(m_controlContext, [this]() {
        if (m_stopping.load()) return;
        if (!m_agcProbeRequested.exchange(false)) {
            return;
        }
        if (m_agcProbeState.load() == 1) {
            return;
        }
        if (m_deRunning.load() || !rawRegisterAccessForDevice(m_dev)) {
            m_agcProbeState.store(3);
            return;
        }
        const bool useVgaProbe = m_swAgcActive.load();
        if (!useVgaProbe && m_settings.m_agc) {
            // DAGC holds the RMS setpoint digitally, which would hide the analog AGC change.
            m_agcProbeState.store(3);
            return;
        }
        uint8_t block[16];
        if (!r82xxReadBlock(m_dev, block)) {
            m_agcProbeState.store(3);
            return;
        }
        m_agcProbeOrig05 = block[0x05];
        m_agcProbeOrig07 = block[0x07];
        m_agcProbeOrig0c = block[0x0c];
        const bool lnaAgc = (m_agcProbeOrig05 & 0x10) == 0;
        const bool mixAgc = (m_agcProbeOrig07 & 0x10) != 0;
        if (!lnaAgc && !mixAgc) {
            m_agcProbeState.store(3);
            return;
        }
        m_agcProbeLnaDbTenths.store(-99999);
        m_agcProbeMixDbTenths.store(-99999);
        m_agcProbeUseVga = useVgaProbe;
        m_agcProbePhase = 0;
        m_agcProbeStableTicks = 0;
        m_agcProbeLastWord = 0;
        m_agcProbeLastRms = -120.0f;
        m_agcProbeWordSum = 0.0;
        m_agcProbeRmsSum = 0.0;
        m_agcProbeSampleCount = 0;
        m_agcProbeLastWindowSeq = m_windowSeq.load();
        m_agcProbeOrigPinWord = m_pinWordActual.load();
        {
            uint8_t h = 0, l = 0;
            if (rtl2832ReadReg(m_dev, 1, 0x0C, &h) && rtl2832ReadReg(m_dev, 1, 0x0D, &l)) {
                int raw = ((int) (h & 0x3f) << 8) | l;
                if (raw & 0x2000) raw -= 0x4000;
                m_agcProbeOrigIfAgcWord = raw;
                m_agcProbeOrigIfAgcEnabled = (h & 0x40) != 0;
            } else {
                m_agcProbeOrigIfAgcWord = m_agcProbeOrigPinWord;
                m_agcProbeOrigIfAgcEnabled = false;
            }
        }
        if (!agcProbeWriteModes(false, false)) { // baseline: both stages manual
            m_agcProbeState.store(3);
            return;
        }
        if (!useVgaProbe) {
            // SAGC-off probe: take over the VGA pin (R0C[4]=1) so the reference VGA word
            // can hold the ADC output at a fixed reference level during each AGC phase.
            if (!r82xxWriteField(m_dev, 0x0c, 0x10, 0x10)) {
                agcProbeRestoreVga();
                m_agcProbeState.store(3);
                return;
            }
            m_reg0c.store((m_agcProbeOrig0c & ~0x10) | 0x10);
            m_agcProbeAdjustClock.invalidate();
            m_agcProbeLastWindowSeq = m_windowSeq.load();
        }
        m_agcProbeState.store(1);
        m_agcProbeClock.restart();
        m_agcProbeTimer.start(120);
    }, Qt::QueuedConnection);
}

bool RTLSDRThread::agcProbeWriteModes(bool lnaAgc, bool mixAgc)
{
    uint8_t block[16];
    if (!r82xxReadBlock(m_dev, block)) {
        return false;
    }
    const uint8_t r05 = (uint8_t) ((block[0x05] & ~0x10) | (lnaAgc ? 0x00 : 0x10));
    const uint8_t r07 = (uint8_t) ((block[0x07] & ~0x10) | (mixAgc ? 0x10 : 0x00));
    R82xxRegValue writes[2];
    int count = 0;
    if (r05 != block[0x05]) writes[count++] = { 0x05, r05 };
    if (r07 != block[0x07]) writes[count++] = { 0x07, r07 };
    if (count > 0 && !r82xxApplyRegs(m_dev, writes, count)) {
        return false;
    }
    m_reg05.store((int) r05);
    m_reg07.store((int) r07);
    return true;
}

void RTLSDRThread::agcProbeRestoreVga()
{
    if (m_agcProbeUseVga) {
        return;
    }
    uint8_t block[16];
    if (r82xxReadBlock(m_dev, block)) {
        const uint8_t r0c = (uint8_t) ((block[0x0c] & ~0x10) | (m_agcProbeOrig0c & 0x10));
        if (r0c != block[0x0c]) {
            const R82xxRegValue wr = { 0x0c, r0c };
            r82xxApplyRegs(m_dev, &wr, 1);
        }
    }
    rtl2832SetIfAgcWord(m_dev, m_agcProbeOrigIfAgcWord, m_agcProbeOrigIfAgcEnabled);
    // Keep the cached RTL2832U field values in step with the restored register, otherwise
    // the VGA row keeps showing the last word the probe levelled to.
    const int enc = m_agcProbeOrigIfAgcWord & 0x3fff;
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        const QString key = QString::fromLatin1(kRtl2832AgcFields[f].key);
        if (key == QLatin1String("if_agc_man")) {
            m_rtlAgcVal[f].store(m_agcProbeOrigIfAgcEnabled ? 1 : 0);
        } else if (key == QLatin1String("if_agc_man_hi")) {
            m_rtlAgcVal[f].store((enc >> 8) & 0x3f);
        } else if (key == QLatin1String("if_agc_man_lo")) {
            m_rtlAgcVal[f].store(enc & 0xff);
        }
    }
    m_pinWordActual.store(m_agcProbeOrigIfAgcWord);
    m_reg0c.store(m_agcProbeOrig0c);
}

void RTLSDRThread::agcProbeFinish(bool ok)
{
    m_agcProbeTimer.stop();
    if (!ok) {
        qWarning("RTLSDRThread::agcProbeFinish: AGC gain probe failed or timed out");
    }
    const bool origLnaAgc = (m_agcProbeOrig05 & 0x10) == 0;
    const bool origMixAgc = (m_agcProbeOrig07 & 0x10) != 0;
    agcProbeWriteModes(origLnaAgc, origMixAgc);
    agcProbeRestoreVga();
    readChipRegisters();
    m_agcProbeState.store(ok ? 2 : 3);
}

// SAGC-off probe helper: move the VAGC pin word until the 500 ms window RMS settles on
// targetDb. Returns 1 when settled, 0 while still moving, -1 on failure/timeout. The same
// output RMS is used as the reference in every AGC phase, so ADC level dependence cancels.
int RTLSDRThread::agcProbeLevel(float targetDb, int *wordOut, float *rmsOut)
{
    const qint64 elapsed = m_agcProbeClock.elapsed();
    if (elapsed > 15000) {
        return -1;
    }
    // Only act on a fresh 500 ms window. Acting on the previous window made a phase finish
    // before the AGC change had appeared in the measurement, yielding the old manual value.
    const quint32 seq = m_windowSeq.load();
    if (seq == m_agcProbeLastWindowSeq) {
        return 0;
    }
    m_agcProbeLastWindowSeq = seq;
    const float winRms = m_windowRmsDbfs.load();
    const float clipPct = m_windowClipPercent.load();
    const int word = m_pinWordActual.load();
    if (winRms < -100.0f) {
        m_agcProbeStableTicks = 0;
        return 0;
    }
    const float err = targetDb - winRms;
    if (std::fabs(err) <= 0.15f && clipPct <= 0.10f) {
        m_agcProbeStableTicks++;
        if (m_agcProbeStableTicks >= 2) {
            if (wordOut) *wordOut = word;
            if (rmsOut) *rmsOut = winRms;
            return 1;
        }
        return 0;
    }
    m_agcProbeStableTicks = 0;
    const float curDb = r82xxIfAgcRawToGainDb(word);
    int newWord = r82xxGainDbToIfAgcRaw(curDb + err);
    newWord = r82xxClampIfAgcRaw(newWord);
    if (newWord == word) {
        if (std::fabs(err) > 0.30f) {
            // Rail reached before the target: not a usable linear reference.
            return -1;
        }
        return 0;
    }
    if (!swAgcApplyValue(newWord)) {
        return -1;
    }
    m_agcProbeAdjustClock.restart();
    return 0;
}

void RTLSDRThread::agcProbeTick()
{
    if (controlFaulted() || m_stopping.load()) {
        m_agcProbeTimer.stop();
        m_agcProbeState.store(3);
        return;
    }
    if (m_directSamplingActive.load()) {
        return;
    }
    if (m_agcProbeUseVga && !m_swAgcActive.load()) {
        agcProbeFinish(false);
        return;
    }
    const float target = (float) customSwAgcProfile().rmsTargetDb;
    float winRms = m_windowRmsDbfs.load();
    const int driven = m_swAgcDriven.load();
    int word = (driven >= kR82xxIfAgcRawMin) ? driven : m_swAgcValue.load();
    const qint64 elapsed = m_agcProbeClock.elapsed();

    if (m_agcProbeUseVga) {
        // SAGC on: average four fresh 500 ms windows. The loop dithers the word by tens of
        // counts on a noisy station, so a tight per-tick stability test never passed.
        const quint32 seq = m_windowSeq.load();
        if (seq == m_agcProbeLastWindowSeq) {
            return;
        }
        m_agcProbeLastWindowSeq = seq;
        if (elapsed < 1200 || winRms < -100.0f || std::fabs(winRms - target) > 0.80f) {
            m_agcProbeWordSum = 0.0;
            m_agcProbeRmsSum = 0.0;
            m_agcProbeSampleCount = 0;
            if (elapsed > 15000) agcProbeFinish(false);
            return;
        }
        m_agcProbeWordSum += (double) word;
        m_agcProbeRmsSum += (double) winRms;
        m_agcProbeSampleCount++;
        if (m_agcProbeSampleCount < 4) {
            return;
        }
        winRms = (float) (m_agcProbeRmsSum / (double) m_agcProbeSampleCount);
        word = (int) std::lround(m_agcProbeWordSum / (double) m_agcProbeSampleCount);
    } else {
        // SAGC off: hold a fixed reference output level with the reference VGA pin word.
        int levelWord = 0;
        float levelRms = 0.0f;
        const float levelTarget = (m_agcProbePhase == 0) ? -24.0f : m_agcProbeRefRmsDb;
        const int lr = agcProbeLevel(levelTarget, &levelWord, &levelRms);
        if (lr < 0) {
            agcProbeFinish(false);
            return;
        }
        if (lr == 0) {
            return;
        }
        uint8_t block[16];
        if (!r82xxReadBlock(m_dev, block)) {
            agcProbeFinish(false);
            return;
        }
        const int r05 = block[0x05];
        const int r07 = block[0x07];
        if (m_agcProbePhase == 0) {
            m_agcProbeRefLnaIdx = r05 & 0x0f;
            m_agcProbeRefMixIdx = r07 & 0x0f;
            m_agcProbeRefRmsDb = levelRms;
            m_agcProbeRefVgaDb = r82xxIfAgcRawToGainDb(levelWord);
            if (!agcProbeWriteModes(true, false)) { // LNA AGC on, MIX manual
                agcProbeFinish(false);
                return;
            }
            m_agcProbePhase = 1;
            m_agcProbeStableTicks = 0;
            m_agcProbeAdjustClock.invalidate();
            m_agcProbeLastWindowSeq = m_windowSeq.load();
            m_agcProbeClock.restart();
        } else if (m_agcProbePhase == 1) {
            const float lnaDb = rtlsdrLnaGainDb(m_agcProbeRefLnaIdx)
                              + m_agcProbeRefVgaDb - r82xxIfAgcRawToGainDb(levelWord);
            m_agcProbeLnaDbTenths.store((int) std::lround(lnaDb * 10.0f));
            if (!agcProbeWriteModes(false, true)) { // LNA manual, MIX AGC on
                agcProbeFinish(false);
                return;
            }
            m_agcProbePhase = 2;
            m_agcProbeStableTicks = 0;
            m_agcProbeAdjustClock.invalidate();
            m_agcProbeLastWindowSeq = m_windowSeq.load();
            m_agcProbeClock.restart();
        } else {
            const float mixDb = rtlsdrMixGainDb(m_agcProbeRefMixIdx)
                              + m_agcProbeRefVgaDb - r82xxIfAgcRawToGainDb(levelWord);
            m_agcProbeMixDbTenths.store((int) std::lround(mixDb * 10.0f));
            agcProbeFinish(true);
        }
        return;
    }

    uint8_t block[16];
    if (!r82xxReadBlock(m_dev, block)) {
        agcProbeFinish(false);
        return;
    }
    const int r05 = block[0x05];
    const int r07 = block[0x07];

    if (m_agcProbePhase == 0) {
        m_agcProbeRefDb = rtlsdrLnaGainDb(r05 & 0x0f)
                        + rtlsdrMixGainDb(r07 & 0x0f)
                        + r82xxIfAgcRawToGainDb(word);
        m_agcProbeRefRmsDb = winRms;
        if (!agcProbeWriteModes(true, false)) { // LNA AGC on, MIX manual
            agcProbeFinish(false);
            return;
        }
        m_agcProbePhase = 1;
        m_agcProbeStableTicks = 0;
        m_agcProbeLastWord = word;
        m_agcProbeWordSum = 0.0;
        m_agcProbeRmsSum = 0.0;
        m_agcProbeSampleCount = 0;
        m_agcProbeLastWindowSeq = m_windowSeq.load();
        m_agcProbeClock.restart();
    } else if (m_agcProbePhase == 1) {
        const float totalDb = m_agcProbeRefDb + (winRms - m_agcProbeRefRmsDb);
        const float lnaDb = totalDb - rtlsdrMixGainDb(r07 & 0x0f) - r82xxIfAgcRawToGainDb(word);
        m_agcProbeLnaDbTenths.store((int) std::lround(lnaDb * 10.0f));
        if (!agcProbeWriteModes(false, true)) { // LNA manual, MIX AGC on
            agcProbeFinish(false);
            return;
        }
        m_agcProbePhase = 2;
        m_agcProbeStableTicks = 0;
        m_agcProbeLastWord = word;
        m_agcProbeWordSum = 0.0;
        m_agcProbeRmsSum = 0.0;
        m_agcProbeSampleCount = 0;
        m_agcProbeLastWindowSeq = m_windowSeq.load();
        m_agcProbeClock.restart();
    } else {
        const float totalDb = m_agcProbeRefDb + (winRms - m_agcProbeRefRmsDb);
        const float mixDb = totalDb - rtlsdrLnaGainDb(r05 & 0x0f) - r82xxIfAgcRawToGainDb(word);
        m_agcProbeMixDbTenths.store((int) std::lround(mixDb * 10.0f));
        agcProbeFinish(true);
    }
}

// ---- AGC mode helpers -----------------------------------------------------------------
// "Software AGC 50% VGA" walks the shared R820T AGC-like gain ladder (rtlsdrgainmap.h) while
// the VGA pin loop runs, so the VGA settles at the middle of its 0..15 code range instead of
// sitting on a rail.
int RTLSDRThread::frontEndSliderPos() const
{
    const int lna = m_reg05.load() >= 0 ? (m_reg05.load() & 0x0f) : (m_settings.m_lnaGain & 0x0f);
    const int mix = m_reg07.load() >= 0 ? (m_reg07.load() & 0x0f) : (m_settings.m_mixGain & 0x0f);
    const int vgaWord = m_pinWordActual.load();
    return rtlSdrAgcLadderPosForStages(lna, mix, vgaWord);
}

bool RTLSDRThread::applyFrontEndSliderPos(int pos, bool dryRun, int *lnaOut, int *mixOut)
{
    pos = qBound(0, pos, kRtlSdrAgcLadderSize - 1);
    const int dist = rtlSdrEffectiveGainDist(m_gainDistribution.load(), false);
    const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos, dist);
    const int lna = step.lna;
    const int mix = step.mix;
    if (lnaOut) *lnaOut = lna;
    if (mixOut) *mixOut = mix;
    if (dryRun) return true;

    uint8_t block[16];
    if (!r82xxReadBlock(m_dev, block)) {
        qWarning("RTLSDRThread::applyFrontEndSliderPos: could not read gain registers");
        return false;
    }
    const uint8_t r05 = (uint8_t) ((block[0x05] & ~0x1fu) | 0x10u | (lna & 0x0f));
    const uint8_t r07 = (uint8_t) ((block[0x07] & ~0x1fu) | (mix & 0x0f));
    const R82xxRegValue writes[2] = {
        { 0x05, r05 },
        { 0x07, r07 }
    };
    if (!r82xxApplyRegs(m_dev, writes, 2)) {
        return false;
    }
    m_reg05.store(r05);
    m_reg07.store(r07);
    return true;
}

void RTLSDRThread::centerTick()
{
    if (controlFaulted() || m_stopping.load()) {
        m_centerTimer.stop();
        return;
    }
    if (m_directSamplingActive.load()) {
        return;
    }
    if (m_settings.m_agcMode != RTLSDRSettings::AGC_MODE_SOFTWARE_CENTER || !m_swAgcActive.load()) {
        m_centerTimer.stop();
        return;
    }
    const int driven = m_swAgcDriven.load();
    if (driven < kR82xxIfAgcRawMin) return;
    // R820T VAGC code 7.5 (half of 0..15) is 15.6 dB, which the measured curve puts at raw
    // IF_AGC_MAN about -1025. The code/dB curve is not linear in the raw value; centring on the
    // raw midpoint (0) is not the VGA code midpoint.
    // Outer control loop: near that point the settled inner loop moves about 254 counts per dB
    // of front-end gain, so the front-end gain needed to bring v to target is
    // F_new = F + (v - target)/254. Apply it as a proportional deadbeat step to the nearest
    // composite main-gain slider state; a 180-count band (~0.7 dB) avoids dithering on noise.
    const float target = (float) r82xxGainDbToIfAgcRaw(15.6f);
    const float slopeCountsPerDb = 254.0f;
    const int band = 180;
    const float errorCounts = (float) driven - target;
    if (std::fabs(errorCounts) <= (float) band) return;
    const int pos = frontEndSliderPos();
    const int dist = rtlSdrEffectiveGainDist(m_gainDistribution.load(), false);
    const float fCurrDb = (float) rtlSdrAgcLadderFrontEndTenths(pos, dist) / 10.0f;
    const float maxDb = (float) rtlSdrAgcLadderFrontEndTenths(kRtlSdrAgcLadderSize - 1, dist) / 10.0f;
    const float fNewDb = qBound(0.0f, fCurrDb + errorCounts / slopeCountsPerDb, maxDb);
    int newPos = pos;
    float best = 1e9f;
    for (int i = 0; i < kRtlSdrAgcLadderSize; i++) {
        const float d = std::fabs((float) rtlSdrAgcLadderFrontEndTenths(i, dist) / 10.0f - fNewDb);
        if (d < best) {
            best = d;
            newPos = i;
        }
    }
    if (newPos != pos) {
        if (applyFrontEndSliderPos(newPos, false, nullptr, nullptr)) {
            readChipRegisters();
        }
    }
}

bool RTLSDRThread::adsbAgcWriteVga(int code)
{
    code = qBound(0, code, 15);
    if (!r82xxWriteField(m_dev, 0x0c, (uint8_t) (code & 0x0f), 0x0f)) {
        qWarning("RTLSDRThread::adsbAgcWriteVga: VGA code write failed");
        return false;
    }
    readChipRegisters();
    return true;
}

void RTLSDRThread::adsbAgcStart()
{
    if (m_adsbAgcRunning) return;
    // ADS-B slow loop owns the manual VGA code: IF_AGC_MAN off and VGA pin off.
    if (!m_swAgcActive.load()) {
        bool ok = r82xxWriteField(m_dev, 0x0c, 0x00, 0x10);
        if (ok) {
            ok = rtl2832WriteField(m_dev, 1, 0x0C, 6, 1, 0, 0, 1);
        }
        if (!ok) {
            qWarning("RTLSDRThread::adsbAgcStart: could not select VGA code mode");
            return;
        }
        for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
            if (QString::fromLatin1(kRtl2832AgcFields[f].key) == QLatin1String("if_agc_man")) {
                m_rtlAgcVal[f].store(0);
            }
        }
        readChipRegisters();
    }
    m_adsbAgcRunning = true;
    m_adsbAgcClock.restart();
    m_adsbAgcSettleUntil = 1500;
    m_adsbAgcUpHoldUntil = 0;
    m_adsbAgcLowSince = -1;
    const int reg0c = m_reg0c.load();
    m_adsbAgcVga = qBound(0, reg0c >= 0 ? (reg0c & 0x0f) : (m_settings.m_vgaCode & 0x0f), 15);
    m_adsbAgcTimer.start(500);
}

void RTLSDRThread::adsbAgcStop()
{
    m_adsbAgcTimer.stop();
    m_adsbAgcRunning = false;
    m_adsbAgcLowSince = -1;
}

void RTLSDRThread::adsbAgcTick()
{
    if (controlFaulted() || m_stopping.load()) {
        adsbAgcStop();
        return;
    }
    if (m_directSamplingActive.load()) {
        return;
    }
    if (!m_adsbAgcRunning || m_settings.m_agcMode != RTLSDRSettings::AGC_MODE_ADSB_SLOW) {
        adsbAgcStop();
        return;
    }
    if (m_swAgcActive.load()) {
        adsbAgcStop();
        return;
    }
    const float peak = m_windowPeakDbfs.load();
    if (peak <= -110.0f) return;
    const float rms = m_windowRmsDbfs.load();
    const float clip = m_windowClipPercent.load();
    const qint64 now = m_adsbAgcClock.elapsed();
    if (now < m_adsbAgcSettleUntil) return;

    if (clip > 0.0f || peak >= -3.0f) {
        m_adsbAgcLowSince = -1;
        if (m_adsbAgcVga > 0) {
            if (adsbAgcWriteVga(m_adsbAgcVga - 1)) {
                --m_adsbAgcVga;
            }
            m_adsbAgcSettleUntil = now + 1500;
            m_adsbAgcUpHoldUntil = now + 30000;
        }
        return;
    }
    const bool lowFloor = (rms <= -30.0f) && (peak <= -12.0f);
    if (lowFloor) {
        if (m_adsbAgcLowSince < 0) m_adsbAgcLowSince = now;
        if ((now - m_adsbAgcLowSince) >= 12000 && now >= m_adsbAgcUpHoldUntil && m_adsbAgcVga < 15) {
            if (adsbAgcWriteVga(m_adsbAgcVga + 1)) {
                ++m_adsbAgcVga;
            }
            m_adsbAgcSettleUntil = now + 1500;
            m_adsbAgcLowSince = now;
        }
    } else {
        m_adsbAgcLowSince = -1;
    }
}

void RTLSDRThread::notifySettingsRollback(const RTLSDRSettings& attempted, const RTLSDRSettings& accepted,
		const QStringList& failedKeys)
{
    if (!m_owner || failedKeys.isEmpty()) {
        return;
    }

    QObject *owner = m_owner;
    RTLSDRSettings attemptedCopy = attempted;
    RTLSDRSettings acceptedCopy = accepted;
    QStringList keys = failedKeys;
    QMetaObject::invokeMethod(owner, [owner, attemptedCopy, acceptedCopy, keys]() {
        RTLSDRInput *input = qobject_cast<RTLSDRInput*>(owner);
        if (input) {
            input->rollbackThreadSettings(attemptedCopy, acceptedCopy, keys);
        }
    }, Qt::QueuedConnection);
}

bool RTLSDRThread::applySettings(const RTLSDRSettings& settings, const QStringList& settingsKeys, bool force)
{
    qDebug() << "RTLSDRThread::applySettings: force: " << force << settings.getDebugString(settingsKeys, force);

    if (controlFaulted() || m_stopping.load())
    {
        qWarning("RTLSDRThread::applySettings: control link faulted/stopping; ignoring device settings");
        return false;
    }

    const RTLSDRSettings previousSettings = m_settings;
    const qint64 previousDeviceCenterFrequency = DeviceSampleSource::calculateDeviceCenterFrequency(
            m_settings.m_centerFrequency,
            m_settings.m_transverterDeltaFrequency,
            m_settings.m_log2Decim,
            (DeviceSampleSource::fcPos_t) m_settings.m_fcPos,
            m_settings.m_devSampleRate,
            DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD,
            m_settings.m_transverterMode);
    bool sampleRateOk = true;
    bool rfBandwidthOk = true;
    bool centerFrequencyOk = true;

    if (m_agcProbeState.load() == 1 && (settingsKeys.contains("lnaGainMode")
            || settingsKeys.contains("mixGainMode") || settingsKeys.contains("swAgc")
            || settingsKeys.contains("agcMode") || force)) {
        m_agcProbeTimer.stop();
        m_agcProbeState.store(3);
    }
    if (settingsKeys.contains("lnaGainMode") || settingsKeys.contains("mixGainMode")
            || settingsKeys.contains("swAgc") || settingsKeys.contains("agcMode") || force) {
        m_agcProbeLnaDbTenths.store(-99999);
        m_agcProbeMixDbTenths.store(-99999);
        if (m_agcProbeState.load() != 1) {
            m_agcProbeState.store(0);
        }
    }

    const bool rawOk = rawRegisterAccessForDevice(m_dev);
    const bool rawTunerOk = rawOk && !settings.m_noModMode;
    const int directModeBefore = m_dev ? rtlsdr_get_direct_sampling(m_dev) : 0;
    // Leaving direct sampling re-runs r82xx_init() inside librtlsdr: either an explicit
    // noModMode off, or retuning to a normal frequency while the driver's auto direct
    // sampling is active (R820T below 24 MHz). Its fallback tuner init resets R05/R07/R0C.
    const bool leavingDirectSampling = !settings.m_noModMode && (directModeBefore != 0)
            && (settingsKeys.contains("noModMode")
                || settingsKeys.contains("centerFrequency") || force);
    const bool tunerReinitialized = rawOk
            && ( (settingsKeys.contains("noModMode") && !settings.m_noModMode)
                 || leavingDirectSampling );

    // Stock librtlsdr has no raw register access exports. Keep the standard tuning controls
    // and the stock composite gain / tuner AGC working through the ordinary library API; the
    // added raw-register controls are disabled in the GUI with a notice. The raw exports
    // only cover R820T/R828D tuners, so other tuner types stay on the stock API even when
    // the loaded librtlsdr exports them.
    if (!rawOk)
    {
        const bool modeChanged = settingsKeys.contains("lnaGainMode")
                              || settingsKeys.contains("mixGainMode") || force;
        const bool gainChanged = settingsKeys.contains("gain")
                              || settingsKeys.contains("lnaGain")
                              || settingsKeys.contains("mixGain")
                              || settingsKeys.contains("vgaCode") || force;
        const int manual = settings.m_lnaGainMode ? 1 : 0;

        if (modeChanged) {
            if (rtlsdr_set_tuner_gain_mode(m_dev, manual) < 0) {
                qWarning("RTLSDRThread::applySettings: could not set tuner gain mode %d", manual);
            }
        }
        if (gainChanged || (modeChanged && manual)) {
            if (rtlsdr_set_tuner_gain(m_dev, settings.m_gain) < 0) {
                qWarning("RTLSDRThread::applySettings: could not set tuner gain %d", settings.m_gain);
            }
        }
    }

    if ((settingsKeys.contains("agc") && (settings.m_agc != m_settings.m_agc)) || force)
    {
        if (rtlsdr_set_agc_mode(m_dev, settings.m_agc ? 1 : 0) < 0) {
            qCritical("RTLSDRThread::applySettings: could not set AGC mode %s", settings.m_agc ? "on" : "off");
        } else {
            qDebug("RTLSDRThread::applySettings: AGC mode %s", settings.m_agc ? "on" : "off");
        }
    }

    bool ppmOk = true;
    if ((settingsKeys.contains("loPpmCorrection") && (settings.m_loPpmCorrection != m_settings.m_loPpmCorrection)) || force)
    {
        const int previousPpm = m_settings.m_loPpmCorrection;
        int rc = rtlsdr_set_freq_correction(m_dev, settings.m_loPpmCorrection);

        // -2 means the correction already had this value. Startup applies the
        // settings with force, so 0 ppm would otherwise always be reported as
        // a failure on a device that is working perfectly.
        if ((rc < 0) && (rc != -2)) {
            qCritical("RTLSDRThread::applySettings: could not set LO ppm correction: %d (error %d)", settings.m_loPpmCorrection, rc);
            ppmOk = false;
            // Restore the old correction and recover the old tune: a failed retune clears
            // the driver's stored frequency and leaves the tuner where it was.
            rtlsdr_set_freq_correction(m_dev, previousPpm);
            if (previousDeviceCenterFrequency > 0) {
                if (rtlsdr_set_center_freq(m_dev, previousDeviceCenterFrequency) != 0) {
                    qWarning("RTLSDRThread::applySettings: failed to restore previous centre frequency %lld after ppm failure", previousDeviceCenterFrequency);
                }
            }
        } else {
            qDebug("RTLSDRThread::applySettings: LO ppm correction set to: %d", settings.m_loPpmCorrection);
        }
    }

    if ((settingsKeys.contains("devSampleRate") && ((settings.m_devSampleRate) != m_settings.m_devSampleRate)) || force)
    {
        if (rtlsdr_set_sample_rate(m_dev, settings.m_devSampleRate) < 0) {
            // Not counted as an I/O failure: librtlsdr rejects an unsupported rate
            // (e.g. 500000) with the same error as a dead device, and startup
            // applies the settings twice, which would look like a lost device.
            qCritical("RTLSDRThread::applySettings: could not set sample rate: %d", settings.m_devSampleRate);
            sampleRateOk = false;
        } else {
            qDebug("RTLSDRThread::applySettings: sample rate set to %d", settings.m_devSampleRate);
        }
    }

    if ((settingsKeys.contains("log2Decim") && (settings.m_log2Decim != m_settings.m_log2Decim)) || force)
    {
        qDebug("RTLSDRThread::applySettings: log2decim set to %d", settings.m_log2Decim);
    }

    const bool applyCenterFrequency = (settingsKeys.contains("centerFrequency") && (settings.m_centerFrequency != m_settings.m_centerFrequency))
        || (settingsKeys.contains("fcPos") && (settings.m_fcPos != m_settings.m_fcPos))
        || (settingsKeys.contains("log2Decim") && (settings.m_log2Decim != m_settings.m_log2Decim))
        || (settingsKeys.contains("devSampleRate") && (settings.m_devSampleRate != m_settings.m_devSampleRate))
        || (settingsKeys.contains("transverterMode") && (settings.m_transverterMode != m_settings.m_transverterMode))
        || (settingsKeys.contains("transverterDeltaFrequency") && (settings.m_transverterDeltaFrequency != m_settings.m_transverterDeltaFrequency));
    const qint64 deviceCenterFrequency = DeviceSampleSource::calculateDeviceCenterFrequency(
            settings.m_centerFrequency,
            settings.m_transverterDeltaFrequency,
            settings.m_log2Decim,
            (DeviceSampleSource::fcPos_t) settings.m_fcPos,
            settings.m_devSampleRate,
            DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD,
            settings.m_transverterMode);
    const bool directSamplingChanged = settingsKeys.contains("noModMode")
            && (settings.m_noModMode != m_settings.m_noModMode);
    bool directSamplingApplied = false;
    if (directSamplingChanged && settings.m_noModMode)
    {
        // Enter direct sampling BEFORE tuning to the low DS frequency. Tuning below
        // 24 MHz first makes librtlsdr auto-enter direct sampling mode 2 inside
        // rtlsdr_set_center_freq, then mode 3 is requested on top; switching first keeps
        // the transition to one mode change and retunes the RTL2832U IF directly.
        // Guard SAGC before the transition begins: the mode switch produces a transient
        // that must not be interpreted as a real overload and lower the gain target.
        m_swAgcDsResetGuard.store(true);
        m_swAgcDsSettleUntilMs.store(QDateTime::currentMSecsSinceEpoch() + 2500);
        qDebug("RTLSDRThread::applySettings: enter direct sampling before retune");
        const int rc = rtlsdr_set_direct_sampling(m_dev, 3);
        if (rc < 0) {
            qCritical("RTLSDRThread::applySettings: could not set direct sampling mode 3 (error %d)", rc);
        }
        m_directSamplingActive.store(true);
        directSamplingApplied = true;
        QThread::msleep(25);
    }

    if (applyCenterFrequency || force)
    {
        auto tuneWithRetries = [this](qint64 frequency) -> bool {
            for (int attempt = 0; attempt < 3; attempt++) {
                if (attempt > 0) {
                    QThread::msleep(15); // let the PLL/VCO settle before the next attempt
                }
                if (rtlsdr_set_center_freq(m_dev, frequency) == 0) {
                    return true;
                }
            }
            return false;
        };

        bool tunedOk = tuneWithRetries(deviceCenterFrequency);
        if (!tunedOk) {
            qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) failed", deviceCenterFrequency);
            // A failed tune can be a PLL lock failure on an otherwise healthy link. Keep the
            // old centre frequency (restore it) and roll the requested settings back in the
            // input layer so the GUI, DSP and hardware all agree again.
            centerFrequencyOk = false;
            if (previousDeviceCenterFrequency > 0) {
                if (tuneWithRetries(previousDeviceCenterFrequency)) {
                    qWarning("RTLSDRThread::applySettings: restored previous centre frequency %lld", previousDeviceCenterFrequency);
                } else {
                    qWarning("RTLSDRThread::applySettings: failed to restore previous centre frequency %lld", previousDeviceCenterFrequency);
                }
            }
        } else {
            qDebug("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld)", deviceCenterFrequency);
        }
    }

    if (!directSamplingApplied && ((settingsKeys.contains("noModMode") && (settings.m_noModMode != m_settings.m_noModMode)) || force))
    {
        qDebug() << "RTLSDRThread::applySettings: set noModMode to " << settings.m_noModMode;

        // Direct Modes: 0: off, 1: I, 2: Q, 3: NoMod.
        // Keep this call on force apply even when direct sampling is already off: the
        // library's disable path re-runs R820T init/filter calibration, reloads the demod
        // IF/spectrum-inversion setup and retunes. Skipping it (when the mode already read
        // 0) lost roughly 20 dB of 1090 MHz ADS-B signal in live testing. The duplicate
        // live-stream apply that made this expensive has been removed instead, so this now
        // runs once, before streaming starts.
        const int directMode = settings.m_noModMode ? 3 : 0;
        if (directSamplingChanged || leavingDirectSampling) {
            m_swAgcDsResetGuard.store(true);
            m_swAgcDsSettleUntilMs.store(QDateTime::currentMSecsSinceEpoch() + 2500);
        }
        const int rc = rtlsdr_set_direct_sampling(m_dev, directMode);
        if (rc < 0) {
            qCritical("RTLSDRThread::applySettings: could not set direct sampling mode %d (error %d)", directMode, rc);
        }
        if (directSamplingChanged) {
            // R820T exit/init and its retune issue a long run of vendor control transfers.
            // Let the bridge settle before the next control phase; a back-to-back burst while
            // streaming has timed out (-7) and wedged the device's USB control endpoint.
            qDebug() << "RTLSDRThread::applySettings: DS transition" << directMode << "settle";
            QThread::msleep(25);
        }
    }
    if (!directSamplingApplied) {
        m_directSamplingActive.store(settings.m_noModMode);
    }

    // Always pass an rfBandwidth change to the driver, even if this object's copy already has
    // the requested value (a previous update can be lost if the device was busy). The R820T
    // bandwidth change also moves int_freq/IF DDC; retune after it so the RF centre stays on
    // the tuned frequency.
    // Leaving direct sampling re-runs r82xx_init() and resets the tuner's RF/IF filter to the
    // chip default (6 MHz). Reapply the requested bandwidth after that so the filter and the
    // IF readback return to the tuned value instead of losing it until RFBW is changed again.
    const bool reapplyRfBandwidth = settingsKeys.contains("rfBandwidth")
            || (directSamplingChanged && !settings.m_noModMode)
            || leavingDirectSampling
            || force;
    if (reapplyRfBandwidth && !settings.m_noModMode && (directSamplingChanged || leavingDirectSampling)) {
        QThread::msleep(25);
    }
    if (reapplyRfBandwidth && settings.m_noModMode)
    {
        // Direct sampling bypasses the R820T tuner: keep the requested RFBW in settings
        // without programming or rejecting it while the tuner is bypassed. Leaving DS
        // reprograms the filter from settings.m_rfBandwidth.
        qDebug() << "RTLSDRThread::applySettings: RF bandwidth" << settings.m_rfBandwidth
                 << "deferred while direct sampling is active";
    }
    else if (reapplyRfBandwidth)
    {
        int bwRc = rtlsdr_set_tuner_bandwidth(m_dev, settings.m_rfBandwidth);
        if (bwRc != 0) {
            // r820t_set_bw() also retunes to the new tuner IF centre. A transient PLL-lock
            // failure there used to leave the chip on the old filter: retry once before
            // giving up on the requested bandwidth.
            qWarning("RTLSDRThread::applySettings: RF bandwidth %u failed (error %d), retrying",
                    settings.m_rfBandwidth, bwRc);
            QThread::msleep(10);
            bwRc = rtlsdr_set_tuner_bandwidth(m_dev, settings.m_rfBandwidth);
        }
        if (bwRc != 0) {
            qCritical("RTLSDRThread::applySettings: could not set RF bandwidth to %u (error %d)",
                    settings.m_rfBandwidth, bwRc);
            rfBandwidthOk = false;
            if (previousSettings.m_rfBandwidth != settings.m_rfBandwidth) {
                if (rtlsdr_set_tuner_bandwidth(m_dev, previousSettings.m_rfBandwidth) == 0) {
                    qWarning("RTLSDRThread::applySettings: restored previous RF bandwidth %u", previousSettings.m_rfBandwidth);
                } else {
                    qWarning("RTLSDRThread::applySettings: failed to restore previous RF bandwidth %u", previousSettings.m_rfBandwidth);
                }
            }
        } else {
            qDebug() << "RTLSDRThread::applySettings: set RF bandwidth to " << settings.m_rfBandwidth;
        }
        // Re-apply the centre frequency explicitly with the new tuner IF centre. r820t_set_bw
        // does this internally, but doing it here as well guarantees DDC and PLL agree even if
        // that internal retune did not complete.
        if (rfBandwidthOk) {
            bool retunedAfterBw = false;
            for (int attempt = 0; attempt < 3 && !retunedAfterBw; attempt++) {
                if (attempt > 0) {
                    QThread::msleep(15);
                }
                retunedAfterBw = (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) == 0);
            }
            if (!retunedAfterBw) {
                qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) after bandwidth change failed", deviceCenterFrequency);
                centerFrequencyOk = false;
                if (previousDeviceCenterFrequency > 0) {
                    bool restored = false;
                    for (int attempt = 0; attempt < 3 && !restored; attempt++) {
                        if (attempt > 0) {
                            QThread::msleep(15);
                        }
                        restored = (rtlsdr_set_center_freq(m_dev, previousDeviceCenterFrequency) == 0);
                    }
                    if (restored) {
                        qWarning("RTLSDRThread::applySettings: restored previous centre frequency %lld", previousDeviceCenterFrequency);
                    } else {
                        qWarning("RTLSDRThread::applySettings: failed to restore previous centre frequency %lld", previousDeviceCenterFrequency);
                    }
                }
            }
        }
    }

    // Offset tuning exists on some tuners only (E4000, FC0012/13, FC2580). The
    // R820T family does not have it: librtlsdr reports that as a non-zero return,
    // and the rtl-sdr blog fork uses the call to switch the bias tee instead,
    // which would briefly override the bias tee setting applied below.
    int offsetTunerType = rtlsdr_get_tuner_type(m_dev);
    bool offsetTuningSupported = (offsetTunerType != RTLSDR_TUNER_R820T) && (offsetTunerType != RTLSDR_TUNER_R828D);

    // Reapply offset_tuning setting if bandwidth is changed, otherwise frequency response of filter looks wrong on E4000
    if (offsetTuningSupported
        && (   (settingsKeys.contains("offsetTuning") && (settings.m_offsetTuning != m_settings.m_offsetTuning))
            || (settingsKeys.contains("rfBandwidth") && (settings.m_rfBandwidth != m_settings.m_rfBandwidth))
            || force))
    {
        // The setting is passed through as it is: the value used to be inverted,
        // so ticking "Ofs" turned offset tuning off and the log said the opposite
        // of what the driver had been told.
        int rc = rtlsdr_set_offset_tuning(m_dev, settings.m_offsetTuning ? 1 : 0);

        // -2: the tuner does not do offset tuning, -3: it cannot be changed in
        // direct sampling. Neither is a failure of this setting.
        if ((rc != 0) && (rc != -2) && (rc != -3)) {
            qCritical("RTLSDRThread::applySettings: could not set offset tuning to %s (error %d)", settings.m_offsetTuning ? "on" : "off", rc);
        } else {
            qDebug("RTLSDRThread::applySettings: offset tuning set to %s", settings.m_offsetTuning ? "on" : "off");
        }
    }

    // The tuner gain path is deliberately not used: rtlsdr_set_tuner_gain() writes
    // LNA_GAIN_MODE, MIXGAIN_MODE and the whole VGA field as a side effect, which is exactly
    // what must not happen. Those are separate controls below.


    // R82xx register fields: one read of the chip block, then one whole-byte write per register
    // that changed bits. Writing each nibble/bit in its own read-modify-write was racy: two
    // fields in the same register (LNA gain + LNA gain mode in R05, VGA code + VGA mode in R0C,
    // the two Vth nibbles in R0D/R0E) could overwrite each other when the second read did not
    // see the first write yet.
    bool chipTouched = false;
    bool ifAgcDriveChanged = false;

    // If a manual IF NCO override was removed while changing frequency/decimation/sample rate
    // (without an RFBW change, which already rewrote the driver IF NCO), rewrite the driver's
    // base IF NCO and retune now. Otherwise the chip keeps the old manual DDC word and the
    // reported tuning error stays offset until Reset NCO.
    {
        const QMap<QString, int> prevAgc = parseFieldString(m_settings.m_rtlAgc);
        const QMap<QString, int> nextAgc = parseFieldString(settings.m_rtlAgc);
        const char *ncoKeys[] = { "p1_19", "p1_1a", "p1_1b" };
        bool prevManualNco = false;
        bool nextManualNco = false;
        for (const char *rawKey : ncoKeys) {
            const QString key = QString::fromLatin1(rawKey);
            prevManualNco = prevManualNco || prevAgc.contains(key);
            nextManualNco = nextManualNco || nextAgc.contains(key);
        }
        if (rawTunerOk && prevManualNco && !nextManualNco
                && !settingsKeys.contains(QStringLiteral("rfBandwidth")) && !force) {
            int bwRc = rtlsdr_set_tuner_bandwidth(m_dev, settings.m_rfBandwidth);
            if (bwRc != 0) {
                QThread::msleep(10);
                bwRc = rtlsdr_set_tuner_bandwidth(m_dev, settings.m_rfBandwidth);
            }
            if (bwRc == 0) {
                bool tunedOk = false;
                for (int attempt = 0; attempt < 3 && !tunedOk; attempt++) {
                    if (attempt > 0) QThread::msleep(15);
                    tunedOk = (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) == 0);
                }
                if (tunedOk) {
                    chipTouched = true;
                } else {
                    qWarning("RTLSDRThread::applySettings: retune after clearing manual IF NCO failed");
                }
            } else {
                qWarning("RTLSDRThread::applySettings: could not rewrite driver IF NCO after clearing manual override (error %d)", bwRc);
            }
        }
    }

    const bool swAgcOn = settings.m_swAgc && !settings.m_agc;
    const bool swAgcStarting = swAgcOn && !m_swAgcActive.load();
    // Leaving Software AGC must put the manual gain controls back on the chip. During SAGC
    // the loop owns LNA/MIX/VGA registers, so settings still hold the manual positions the
    // panel displays; without restoring them the chip can stay at the last SAGC value
    // (typically maximum gain after the ADS-B clip guard) while the UI shows a lower gain.
    const bool swAgcStopping = rawOk && !swAgcOn && m_swAgcActive.load();
    if (swAgcStopping) {
        // Stop the loop before writing the frozen stages so no late queued SAGC update can
        // overwrite them after the manual stage registers are restored. The input layer has
        // already copied the last applied LNA/MIX/VGA values into these settings.
        m_centerTimer.stop();
        adsbAgcStop();
        swAgcStop(false);
    }
    const bool setLna = settingsKeys.contains("lnaGain") || force || swAgcStopping || tunerReinitialized;
    const bool setLnaMode = settingsKeys.contains("lnaGainMode") || force || swAgcStopping || tunerReinitialized;
    const bool setMix = settingsKeys.contains("mixGain") || force || swAgcStopping || tunerReinitialized;
    const bool setMixMode = settingsKeys.contains("mixGainMode") || force || swAgcStopping || tunerReinitialized;
    // Retuning preserves R0C on the chip (including the VGA code and VAGC pin mode), so
    // VGA only needs writing when its settings change, Software AGC releases it, or the
    // tuner is reinitialised by leaving direct sampling.
    const bool setVga = settingsKeys.contains("vgaCode") || force || swAgcStopping || tunerReinitialized;
    const bool setVgaMode = settingsKeys.contains("vgaMode") || force || swAgcStopping || tunerReinitialized;
    const bool setLth = settingsKeys.contains("lnaVthHigh") || force || tunerReinitialized;
    const bool setLtl = settingsKeys.contains("lnaVthLow") || force || tunerReinitialized;
    const bool setMth = settingsKeys.contains("mixVthHigh") || force || tunerReinitialized;
    const bool setMtl = settingsKeys.contains("mixVthLow") || force || tunerReinitialized;

    if (tunerReinitialized && rawTunerOk) {
        QThread::msleep(20);
    }
    // Only talk to the tuner when one of its fields actually changed: unrelated settings
    // (sample rate, corrections, ...) must not put an I2C round trip on the bus.
    if (rawTunerOk && (setLna || setLnaMode || setMix || setMixMode || setVga || setVgaMode
        || setLth || setLtl || setMth || setMtl))
    {
        uint8_t block[16];
        if (r82xxReadBlock(m_dev, block)) {
            R82xxRegValue writes[5];
            int count = 0;

            if (setLna || setLnaMode) {
                uint8_t b = block[0x05];
                if (setLna) b = (uint8_t) ((b & ~0x0f) | (qBound(0, settings.m_lnaGain, 15) & 0x0f));
                if (setLnaMode) b = (uint8_t) ((b & ~0x10) | (settings.m_lnaGainMode ? 0x10 : 0x00));
                writes[count++] = { 0x05, b };
            }
            if (setMix || setMixMode) {
                uint8_t b = block[0x07];
                if (setMix) b = (uint8_t) ((b & ~0x0f) | (qBound(0, settings.m_mixGain, 15) & 0x0f));
                if (setMixMode) b = (uint8_t) ((b & ~0x10) | (settings.m_mixGainMode ? 0x10 : 0x00));
                writes[count++] = { 0x07, b };
            }
            if (setVga || setVgaMode) {
                uint8_t b = block[0x0c];
                if (setVga) b = (uint8_t) ((b & ~0x0f) | (qBound(0, settings.m_vgaCode, 15) & 0x0f));
                if (setVgaMode) {
                    // VGA pin mode is opt-in through vgaMode (or Software AGC while running).
                    // When starting Software AGC, leave the pin disconnected until swAgcStart()
                    // has loaded a safe manual word. Before enabling the pin, make sure any
                    // existing IF_AGC manual word is inside the signed 14-bit range.
                    const bool pinOwned = !swAgcStarting && (settings.m_vgaMode || swAgcOn);
                    if (pinOwned) {
                        if (rtl2832EnsureSafeIfAgcDrive(m_dev, &ifAgcDriveChanged)) {
                            b |= 0x10;
                        } else {
                            qWarning("RTLSDRThread::applySettings: refusing VAGC pin mode: IF_AGC state unreadable");
                            b &= (uint8_t) ~0x10;
                        }
                    } else {
                        b &= (uint8_t) ~0x10;
                    }
                }
                writes[count++] = { 0x0c, b };
            }
            if (setLth || setLtl) {
                uint8_t b = block[0x0d];
                if (setLth) b = (uint8_t) ((b & ~0xf0) | ((qBound(0, settings.m_lnaVthHigh, 15) & 0x0f) << 4));
                if (setLtl) b = (uint8_t) ((b & ~0x0f) | (qBound(0, settings.m_lnaVthLow, 15) & 0x0f));
                writes[count++] = { 0x0d, b };
            }
            if (setMth || setMtl) {
                uint8_t b = block[0x0e];
                if (setMth) b = (uint8_t) ((b & ~0xf0) | ((qBound(0, settings.m_mixVthHigh, 15) & 0x0f) << 4));
                if (setMtl) b = (uint8_t) ((b & ~0x0f) | (qBound(0, settings.m_mixVthLow, 15) & 0x0f));
                writes[count++] = { 0x0e, b };
            }

            if (count > 0) {
                if (r82xxApplyRegs(m_dev, writes, count)) {
                    chipTouched = true;
                } else {
                    qWarning("RTLSDRThread::applySettings: R82xx gain/threshold write failed");
                }
            }
        } else {
            qWarning("RTLSDRThread::applySettings: could not read R82xx registers before update");
        }
    }
    // R25 (0x19) bit 7 = PWD_RFFILT, RF tracking filter power (R820T2 register description:
    // 0 = off, 1 = on). R25 is above the readable block (R0..R0F), so it is write-only; a
    // masked write through the driver's shadow preserves the power/ring bits the driver set.
    if (rawTunerOk && (settingsKeys.contains("rfFiltPwr") || force || tunerReinitialized))
    {
        if (r82xxWriteMasked(m_dev, 0x19, settings.m_rfFiltPwr ? 0x80 : 0x00, 0x80)) {
            chipTouched = true;
        } else {
            qWarning("RTLSDRThread::applySettings: R25 RF filter power write failed");
        }
    }
    // Internal LNA/MIX hardware AGC update clock: R16 (0x10)[2] is agc_clk_s2 and R26
    // (0x1A)[5:4] is agc_clks1,s0. Combined: 000 = 1 kHz, 111 = 250 Hz, 110 = 60 Hz.
    // librtlsdr's digital-TV init leaves R16[2]=1, so 1 kHz also has to clear that bit.
    // Both registers are write-only (above the readable R0..R0F block); masked writes keep
    // the driver's divider/crystal and RFMUX/polymux/PLL-autotune bits intact.
    if (rawTunerOk && (settingsKeys.contains("agcClock") || force || tunerReinitialized))
    {
        const uint8_t agcClockS2 = (settings.m_agcClock == RTLSDRSettings::AGC_CLOCK_1KHZ) ? 0x00 : 0x04;
        const uint8_t r26Clock = rtlSdrAgcClockBits(settings.m_agcClock);
        if (r82xxWriteMasked(m_dev, 0x10, agcClockS2, 0x04)
                && r82xxWriteMasked(m_dev, 0x1a, r26Clock, 0x30)) {
            chipTouched = true;
        } else {
            qWarning("RTLSDRThread::applySettings: R82xx AGC clock write failed");
        }
    }
    // R26 (0x1A) bit 6 is RFMUX bypass (0 = tracking filter in circuit, 1 = bypass). The
    // driver owns the band table (including the LO-offset band choice and Blog V4 HF bypass),
    // so the plugin never rewrites the band fields during a retune. Apply an explicit setting
    // or a forced/reinitialised restore as a masked bit-6 write, preserving R26's polymux,
    // PLL autotune and AGC clock bits exactly as the driver left them.
    if (rawTunerOk && (settingsKeys.contains("rfFiltBypass") || force || tunerReinitialized))
    {
        if (r82xxWriteMasked(m_dev, 0x1a, settings.m_rfFiltBypass ? 0x40 : 0x00, 0x40)) {
            chipTouched = true;
        } else {
            qWarning("RTLSDRThread::applySettings: R26 RF bypass write failed");
        }
    }
    // R820T2 power detectors and internal AGC clock enable (R06 and R0F are in the readable
    // block and are read back). R06[7] PWD_PDET1: 0 on, 1 off. R06[6] PWD_PDET3: 1 on,
    // 0 off (R820T2 register table). R0F (R15)[1] CLK_AGC_ENB: 0 internal AGC clock on,
    // 1 off. Leaving this clock off makes PLL lock fail intermittently on retune, so it is
    // always kept enabled (bit=0); masked writes preserve the other R06/R0F bits.
    if (rawTunerOk && (settingsKeys.contains("pdet1Enable") || settingsKeys.contains("pdet3Enable")
            || settingsKeys.contains("agcClockEnable") || force || tunerReinitialized))
    {
        const uint8_t r06 = (uint8_t) ((settings.m_pdet1Enable ? 0x00 : 0x80)
                | (settings.m_pdet3Enable ? 0x40 : 0x00));
        const uint8_t r0f = 0x00;
        if (r82xxWriteMasked(m_dev, 0x06, r06, 0xc0)
                && r82xxWriteMasked(m_dev, 0x0f, r0f, 0x02)) {
            chipTouched = true;
        } else {
            qWarning("RTLSDRThread::applySettings: R82xx power detector / AGC clock enable write failed");
        }
    }
    // R820T2 power detector gains and timing (R1C..R1E) are write-only above the readable
    // R00..R0F block. Write each field with its reserved bits preserved through the driver
    // shadow: R1C[7:4] PDET3_GAIN, R1D[5:3] PDET1_GAIN, R1D[2:0] PDET2_GAIN,
    // R1E[6] FILTER_EXT, R1E[5:0] PDET_CLK.
    if (rawTunerOk && (settingsKeys.contains("pdet3Gain") || settingsKeys.contains("pdet1Gain")
            || settingsKeys.contains("pdet2Gain") || settingsKeys.contains("pdetClock")
            || settingsKeys.contains("filterExtEnable") || force || tunerReinitialized))
    {
        const uint8_t r1c = (uint8_t) ((qBound(0, settings.m_pdet3Gain, 15) & 0x0f) << 4);
        const uint8_t r1d = (uint8_t) (((qBound(0, settings.m_pdet1Gain, 7) & 0x07) << 3)
                | (qBound(0, settings.m_pdet2Gain, 7) & 0x07));
        const uint8_t r1e = (uint8_t) ((settings.m_filterExt ? 0x40 : 0x00)
                | (qBound(0, settings.m_pdetClock, 63) & 0x3f));
        if (r82xxWriteMasked(m_dev, 0x1c, r1c, 0xf0)
                && r82xxWriteMasked(m_dev, 0x1d, r1d, 0x3f)
                && r82xxWriteMasked(m_dev, 0x1e, r1e, 0x7f)) {
            chipTouched = true;
        } else {
            qWarning("RTLSDRThread::applySettings: R82xx PDET gain/timing write failed");
        }
    }
    // RTL2832U AGC fields: each field is written with its other register bits preserved,
    // clamped to its documented field range and verified by readback. The three IF_AGC_MAN
    // fields are handled together below because they form one signed 14-bit value plus its
    // output-enable bit.
    if (rawTunerOk && (settingsKeys.contains("rtlAgc") || force || swAgcStopping || tunerReinitialized)) {
        const QMap<QString, int> oldMap = parseFieldString(m_settings.m_rtlAgc);
        const QMap<QString, int> newMap = parseFieldString(settings.m_rtlAgc);
        const bool loopOwnsIfAgc = swAgcOn;

        for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
            const Rtl2832AgcField &sp = kRtl2832AgcFields[f];
            const QString key = QString::fromLatin1(sp.key);
            if (key == QLatin1String("if_agc_man")
                || key == QLatin1String("if_agc_man_hi")
                || key == QLatin1String("if_agc_man_lo")) {
                continue;
            }
            if (!newMap.contains(key)) continue;
            const int want = qBound(sp.minVal, newMap.value(key), sp.maxVal);
            if (!force && oldMap.contains(key) && oldMap.value(key) == want) continue;
            if (!rtl2832WriteField(m_dev, sp.page, sp.reg, sp.shift, sp.width,
                                   want, sp.minVal, sp.maxVal)) {
                qWarning("RTLSDRThread::applySettings: RTL2832U field %s write failed", sp.key);
                continue;
            }
            m_rtlAgcVal[f].store(want);
            if (key == QLatin1String("p0_08")) m_p0_08.store(want);
            else if (key == QLatin1String("p0_19")) m_p0_19.store(want);
            else if (key == QLatin1String("p1_b1")) m_p1_b1.store(want);
            chipTouched = true;
        }

        // Manual RTL2832U IF NCO bytes (page 1 registers 0x19[5:0], 0x1A, 0x1B), exposed
        // through the rtlAgc settings string as p1_19/p1_1a/p1_1b. This is an explicit
        // one-shot control so an experimenter (including through MCP) can offset the IF NCO;
        // no frequency-error compensation is calculated or applied automatically.
        {
            const QString key19 = QStringLiteral("p1_19");
            const QString key1a = QStringLiteral("p1_1a");
            const QString key1b = QStringLiteral("p1_1b");
            const bool ifChange = settingsKeys.contains(QStringLiteral("centerFrequency"))
                    || settingsKeys.contains(QStringLiteral("fcPos"))
                    || settingsKeys.contains(QStringLiteral("log2Decim"))
                    || settingsKeys.contains(QStringLiteral("devSampleRate"))
                    || settingsKeys.contains(QStringLiteral("rfBandwidth"))
                    || settingsKeys.contains(QStringLiteral("loPpmCorrection"))
                    || settingsKeys.contains(QStringLiteral("transverterMode"))
                    || settingsKeys.contains(QStringLiteral("transverterDeltaFrequency"))
                    || settingsKeys.contains(QStringLiteral("noModMode"));
            auto ncoRequested = [&](const QString &key) -> bool {
                if (!newMap.contains(key)) return false;
                if (!(settingsKeys.contains(QStringLiteral("rtlAgc")) || force
                        || !oldMap.contains(key) || oldMap.value(key) != newMap.value(key))) {
                    return false;
                }
                // Never carry an unchanged absolute NCO word across a tuning/IF change.
                if (ifChange && oldMap.contains(key) && oldMap.value(key) == newMap.value(key)) {
                    return false;
                }
                return true;
            };
            if (ncoRequested(key19) || ncoRequested(key1a) || ncoRequested(key1b)) {
                uint8_t old19 = 0, old1a = 0, old1b = 0;
                if (!rtl2832ReadReg(m_dev, 1, 0x19, &old19)
                        || !rtl2832ReadReg(m_dev, 1, 0x1a, &old1a)
                        || !rtl2832ReadReg(m_dev, 1, 0x1b, &old1b)) {
                    qWarning("RTLSDRThread::applySettings: could not read RTL2832 IF NCO registers");
                } else {
                    uint8_t new19 = old19, new1a = old1a, new1b = old1b;
                    if (newMap.contains(key19)) {
                        new19 = (uint8_t) ((old19 & 0xc0) | (qBound(0, newMap.value(key19), 63) & 0x3f));
                    }
                    if (newMap.contains(key1a)) {
                        new1a = (uint8_t) (qBound(0, newMap.value(key1a), 255) & 0xff);
                    }
                    if (newMap.contains(key1b)) {
                        new1b = (uint8_t) (qBound(0, newMap.value(key1b), 255) & 0xff);
                    }
                    bool ok = true;
                    if (new19 != old19) ok = rtl2832WriteRegExact(m_dev, 1, 0x19, new19);
                    if (ok && new1a != old1a) ok = rtl2832WriteRegExact(m_dev, 1, 0x1a, new1a);
                    if (ok && new1b != old1b) ok = rtl2832WriteRegExact(m_dev, 1, 0x1b, new1b);
                    if (ok) {
                        chipTouched = true;
                    } else {
                        rtl2832WriteRegExact(m_dev, 1, 0x19, old19);
                        rtl2832WriteRegExact(m_dev, 1, 0x1a, old1a);
                        rtl2832WriteRegExact(m_dev, 1, 0x1b, old1b);
                        qWarning("RTLSDRThread::applySettings: RTL2832 IF NCO write failed; rolled back");
                    }
                }
            }
        }

        if (!loopOwnsIfAgc) {
            const QString manKey = QStringLiteral("if_agc_man");
            const QString hiKey = QStringLiteral("if_agc_man_hi");
            const QString loKey = QStringLiteral("if_agc_man_lo");
            auto keyChanged = [&](const QString &key) -> bool {
                if (!newMap.contains(key)) return false;
                return force || !oldMap.contains(key) || oldMap.value(key) != newMap.value(key);
            };
            const bool changed = swAgcStopping || keyChanged(manKey) || keyChanged(hiKey) || keyChanged(loKey);
            if (changed) {
                uint8_t curH = 0, curL = 0;
                if (!rtl2832ReadReg(m_dev, 1, 0x0C, &curH) || !rtl2832ReadReg(m_dev, 1, 0x0D, &curL)) {
                    qWarning("RTLSDRThread::applySettings: could not read IF_AGC_MAN state");
                } else {
                    const int curCode = ((int) (curH & 0x3f) << 8) | curL;
                    const int curWord = (curCode & 0x2000) ? (curCode - 0x4000) : curCode;
                    int targetWord = curWord;
                    if (newMap.contains(hiKey) && newMap.contains(loKey)) {
                        const int hi = qBound(0, newMap.value(hiKey), 63);
                        const int lo = qBound(0, newMap.value(loKey), 255);
                        int raw = (hi << 8) | lo;
                        if (raw & 0x2000) raw -= 0x4000;
                        targetWord = raw;
                    } else if (newMap.contains(hiKey)) {
                        const int hi = qBound(0, newMap.value(hiKey), 63);
                        int raw = (hi << 8) | (curCode & 0xff);
                        if (raw & 0x2000) raw -= 0x4000;
                        targetWord = raw;
                    } else if (newMap.contains(loKey)) {
                        const int lo = qBound(0, newMap.value(loKey), 255);
                        int raw = (curCode & 0x3f00) | lo;
                        if (raw & 0x2000) raw -= 0x4000;
                        targetWord = raw;
                    }
                    targetWord = r82xxClampIfAgcRaw(targetWord);
                    const bool curEnabled = (curH & 0x40) != 0;
                    const bool targetEnabled = newMap.contains(manKey)
                            ? (newMap.value(manKey) != 0) : curEnabled;
                    uint8_t outHi = 0, outLo = 0;
                    if (rtl2832SetIfAgcWord(m_dev, targetWord, targetEnabled, &outHi, &outLo)) {
                        const int enc = targetWord & 0x3fff;
                        for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
                            const QString key = QString::fromLatin1(kRtl2832AgcFields[f].key);
                            if (key == manKey) m_rtlAgcVal[f].store(targetEnabled ? 1 : 0);
                            else if (key == hiKey) m_rtlAgcVal[f].store((enc >> 8) & 0x3f);
                            else if (key == loKey) m_rtlAgcVal[f].store(enc & 0xff);
                        }
                        m_p1_0c.store((int) outHi);
                        m_pinWordActual.store(targetWord);
                        if (targetEnabled) {
                            m_agcIfVal.store(targetWord);
                        }
                        chipTouched = true;
                    } else {
                        qWarning("RTLSDRThread::applySettings: IF_AGC_MAN write failed");
                    }
                }
            }
        }
    }

    if (controlFaulted()) {
        qWarning("RTLSDRThread::applySettings: control link faulted during settings apply");
        return false;
    }
    if (rawOk && (settingsKeys.contains("firProfile") || settingsKeys.contains("firTaps") || force)) {
        int custom[RtlSdrFir::kTapCount];
        const int *taps = RtlSdrFir::kDefaultTaps;
        if (settings.m_firProfile == 1) {
            taps = RtlSdrFir::kWideTaps;
        } else if (settings.m_firProfile == 2) {
            if (RtlSdrFir::parseTapsExact(settings.m_firTaps, custom)) {
                taps = custom;
            } else {
                qWarning("RTLSDRThread::applySettings: invalid custom FIR taps, using default");
                taps = RtlSdrFir::kDefaultTaps;
            }
        }
        if (!writeFirTaps(taps)) {
            qWarning("RTLSDRThread::applySettings: FIR tap write failed");
        }
        readFirTaps();
    }

    m_swAgcTargetTenths.store(qBound(-600, settings.m_swAgcTargetTenths, 0));
    m_swAgcProfile.store(qBound(0, settings.m_swAgcProfile, 255));
    if (settingsKeys.contains("swAgc") || settingsKeys.contains("agcMode")
            || settingsKeys.contains("swAgcProfile") || force) {
        m_adsbRssiResetRequested.store(true);
    }
    {
        QString profileStore = settings.m_swAgcProfiles;
        if (profileStore.trimmed().isEmpty()) {
            profileStore = RtlSdrSwAgcProfileStore::loadFile();
        }
        RtlSdrSwAgcCustomProfile custom = RtlSdrSwAgcProfileStore::resolve(
                qBound(0, settings.m_swAgcProfile, 255),
                profileStore, settings.m_swAgcCustom);
        // The selected profile owns both targets: rmsTargetDb for the RMS sensor and
        // targetPeakDb for the peak sensor. swAgcTarget mirrors the RMS target for legacy
        // WebAPI readers.
        m_swAgcTargetTenths.store(qBound(-600, (int) std::lround(custom.rmsTargetDb * 10.0), 0));
        m_customSwAgcMode.store(custom.mode);
        m_customSwAgcRmsTargetDb.store((float) custom.rmsTargetDb);
        m_customSwAgcRmsTauMs.store((float) custom.rmsTauMs);
        m_customSwAgcAttackTauMs.store((float) custom.attackTauMs);
        m_customSwAgcReleaseTauMs.store((float) custom.releaseTauMs);
        m_customSwAgcDeadbandDb.store((float) custom.deadbandDb);
        m_customSwAgcMaxStepDb.store((float) custom.maxStepDb);
        m_customSwAgcClipBackoffDb.store((float) custom.clipBackoffDb);
        m_customSwAgcClipThresholdPct.store((float) custom.clipThresholdPct);
        m_customSwAgcPeakGuardDb.store((float) custom.peakGuardDb);
        m_customSwAgcTargetPeakDb.store((float) custom.targetPeakDb);
        m_customSwAgcPeakDecayPerStepDb.store((float) custom.peakDecayPerStepDb);
        m_customSwAgcMaxRiseStepDb.store((float) custom.maxRiseStepDb);
        m_customSwAgcRiseGain.store((float) custom.riseGain);
        m_customSwAgcHoldoffSteps.store(custom.holdoffSteps);
    }
    m_gainDistribution.store(qBound((int) RTL_SDR_GAIN_DIST_AUTO,
                                    settings.m_gainDistribution, (int) RTL_SDR_GAIN_DIST_COUNT - 1));

    if (tunerReinitialized && rawTunerOk) {
        QThread::msleep(15);
    }
    if (rawTunerOk && (settingsKeys.contains("swAgc") || settingsKeys.contains("agcMode")
                  || settingsKeys.contains("swAgcProfile") || settingsKeys.contains("swAgcCustom")
                  || settingsKeys.contains("swAgcProfiles")
                  || force || tunerReinitialized || (settingsKeys.contains("agc") && settings.m_agc))) {
        m_centerTimer.stop();
        adsbAgcStop();
        if (swAgcOn) {
            // Software AGC ON: its 14-bit output drives the VGA input. The pin is connected
            // only after swAgcStart() has loaded a safe word into the RTL2832U.
            if (!m_swAgcActive.load()) {
                if (swAgcStart()) {
                    chipTouched = true;
                } else {
                    qWarning("RTLSDRThread::applySettings: could not start Software AGC");
                }
            } else {
                bool stagesRestored = true;
                if (tunerReinitialized) {
                    const int l = m_swAgcLnaTarget.load();
                    const int m = m_swAgcMixTarget.load();
                    const int w = r82xxClampIfAgcRaw(m_swAgcValue.load());
                    if (swAgcApplyStages(l, m, w, false)) {
                        m_swAgcLnaApplied.store(l);
                        m_swAgcMixApplied.store(m);
                        m_swAgcApplied.store(w);
                        m_agcIfVal.store(w);
                        m_swAgcDriven.store(w);
                    } else {
                        stagesRestored = false;
                    }
                }
                if (stagesRestored
                        && rtl2832EnsureSafeIfAgcDrive(m_dev, &ifAgcDriveChanged)
                        && r82xxWriteField(m_dev, 0x0c, 0x10, 0x10)) {
                    chipTouched = true;
                } else {
                    qWarning("RTLSDRThread::applySettings: could not restore Software AGC pin mode");
                }
            }
        } else if (m_swAgcActive.load()) {
            // Software AGC OFF: the manual LNA/MIX/VGA registers were restored above while
            // swAgcStopping was true. Only stop the loop here.
            swAgcStop(true);
        }
    }
    if (settingsKeys.contains("deStart")) {
        if (!m_deRunning.load()) deStart();
    }
    if (settingsKeys.contains("deStop")) {
        deStop(true);
    }

    const bool directModeTransition = directSamplingChanged || leavingDirectSampling;
    if (rawTunerOk && !controlFaulted() && !directModeTransition && (chipTouched || force
        || settingsKeys.contains("rfBandwidth")
        || settingsKeys.contains("centerFrequency")
        || settingsKeys.contains("devSampleRate")
        || settingsKeys.contains("loPpmCorrection")
        || settingsKeys.contains("noModMode"))) {
        readChipRegisters();
    }
    // The 30-field RTL2832U AGC readback is only needed when a field changed (the field
    // writers update their cache entry directly) or when a driver call changed the demodulator
    // state. Re-reading every field on each slider tick added ~30 USB transfers per update.
    // Do not run it immediately after a DS transition: that would stack another ~34 control
    // transfers onto the R820T exit/init, bandwidth and raw-restore burst. Read it once the
    // control link has had time to settle instead.
    if (rawTunerOk && !controlFaulted() && !directModeTransition
            && (force || ifAgcDriveChanged || settingsKeys.contains("agc")
                || settingsKeys.contains("noModMode") || settingsKeys.contains("devSampleRate"))) {
        readRtl2832AgcRegisters();
    } else if (rawTunerOk && !controlFaulted() && directModeTransition && !settings.m_noModMode) {
        QTimer::singleShot(300, m_controlContext, [this]() {
            if (!m_stopping.load() && !controlFaulted() && !m_directSamplingActive.load()) {
                readChipRegisters();
                readRtl2832AgcRegisters();
            }
        });
    }

    // When a hardware LNA/MIX AGC is switched while SAGC is running, immediately re-check the
    // chip and reassert SAGC's manual stages. Switching a hardware AGC off exposes the stale
    // manual index bits left in R05/R07; without this the SAGC target would not reach the chip
    // until the gain slider changed it.
    if (rawTunerOk && !controlFaulted() && m_swAgcActive.load()
            && (settingsKeys.contains("lnaGainMode") || settingsKeys.contains("mixGainMode") || force)) {
        const int l = m_swAgcLnaTarget.load();
        const int m = m_swAgcMixTarget.load();
        const int w = r82xxClampIfAgcRaw(m_swAgcValue.load());
        if (swAgcApplyStages(l, m, w, false)) {
            m_rawControlErrors.store(0);
            m_swAgcLnaApplied.store(l);
            m_swAgcMixApplied.store(m);
            m_swAgcApplied.store(w);
            m_agcIfVal.store(w);
            m_swAgcDriven.store(w);
        } else {
            m_rawControlErrors.fetch_add(1);
        }
    }

    if ((settingsKeys.contains("biasTee") && (settings.m_biasTee != m_settings.m_biasTee)) || force)
    {
        if (rtlsdr_set_bias_tee(m_dev, settings.m_biasTee ? 1 : 0) != 0) {
            qCritical("RTLSDRThread::applySettings: rtlsdr_set_bias_tee() failed");
        } else {
            qDebug("RTLSDRThread::applySettings: rtlsdr_set_bias_tee() to %d", settings.m_biasTee ? 1 : 0);
        }
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }

    // Never record a driver setting that did not reach the hardware. Keeping the previous
    // value means the next settings message retries the change instead of assuming it is
    // already active, and WebAPI/GUI readback matches the tuner.
    QStringList failedKeys;
    if (!sampleRateOk) {
        m_settings.m_devSampleRate = previousSettings.m_devSampleRate;
        m_settings.m_lowSampleRate = previousSettings.m_lowSampleRate;
        failedKeys << "devSampleRate" << "lowSampleRate";
    }
    if (!rfBandwidthOk) {
        m_settings.m_rfBandwidth = previousSettings.m_rfBandwidth;
        failedKeys << "rfBandwidth";
    }
    if (!centerFrequencyOk) {
        m_settings.m_centerFrequency = previousSettings.m_centerFrequency;
        m_settings.m_fcPos = previousSettings.m_fcPos;
        m_settings.m_log2Decim = previousSettings.m_log2Decim;
        m_settings.m_transverterMode = previousSettings.m_transverterMode;
        m_settings.m_transverterDeltaFrequency = previousSettings.m_transverterDeltaFrequency;
        failedKeys << "centerFrequency" << "fcPos" << "log2Decim"
                   << "transverterMode" << "transverterDeltaFrequency";
    }
    if (!ppmOk) {
        m_settings.m_loPpmCorrection = previousSettings.m_loPpmCorrection;
        failedKeys << "loPpmCorrection";
    }
    if (!force && !failedKeys.isEmpty()) {
        notifySettingsRollback(settings, m_settings, failedKeys);
    }
    updateFreqError();
    if (swAgcOn && swAgcProfileIsClipGuard(settings.m_swAgcProfile)
            && (settingsKeys.contains("swAgcProfile") || settingsKeys.contains("swAgcCustom")
                || settingsKeys.contains("swAgcProfiles")
                || settingsKeys.contains("swAgc") || force)) {
        // Peak/clip guard starts from the current gain (no jump); reset its peak tracker on
        // (re)selection or when the custom parameters change so it re-tracks headroom.
        m_adsbClipGuard.reset();
    }

    return true;
}
