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
#include "rtlsdrcalibration.h"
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
    // The local dB-per-percent slope of the percentage-tandem ladder varies with position
    // (the VGA curve is steeper in the middle), so the loop normalizes its step by the local
    // slope. With a 0.05 dB deadband the integral time constants must stay long (400/550 ms)
    // relative to the ~100-150 ms write/measure path or the loop hunts; the old 0.5 dB deadband
    // hid this by freezing the output, which also made tenths target changes do nothing.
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
    // stays at max gain and only backs off on clipping/near-full-scale peaks, with slow recovery.
    {50.0f,   200.0f,  400.0f,  0.0f,  2.0f, 2.0f}
};
static const int kSwAgcProfileCount = (int) (sizeof(kSwAgcProfiles) / sizeof(kSwAgcProfiles[0]));

static const SwAgcProfile& swAgcProfileFor(int idx)
{
    if (idx < 0 || idx >= kSwAgcProfileCount) idx = 0;
    return kSwAgcProfiles[idx];
}

// RTL2832U 32-tap symmetric baseband FIR (16 unique taps, outer to inner) running at 28.8 MHz.
// Default is librtlsdr's DAB/FM set; Wide flat trades some stopband at 2 MHz for a flatter
// passband to ~1.05 MHz and deeper rejection beyond 2.2 MHz (sum 2048, ±0.9 dB to 1.05 MHz).
RTLSDRThread::RTLSDRThread(rtlsdr_dev_t* dev, SampleSinkFifo* sampleFifo, ReplayBuffer<quint8> *replayBuffer, const RTLSDRSettings& settings, QObject* parent) :
	QThread(parent),
	m_running(false),
	m_dev(dev),
	m_convertBuffer(FCD_BLOCKSIZE),
	m_sampleFifo(sampleFifo),
	m_replayBuffer(replayBuffer)
{
    setObjectName("RTLSDR");
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        m_rtlAgcVal[f].store(-1);
    }
    for (int i = 0; i < RtlSdrFir::kTapCount; i++) {
        m_firTaps[i].store(RtlSdrFir::kInvalidTap);
    }

    // Keep all USB control-plane work off the DSP engine thread (which consumes the sample
    // FIFO) and off the librtlsdr read-loop thread (where control transfers do not land).
    m_controlThread = new QThread();
    m_controlThread->setObjectName("RTLSDRControl");
    m_controlContext = new QObject();
    m_controlContext->moveToThread(m_controlThread);
    m_deTimer.moveToThread(m_controlThread);
    m_calTimer.moveToThread(m_controlThread);
    m_centerTimer.moveToThread(m_controlThread);
    m_adsbAgcTimer.moveToThread(m_controlThread);
    m_agcProbeTimer.moveToThread(m_controlThread);
    m_controlThread->start();

    connect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, m_controlContext, [this]() { handleInputMessages(); });
    m_deTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_deTimer, &QTimer::timeout, m_controlContext, [this]() { deTick(); });
    m_calTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_calTimer, &QTimer::timeout, m_controlContext, [this]() { calTick(); });
    connect(&m_centerTimer, &QTimer::timeout, m_controlContext, [this]() { centerTick(); });
    connect(&m_adsbAgcTimer, &QTimer::timeout, m_controlContext, [this]() { adsbAgcTick(); });
    m_agcProbeTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_agcProbeTimer, &QTimer::timeout, m_controlContext, [this]() { agcProbeTick(); });

    // Initial settings already include USB register writes; run them in the control thread.
    QMetaObject::invokeMethod(m_controlContext, [this, settings]() {
        applySettings(settings, QStringList(), true);
    }, Qt::BlockingQueuedConnection);
}

RTLSDRThread::~RTLSDRThread()
{
    qDebug() << "RTLSDRThread::~RTLSDRThread";
    if (m_running) {
        stopWork();
    }
    if (m_controlThread) {
        auto stopTimers = [this]() {
            m_deTimer.stop();
            m_calTimer.stop();
            m_centerTimer.stop();
            m_adsbAgcTimer.stop();
            m_agcProbeTimer.stop();
        };
        if (m_controlContext && m_controlThread->isRunning()) {
            if (QThread::currentThread() == m_controlThread) {
                stopTimers();
            } else {
                QMetaObject::invokeMethod(m_controlContext, stopTimers, Qt::BlockingQueuedConnection);
            }
        }
        m_controlThread->quit();
        m_controlThread->wait();
        delete m_controlContext;
        m_controlContext = nullptr;
        delete m_controlThread;
        m_controlThread = nullptr;
    }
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
    m_deRunning.store(false);   // a run cannot continue without samples
    m_calRunning.store(false);
    auto stopTimers = [this]() {
        m_deTimer.stop();
        m_calTimer.stop();
        m_centerTimer.stop();
        m_agcProbeTimer.stop();
        adsbAgcStop();
    };
    if (m_controlThread && m_controlContext && m_controlThread->isRunning()) {
        if (QThread::currentThread() == m_controlThread) {
            stopTimers();
        } else {
            QMetaObject::invokeMethod(m_controlContext, stopTimers, Qt::BlockingQueuedConnection);
        }
    } else {
        stopTimers();
    }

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

    m_running = false;
}

//  Decimate according to specified log2 (ex: log2=4 => decim=16)
//  Len is total samples (i.e. one I and Q pair will have len=2)
void RTLSDRThread::callbackIQ(const quint8* inBuf, qint32 len)
{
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
typedef int (*Rtl2832ReadRegFn)(rtlsdr_dev_t *, uint8_t, uint16_t, uint8_t *);
typedef int (*Rtl2832WriteRegFn)(rtlsdr_dev_t *, uint8_t, uint16_t, uint8_t);

struct R82xxRawApi
{
    R82xxReadBlockFn    readBlock;
    R82xxWriteRegForcedFn writeRegForced;
    Rtl2832ReadRegFn    rtl2832Read;
    Rtl2832WriteRegFn   rtl2832Write;

    R82xxRawApi()
        : readBlock(nullptr),
          writeRegForced(nullptr),
          rtl2832Read(nullptr),
          rtl2832Write(nullptr)
    {
        readBlock      = (R82xxReadBlockFn) resolve("rtlsdr_r82xx_read_block");
        writeRegForced = (R82xxWriteRegForcedFn) resolve("rtlsdr_r82xx_write_reg_forced");
        rtl2832Read    = (Rtl2832ReadRegFn) resolve("rtlsdr_rtl2832_read_reg");
        rtl2832Write   = (Rtl2832WriteRegFn) resolve("rtlsdr_rtl2832_write_reg");
    }

    bool available() const
    {
        return readBlock && writeRegForced && rtl2832Read && rtl2832Write;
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
    if (!api.readBlock) {
        return false;
    }
    for (int attempt = 0; attempt < 5; attempt++) {
        if (api.readBlock(dev, 0, block, 16) == 0) {
            return true;
        }
        if (attempt < 4) QThread::msleep(1u << attempt);   // 1, 2, 4, 8 ms
    }
    return false;
}

static bool r82xxWriteForced(rtlsdr_dev_t *dev, uint8_t reg, uint8_t val)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.writeRegForced) {
        return false;
    }
    for (int attempt = 0; attempt < 4; attempt++) {
        if (api.writeRegForced(dev, reg, val) == 0) {
            return true;
        }
        if (attempt < 3) QThread::msleep(1u << attempt);
    }
    return false;
}

// Demodulator register access goes over the same USB bridge and fails occasionally at high
// sample rates too; retry briefly so a control write is not lost.
static bool rtl2832ReadReg(rtlsdr_dev_t *dev, int page, int reg, uint8_t *val)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.rtl2832Read) {
        return false;
    }
    for (int attempt = 0; attempt < 4; attempt++) {
        if (api.rtl2832Read(dev, (uint8_t) page, (uint16_t) reg, val) == 0) {
            return true;
        }
        if (attempt < 3) QThread::msleep(1u << attempt);
    }
    return false;
}

static bool rtl2832WriteReg(rtlsdr_dev_t *dev, int page, int reg, uint8_t val)
{
    R82xxRawApi &api = r82xxRawApi();
    if (!api.rtl2832Write) {
        return false;
    }
    for (int attempt = 0; attempt < 4; attempt++) {
        if (api.rtl2832Write(dev, (uint8_t) page, (uint16_t) reg, val) == 0) {
            return true;
        }
        if (attempt < 3) QThread::msleep(1u << attempt);
    }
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
    for (int attempt = 0; attempt < 3 && !verified; attempt++) {
        bool writesOk = true;
        for (int i = 0; i < count; i++) {
            if (current[writes[i].reg] != writes[i].val) {
                if (!r82xxWriteForced(dev, writes[i].reg, writes[i].val)) {
                    writesOk = false;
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
        if (!verified && attempt < 2) {
            QThread::msleep(2u << attempt);
        }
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
    for (int attempt = 0; attempt < 3 && !verified; attempt++) {
        if (rtl2832WriteReg(dev, page, reg, val)) {
            uint8_t got = 0;
            if (rtl2832ReadReg(dev, page, reg, &got) && got == val) {
                verified = true;
                break;
            }
        }
        if (attempt < 2) {
            QThread::msleep(2u << attempt);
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

    for (int attempt = 0; attempt < 3; attempt++) {
        uint8_t current = 0;
        if (!rtl2832ReadReg(dev, page, reg, &current)) {
            if (attempt < 2) QThread::msleep(2u << attempt);
            continue;
        }
        const uint8_t want = (uint8_t) ((current & ~mask) | bits);
        if (current == want) {
            return true;
        }
        if (rtl2832WriteRegExact(dev, page, reg, want)) {
            return true;
        }
        if (attempt < 2) QThread::msleep(2u << attempt);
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

void RTLSDRThread::accumulateLevel(const quint8 *inBuf, qint32 len)
{
    if (len <= 0) {
        return;
    }

    // Peak and clipping of the raw samples, before conversion. A byte at 0 or 255 is railed:
    // the converter is overloaded, which is what a gain set too high actually looks like.
    int peak = 0;
    qint32 clipped = 0;
    double sumSq = 0.0;

    for (qint32 i = 0; i < len; i++)
    {
        quint8 v = inBuf[i];
        int d = 127 - (int) v;

        if (d < 0) {
            d = -d;
        }
        if (d > peak) {
            peak = d;
        }
        sumSq += (double) d * (double) d;
        if ((v == 0) || (v == 255)) {
            clipped++;
        }
    }

    const double rms = std::sqrt(sumSq / (double) len);
    const float peakDb = peak > 0 ? 20.0f * std::log10((float) peak / 127.0f) : -120.0f;
    const float rmsDb = rms > 0.0 ? 20.0f * std::log10((float) (rms / 127.0)) : -120.0f;
    const float clipPct = 100.0f * (float) clipped / (float) len;

    m_peakDbfs.store(peakDb);
    m_rmsDbfs.store(rmsDb);
    m_clipPercent.store(clipPct);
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
    m_windowBlockPeak = std::max(m_windowBlockPeak, peak);
    m_windowSumSq += sumSq;
    m_windowSamples += len;
    m_windowClipped += clipped;
    const qint64 fastWindowBytes = 2LL * (qint64) rate * kWindowMs / 1000;
    if (m_windowSamples >= fastWindowBytes)
    {
        const double winRms = m_windowSamples > 0 ? std::sqrt(m_windowSumSq / (double) m_windowSamples) : 0.0;
        const float winPeakDb = m_windowBlockPeak > 0 ? 20.0f * std::log10((float) m_windowBlockPeak / 127.0f) : -120.0f;
        const float winRmsDb = winRms > 0.0 ? 20.0f * std::log10((float) (winRms / 127.0)) : -120.0f;
        const float winClipPct = 100.0f * (float) m_windowClipped / (float) m_windowSamples;
        m_windowPeakDbfs.store(winPeakDb);
        m_windowRmsDbfs.store(winRmsDb);
        m_windowClipPercent.store(winClipPct);
        m_windowSeq.fetch_add(1, std::memory_order_relaxed);
        m_windowBlockPeak = 0;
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
        const SwAgcProfile &prof = swAgcProfileFor(m_swAgcProfile.load());
        const float alpha = qBound(0.001f, 1.0f - (float) std::exp(-(float) blockMs / std::max(1.0f, prof.rmsTauMs)), 1.0f);
        m_swAgcRmsSmooth = (m_swAgcRmsSmooth < -110.0f)
                ? rmsDb
                : m_swAgcRmsSmooth + alpha * (rmsDb - m_swAgcRmsSmooth);
        if (++m_swAgcBlocks >= blocksPerStep) {
            m_swAgcBlocks = 0;
            swAgcStep(rmsDb, clipPct, peakDb);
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
        if (m_deStartRequested.exchange(false) && !m_deRunning.load()) {
            deStart();
        }
    }, Qt::QueuedConnection);
}

void RTLSDRThread::requestDeStop()
{
    m_deStopRequested.store(true);
    QMetaObject::invokeMethod(m_controlContext, [this]() {
        if (m_deStopRequested.exchange(false) && m_deRunning.load()) {
            deStop(true);
        }
    }, Qt::QueuedConnection);
}

void RTLSDRThread::deStart()
{
    if (m_deRunning.load() || m_calRunning.load() || !r82xxRawApi().available()) {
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

// ---- per-device VGA calibration --------------------------------------------------------
// Three RF-gain segments keep the full signed 14-bit VGA range clear of clipping and floor:
//   0: LNA15/MIX14  -8192..-500    (low/mid words; stop at first clipped word)
//   1: LNA8/MIX0    -2500..8191    (mid/high words; stop at first clipped word)
//   2: LNA4/MIX0     500..8191    (top words; stop at first clipped word)
// Every point gets a 250 ms settle plus an 800 ms dwell (> one complete 500 ms window) and is
// accepted only with clip == 0 and peak <= -1 dBFS. Segments are stitched by the median offset
// at the highest-SNR overlap words, and the RF-gain step must produce the same offset (within
// 2 dB) at every overlap word; otherwise the signal faded during the sweep or the low-gain
// overlap is noise-floor dominated and the run is rejected. The result is anchored at the
// bottom plateau = 0 dB; the top plateau becomes the measured span (about 50 dB on the
// reference unit). Failing to cover either plateau, an inconsistent overlap, or an implausible
// span fails the run without replacing the active curve.
static const int kCalStageVgaWordMin = -5000; // stage sweeps must stay off the VGA plateaus
static const int kCalStageVgaWordMax = 5500;
static const float kCalStageTargetDb = -25.0f;
static const float kCalStageToleranceDb = 5.0f;
static const int kCalHiWords[] = {
    -8192, -7500, -7000, -6500, -6000, -5500, -5000, -4500, -4000, -3500, -3000, -2500,
    -2000, -1500, -1000, -500, 0, 500, 1000, 1500, 2000, 2500, 3000, 3500, 4000, 4220,
    4500, 5000, 5500, 6000, 6500, 7000, 7500, 8191
};
static const int kCalMidWords[] = {
    -2500, -2000, -1500, -1000, -500, 0, 500, 1000, 1500, 2000, 2500, 3000, 3500, 4000,
    4220, 4500, 5000, 6000, 7000, 8191
};
static const int kCalLowWords[] = {
    500, 1000, 1500, 2000, 2500, 3000, 3500, 4000, 4220, 4500, 5000, 5500, 6000, 6500,
    7000, 7500, 8191
};

static void calSegmentInfo(int segment, const int **words, int *count, int *lna, int *mix)
{
    if (segment == 0) {
        *words = kCalHiWords;
        *count = (int) (sizeof(kCalHiWords) / sizeof(kCalHiWords[0]));
        *lna = 15; *mix = 14;
    } else if (segment == 1) {
        *words = kCalMidWords;
        *count = (int) (sizeof(kCalMidWords) / sizeof(kCalMidWords[0]));
        *lna = 8; *mix = 0;
    } else {
        *words = kCalLowWords;
        *count = (int) (sizeof(kCalLowWords) / sizeof(kCalLowWords[0]));
        *lna = 4; *mix = 0;
    }
}

QString RTLSDRThread::calMessage() const
{
    QMutexLocker locker(&m_calMsgMutex);
    return m_calMessage;
}

void RTLSDRThread::setCalMessage(const QString &msg)
{
    QMutexLocker locker(&m_calMsgMutex);
    m_calMessage = msg;
}

void RTLSDRThread::requestCalStart()
{
    m_calStartRequested.store(true);
    QMetaObject::invokeMethod(m_controlContext, [this]() {
        if (m_calStartRequested.exchange(false) && !m_calRunning.load() && !m_deRunning.load()) {
            calStart();
        }
    }, Qt::QueuedConnection);
}

void RTLSDRThread::requestCalStop()
{
    m_calStopRequested.store(true);
    QMetaObject::invokeMethod(m_controlContext, [this]() {
        if (m_calStopRequested.exchange(false) && m_calRunning.load()) {
            calStop(true);
        }
    }, Qt::QueuedConnection);
}

bool RTLSDRThread::calApplySegmentWord()
{
    const int *words = nullptr;
    int count = 0, lna = 0, mix = 0;
    calSegmentInfo(m_calSegment, &words, &count, &lna, &mix);
    if (m_calIndex < 0 || m_calIndex >= count) return false;
    const int word = words[m_calIndex];

    const uint8_t r05 = (uint8_t) ((m_calOrig05 & ~0x1fu) | 0x10u | (lna & 0x0f));
    const uint8_t r07 = (uint8_t) ((m_calOrig07 & ~0x1fu) | (mix & 0x0f));
    const uint8_t r0c = (uint8_t) ((m_calOrig0c & ~0x1fu) | 0x10u); // VAGC pin mode
    const R82xxRegValue writes[3] = { { 0x05, r05 }, { 0x07, r07 }, { 0x0c, r0c } };
    bool ok = r82xxApplyRegs(m_dev, writes, 3);
    if (ok) {
        m_reg05.store(r05);
        m_reg07.store(r07);
        m_reg0c.store(r0c);
    }
    const bool wordOk = swAgcApplyValue(word);
    if (wordOk) {
        m_agcIfVal.store(word);
    }
    m_calApplyOk = ok && wordOk;
    if (!m_calApplyOk) {
        qWarning("RTLSDRThread::calApplySegmentWord: failed at segment %d word %d", m_calSegment, word);
    }
    return m_calApplyOk;
}

void RTLSDRThread::calStart()
{
    if (m_calRunning.load() || m_deRunning.load() || !r82xxRawApi().available()) {
        return;
    }

    m_calRestoreSwAgc = m_settings.m_swAgc;
    m_calOrigDagc = m_settings.m_agc;

    uint8_t block[16];
    m_calOrigValid = r82xxReadBlock(m_dev, block);
    if (m_calOrigValid) {
        m_calOrig05 = block[0x05];
        m_calOrig07 = block[0x07];
        m_calOrig0c = block[0x0c];
    } else {
        m_calOrig05 = (uint8_t) (0x90u | (m_settings.m_lnaGain & 0x0f));
        m_calOrig07 = (uint8_t) ((m_settings.m_mixGainMode ? 0x10u : 0x00u) | (m_settings.m_mixGain & 0x0f));
        m_calOrig0c = (uint8_t) ((m_settings.m_vgaMode ? 0x10u : 0x00u) | (m_settings.m_vgaCode & 0x0f));
    }

    uint8_t h = 0, l = 0;
    m_calOrigIfAgcValid = rtl2832ReadReg(m_dev, 1, 0x0C, &h) && rtl2832ReadReg(m_dev, 1, 0x0D, &l);
    if (m_calOrigIfAgcValid) {
        int code = ((int) (h & 0x3f) << 8) | l;
        if (code & 0x2000) code -= 0x4000;
        m_calOrigIfAgcWord = code;
        m_calOrigIfAgcEnabled = (h & 0x40) != 0;
    }

    if (m_swAgcActive.load()) {
        swAgcStop(false);
    }
    if (m_calOrigDagc) {
        rtlsdr_set_agc_mode(m_dev, 0); // calibration measures the analog chain, not DAGC
    }

    m_calCounts[0] = m_calCounts[1] = m_calCounts[2] = 0;
    m_calRows.clear();
    m_calStageRows.clear();
    for (int i = 0; i < 16; i++) {
        m_calLnaResult[i] = 0.0f;
        m_calMixResult[i] = 0.0f;
    }
    m_calPhase = 0;
    m_calSegment = 0;
    m_calIndex = 0;
    m_calDwellState = 0;
    m_calApplyOk = true;
    m_calStopRequested.store(false);
    m_calRan.store(false);
    m_calOk.store(false);
    m_calTotal.store((int) (sizeof(kCalHiWords) / sizeof(kCalHiWords[0]))
                     + (int) (sizeof(kCalMidWords) / sizeof(kCalMidWords[0]))
                     + (int) (sizeof(kCalLowWords) / sizeof(kCalLowWords[0]))
                     + 32); // 16 LNA + 16 MIX points
    m_calProgress.store(0);
    setCalMessage(QStringLiteral("calibrating VGA"));
    m_calRunning.store(true);

    if (!calApplySegmentWord()) {
        setCalMessage(QStringLiteral("calibration failed: cannot write R820T/RTL2832U registers"));
        calStop(true);
        return;
    }
    m_calClock.restart();
    m_calTimer.start(20);
}

void RTLSDRThread::calNextPoint(bool valid)
{
    const int *words = nullptr;
    int count = 0, lna = 0, mix = 0;
    calSegmentInfo(m_calSegment, &words, &count, &lna, &mix);
    (void) words;
    (void) lna;
    (void) mix;

    if (valid && m_calIndex + 1 < count && m_calCounts[m_calSegment] < kCalMaxWordsPerSeg) {
        m_calIndex++;
        if (!calApplySegmentWord()) {
            setCalMessage(QStringLiteral("calibration failed: register write failed during sweep"));
            calStop(true);
            return;
        }
        m_calDwellState = 0;
        m_calClock.restart();
        return;
    }

    // Move to the next RF segment (an early clipped point ends the current segment).
    while (++m_calSegment < 3) {
        m_calIndex = 0;
        m_calDwellState = 0;
        if (!calApplySegmentWord()) {
            setCalMessage(QStringLiteral("calibration failed: register write failed during sweep"));
            calStop(true);
            return;
        }
        m_calClock.restart();
        return;
    }

    m_calTimer.stop();
    calFinalize();
}

void RTLSDRThread::calTick()
{
    if (!m_calRunning.load()) {
        m_calTimer.stop();
        return;
    }
    if (m_calStopRequested.exchange(false)) {
        setCalMessage(QStringLiteral("calibration stopped"));
        calStop(true);
        return;
    }
    if (!m_calApplyOk) {
        setCalMessage(QStringLiteral("calibration failed: register write failed"));
        calStop(true);
        return;
    }
    if (m_calPhase != 0) {
        calStageTick();
        return;
    }

    if (m_calDwellState == 0) {
        if (m_calClock.elapsed() < 250) return;
        m_calDwellState = 1;
        m_calClock.restart();
        return;
    }
    if (m_calClock.elapsed() < 800) return;

    const int *words = nullptr;
    int count = 0, lna = 0, mix = 0;
    calSegmentInfo(m_calSegment, &words, &count, &lna, &mix);
    (void) lna; (void) mix;
    const int word = words[m_calIndex];
    const float level = m_windowRmsDbfs.load();
    const float peak = m_windowPeakDbfs.load();
    const float clip = m_windowClipPercent.load();
    const bool valid = m_calApplyOk && std::isfinite(level) && level > -119.9f
                    && clip <= 0.0f && peak <= -1.0f;

    CalRow row;
    row.segment = m_calSegment;
    row.word = word;
    row.levelDb = level;
    row.peakDb = peak;
    row.clipPct = clip;
    row.valid = valid;
    m_calRows.append(row);
    if (valid && m_calCounts[m_calSegment] < kCalMaxWordsPerSeg) {
        const int n = m_calCounts[m_calSegment]++;
        m_calWords[m_calSegment][n] = word;
        m_calLevel[m_calSegment][n] = level;
    }
    m_calProgress.fetch_add(1);
    qDebug("RTLSDRThread::calTick seg %d word %d level %.2f peak %.2f clip %.3f valid %d",
           m_calSegment, word, level, peak, clip, valid ? 1 : 0);
    calNextPoint(valid);
}

void RTLSDRThread::calFinalize()
{
    QMap<int, float> segMaps[3];
    for (int s = 0; s < 3; s++) {
        for (int i = 0; i < m_calCounts[s]; i++) {
            segMaps[s].insert(m_calWords[s][i], m_calLevel[s][i]);
        }
    }

    auto overlapOffset = [&](const QMap<int, float> &highGain, const QMap<int, float> &lowGain,
                             bool *ok, float *spreadDb, QString *why) -> float {
        QVector<QPair<float, float>> pts; // (lowGain level, high-low difference)
        for (auto it = lowGain.constBegin(); it != lowGain.constEnd(); ++it) {
            if (highGain.contains(it.key())) {
                pts.append(qMakePair(it.value(), highGain.value(it.key()) - it.value()));
            }
        }
        if (pts.size() < 2) {
            *ok = false;
            *why = QStringLiteral("fewer than 2 common words");
            return 0.0f;
        }
        std::sort(pts.begin(), pts.end(), [](const QPair<float, float> &a, const QPair<float, float> &b) {
            return a.first > b.first;
        });
        const int n = qMin(5, (int) pts.size());
        QVector<float> diffs;
        for (int i = 0; i < n; i++) diffs.append(pts[i].second);
        std::sort(diffs.begin(), diffs.end());
        const float median = (n % 2) ? diffs[n / 2] : 0.5f * (diffs[n / 2 - 1] + diffs[n / 2]);
        float lo = pts[0].second;
        float hi = pts[0].second;
        for (int i = 1; i < pts.size(); i++) {
            lo = qMin(lo, pts[i].second);
            hi = qMax(hi, pts[i].second);
        }
        *spreadDb = hi - lo;
        // The RF-gain step between two segments must shift every overlap word by the same amount.
        // If the difference drifts with word, the signal faded during the sweep or the lower
        // words are dominated by the noise floor; stitching would bake that error into the curve.
        if (*spreadDb > 2.0f) {
            *ok = false;
            *why = QStringLiteral("segment differences vary by %1 dB across overlap (-%2/-%3)")
                .arg((double) *spreadDb, 0, 'f', 2)
                .arg(lo, 0, 'f', 1).arg(hi, 0, 'f', 1);
            return median;
        }
        *ok = true;
        return median;
    };

    auto fail = [&](const QString &why) {
        qWarning("RTLSDRThread::calFinalize: %s", why.toUtf8().constData());
        setCalMessage(QStringLiteral("calibration failed: ") + why);
        m_calOk.store(false);
        m_calTimer.stop();
        calStop(true);
    };

    if (segMaps[0].size() < 2 || segMaps[1].size() < 2) {
        fail(QStringLiteral("not enough valid points in high/mid RF segments"));
        return;
    }
    bool okHm = false;
    float spreadHm = 0.0f;
    QString whyHm;
    const float offHm = overlapOffset(segMaps[0], segMaps[1], &okHm, &spreadHm, &whyHm);
    if (!okHm) {
        fail(QStringLiteral("high/mid overlap inconsistent: %1 (station faded or was noise-floor dominated; retry on a stronger steady signal)").arg(whyHm));
        return;
    }
    bool okMl = false;
    float offMl = 0.0f;
    float spreadMl = 0.0f;
    QString whyMl;
    if (!segMaps[2].isEmpty()) {
        offMl = overlapOffset(segMaps[1], segMaps[2], &okMl, &spreadMl, &whyMl);
        if (!okMl) {
            fail(QStringLiteral("mid/low overlap inconsistent: %1 (station faded or was noise-floor dominated; retry on a stronger steady signal)").arg(whyMl));
            return;
        }
    }

    QMap<int, float> vals;
    for (auto it = segMaps[1].constBegin(); it != segMaps[1].constEnd(); ++it) {
        vals.insert(it.key(), it.value());
    }
    for (auto it = segMaps[0].constBegin(); it != segMaps[0].constEnd(); ++it) {
        vals.insert(it.key(), it.value() - offHm);
    }
    if (okMl) {
        for (auto it = segMaps[2].constBegin(); it != segMaps[2].constEnd(); ++it) {
            if (!vals.contains(it.key())) {
                vals.insert(it.key(), it.value() + offMl);
            }
        }
    }

    QVector<float> topVals, bottomVals;
    for (auto it = vals.constBegin(); it != vals.constEnd(); ++it) {
        if (it.key() >= 7000) topVals.append(it.value());
        if (it.key() <= -6000) bottomVals.append(it.value());
    }
    if (topVals.isEmpty()) {
        fail(QStringLiteral("top plateau not covered (signal too strong for all top-word segments)"));
        return;
    }
    if (bottomVals.isEmpty()) {
        fail(QStringLiteral("bottom plateau not covered (signal too weak or high-RF segment clipped)"));
        return;
    }
    auto mean = [](const QVector<float> &v) {
        double s = 0.0;
        for (float x : v) s += x;
        return (float) (s / v.size());
    };
    const float top = mean(topVals);
    const float bottom = mean(bottomVals);
    const float span = top - bottom;
    if (span < 35.0f || span > 65.0f) {
        fail(QStringLiteral("implausible measured VGA span %1 dB (expected 35..65 dB)").arg((double) span, 0, 'f', 2));
        return;
    }

    QVector<int> words;
    QVector<float> gains;
    float prevGain = 0.0f;
    for (auto it = vals.constBegin(); it != vals.constEnd(); ++it) {
        float g = qBound(0.0f, it.value() - bottom, span);
        if (g < prevGain) g = prevGain;
        prevGain = g;
        words.append(it.key());
        gains.append(g);
    }
    if (words.size() < 8) {
        fail(QStringLiteral("too few stitched points (%1)").arg(words.size()));
        return;
    }

    QJsonObject meta;
    meta.insert(QStringLiteral("frequencyHz"), (double) m_settings.m_centerFrequency);
    meta.insert(QStringLiteral("deviceSampleRate"), m_settings.m_devSampleRate);
    meta.insert(QStringLiteral("createdUtc"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    meta.insert(QStringLiteral("segments"), QStringLiteral("LNA15/MIX14, LNA8/MIX0, LNA4/MIX0"));
    meta.insert(QStringLiteral("topPlateauDb"), (double) top);
    meta.insert(QStringLiteral("bottomPlateauDb"), (double) bottom);
    meta.insert(QStringLiteral("spanDb"), (double) span);
    QString savedPath, error;
    if (!rtlsdrCalibrationSave(words, gains, meta, &savedPath, &error)) {
        fail(error);
        return;
    }

    // Keep the raw accepted/rejected points next to the calibration file.
    QJsonObject rawRoot;
    rawRoot.insert(QStringLiteral("schema"), 1);
    rawRoot.insert(QStringLiteral("meta"), meta);
    rawRoot.insert(QStringLiteral("offsetHighMidDb"), (double) offHm);
    rawRoot.insert(QStringLiteral("offsetHighMidSpreadDb"), (double) spreadHm);
    rawRoot.insert(QStringLiteral("offsetMidLowDb"), (double) offMl);
    rawRoot.insert(QStringLiteral("offsetMidLowSpreadDb"), (double) spreadMl);
    QJsonArray rawPoints;
    for (const CalRow &r : m_calRows) {
        QJsonObject o;
        o.insert(QStringLiteral("segment"), r.segment);
        o.insert(QStringLiteral("word"), r.word);
        o.insert(QStringLiteral("levelDb"), (double) r.levelDb);
        o.insert(QStringLiteral("peakDb"), (double) r.peakDb);
        o.insert(QStringLiteral("clipPct"), (double) r.clipPct);
        o.insert(QStringLiteral("valid"), r.valid);
        rawPoints.append(o);
    }
    rawRoot.insert(QStringLiteral("points"), rawPoints);
    const QString rawPath = QFileInfo(savedPath).absolutePath()
                          + QStringLiteral("/rtlsdr_vga_calibration_raw.json");
    QFile rawFile(rawPath);
    if (rawFile.open(QIODevice::WriteOnly)) {
        rawFile.write(QJsonDocument(rawRoot).toJson(QJsonDocument::Indented));
        rawFile.close();
    }

    qInfo("RTLSDRThread::calFinalize: saved VGA %s (%d points, span %.2f dB)",
          savedPath.toUtf8().constData(), (int) words.size(), (double) span);
    calStartStagePhase(1);
    if (m_calRunning.load()) {
        m_calTimer.start(20); // calNextPoint stopped the timer before calling calFinalize
    }
}

bool RTLSDRThread::calApplyStageWord(int lna, int mix, int word)
{
    const uint8_t r05 = (uint8_t) ((m_calOrig05 & ~0x1fu) | 0x10u | (lna & 0x0f));
    const uint8_t r07 = (uint8_t) ((m_calOrig07 & ~0x1fu) | (mix & 0x0f));
    const uint8_t r0c = (uint8_t) ((m_calOrig0c & ~0x1fu) | 0x10u); // VAGC pin mode
    const R82xxRegValue writes[3] = { { 0x05, r05 }, { 0x07, r07 }, { 0x0c, r0c } };
    bool ok = r82xxApplyRegs(m_dev, writes, 3);
    if (ok) {
        m_reg05.store(r05);
        m_reg07.store(r07);
        m_reg0c.store(r0c);
    }
    const bool wordOk = swAgcApplyValue(word);
    if (wordOk) m_agcIfVal.store(word);
    m_calApplyOk = ok && wordOk;
    if (!m_calApplyOk) {
        qWarning("RTLSDRThread::calApplyStageWord: failed at lna %d mix %d word %d", lna, mix, word);
    }
    return m_calApplyOk;
}

void RTLSDRThread::calStartStagePhase(int phase)
{
    m_calPhase = phase;
    m_calStageIndex = 0;
    m_calStageWord = 0;
    m_calStageAdjust = 0;
    m_calStageState = 0;
    for (int i = 0; i < 16; i++) {
        m_calStageQ[i] = 0.0f;
        m_calStageUsedWord[i] = 0;
        m_calStageUsedLevel[i] = -120.0f;
        m_calStageUsedPeak[i] = 0.0f;
        m_calStageUsedClip[i] = 0.0f;
        m_calStageValid[i] = false;
    }
    setCalMessage(phase == 1 ? QStringLiteral("calibrating LNA") : QStringLiteral("calibrating MIX"));
    const int lna = (phase == 1) ? 0 : 8;
    const int mix = (phase == 1) ? 0 : 0;
    if (!calApplyStageWord(lna, mix, m_calStageWord)) {
        setCalMessage(QStringLiteral("calibration failed: cannot write registers for stage sweep"));
        calStop(true);
        return;
    }
    m_calClock.restart();
}

void RTLSDRThread::calStageTick()
{
    if (m_calStopRequested.exchange(false)) {
        setCalMessage(QStringLiteral("calibration stopped"));
        calStop(true);
        return;
    }
    if (!m_calApplyOk) {
        setCalMessage(QStringLiteral("calibration failed: register write failed during stage sweep"));
        calStop(true);
        return;
    }

    const int lna = (m_calPhase == 1) ? m_calStageIndex : 8;
    const int mix = (m_calPhase == 1) ? 0 : m_calStageIndex;

    if (m_calStageState == 0) {
        if (m_calClock.elapsed() < 150) return;
        m_calStageState = 1;
        m_calClock.restart();
        return;
    }

    if (m_calStageState == 1) {
        if (m_calClock.elapsed() < 150) return;
        const float rms = m_rmsDbfs.load();
        const float peak = m_peakDbfs.load();
        const float clip = m_clipPercent.load();
        const bool hot = (clip > 0.0f) || (peak > -1.5f);
        const bool high = rms > kCalStageTargetDb + kCalStageToleranceDb;
        const bool low = rms < kCalStageTargetDb - kCalStageToleranceDb;
        const bool inLinearRange = m_calStageWord >= kCalStageVgaWordMin
                                && m_calStageWord <= kCalStageVgaWordMax;
        if (!hot && !high && !low && inLinearRange) {
            m_calStageState = 2;
            m_calClock.restart();
            return;
        }
        if (m_calStageAdjust >= 4) {
            setCalMessage(QStringLiteral("calibration failed at %1 index %2: stage levelling did not converge (level %3 dBFS, word %4)")
                          .arg(m_calPhase == 1 ? QStringLiteral("LNA") : QStringLiteral("MIX"))
                          .arg(m_calStageIndex).arg((double) rms, 0, 'f', 1).arg(m_calStageWord));
            calStop(true);
            return;
        }
        const float curGain = r82xxIfAgcRawToGainDb(m_calStageWord);
        float delta = kCalStageTargetDb - rms;
        if (hot) delta = qMin(delta, -2.0f);
        if (!std::isfinite(delta)) delta = hot ? -4.0f : 0.0f;
        delta = qBound(-20.0f, delta, 20.0f);
        // Only level inside the calibrated linear part of the VGA curve; words on the flat
        // top/bottom plateaus produce compressed stage gains and must be rejected.
        const float minGain = r82xxIfAgcRawToGainDb(kCalStageVgaWordMin);
        const float maxGain = r82xxIfAgcRawToGainDb(kCalStageVgaWordMax);
        const float wantGain = qBound(minGain, curGain + delta, maxGain);
        const int newWord = r82xxGainDbToIfAgcRaw(wantGain);
        if (newWord == m_calStageWord) {
            setCalMessage(QStringLiteral("calibration failed at %1 index %2: cannot level inside VGA linear range (level %3 dBFS, word %4; signal too weak or too strong)")
                          .arg(m_calPhase == 1 ? QStringLiteral("LNA") : QStringLiteral("MIX"))
                          .arg(m_calStageIndex).arg((double) rms, 0, 'f', 1).arg(m_calStageWord));
            calStop(true);
            return;
        }
        m_calStageWord = newWord;
        m_calStageAdjust++;
        if (!calApplyStageWord(lna, mix, m_calStageWord)) {
            setCalMessage(QStringLiteral("calibration failed: register write failed during stage levelling"));
            calStop(true);
            return;
        }
        m_calStageState = 0;
        m_calClock.restart();
        return;
    }

    if (m_calStageState == 2) {
        if (m_calClock.elapsed() < 250) return;
        m_calStageState = 3;
        m_calClock.restart();
        return;
    }

    if (m_calStageState == 3) {
        if (m_calClock.elapsed() < 800) return;
        const float level = m_windowRmsDbfs.load();
        const float peak = m_windowPeakDbfs.load();
        const float clip = m_windowClipPercent.load();
        const bool valid = m_calApplyOk && std::isfinite(level)
                        && level > -45.0f && clip <= 0.0f && peak <= -1.0f
                        && m_calStageWord >= kCalStageVgaWordMin
                        && m_calStageWord <= kCalStageVgaWordMax;
        const float vgaGain = r82xxIfAgcRawToGainDb(m_calStageWord);
        const int idx = m_calStageIndex;
        m_calStageUsedWord[idx] = m_calStageWord;
        m_calStageUsedLevel[idx] = level;
        m_calStageUsedPeak[idx] = peak;
        m_calStageUsedClip[idx] = clip;
        m_calStageQ[idx] = level - vgaGain;
        m_calStageValid[idx] = valid;

        StageRow row;
        row.phase = m_calPhase;
        row.index = idx;
        row.lna = lna;
        row.mix = mix;
        row.word = m_calStageWord;
        row.levelDb = level;
        row.peakDb = peak;
        row.clipPct = clip;
        row.vgaGainDb = vgaGain;
        row.qDb = m_calStageQ[idx];
        row.valid = valid;
        m_calStageRows.append(row);
        m_calProgress.fetch_add(1);
        qDebug("RTLSDRThread::calStage phase %d index %d lna %d mix %d word %d level %.2f vga %.2f q %.2f valid %d",
               m_calPhase, idx, lna, mix, m_calStageWord, level, vgaGain, m_calStageQ[idx], valid ? 1 : 0);
        if (!valid) {
            setCalMessage(QStringLiteral("calibration failed at %1 index %2: level %3 dBFS peak %4 dBFS clip %5 % (signal clipped or below floor; tune a stronger steady signal)")
                          .arg(m_calPhase == 1 ? QStringLiteral("LNA") : QStringLiteral("MIX"))
                          .arg(idx).arg((double) level, 0, 'f', 1).arg((double) peak, 0, 'f', 1).arg((double) clip, 0, 'f', 2));
            calStop(true);
            return;
        }
        calStageNextIndex(true);
    }
}

void RTLSDRThread::calStageNextIndex(bool valid)
{
    (void) valid; // invalid points stop the run immediately in calStageTick
    if (m_calStageIndex + 1 < 16) {
        m_calStageIndex++;
        m_calStageAdjust = 0;
        m_calStageState = 0;
        const int lna = (m_calPhase == 1) ? m_calStageIndex : 8;
        const int mix = (m_calPhase == 1) ? 0 : m_calStageIndex;
        if (!calApplyStageWord(lna, mix, m_calStageWord)) {
            setCalMessage(QStringLiteral("calibration failed: register write failed during stage sweep"));
            calStop(true);
            return;
        }
        m_calClock.restart();
        return;
    }
    calFinishStages();
}

bool RTLSDRThread::calSaveStageRaw(const QString &calPath, const QJsonObject &meta)
{
    QJsonObject root;
    root.insert(QStringLiteral("schema"), 1);
    root.insert(QStringLiteral("meta"), meta);
    QJsonArray pts;
    for (const StageRow &r : m_calStageRows) {
        QJsonObject o;
        o.insert(QStringLiteral("phase"), r.phase == 1 ? QStringLiteral("LNA") : QStringLiteral("MIX"));
        o.insert(QStringLiteral("index"), r.index);
        o.insert(QStringLiteral("lna"), r.lna);
        o.insert(QStringLiteral("mix"), r.mix);
        o.insert(QStringLiteral("word"), r.word);
        o.insert(QStringLiteral("levelDb"), (double) r.levelDb);
        o.insert(QStringLiteral("peakDb"), (double) r.peakDb);
        o.insert(QStringLiteral("clipPct"), (double) r.clipPct);
        o.insert(QStringLiteral("vgaGainDb"), (double) r.vgaGainDb);
        o.insert(QStringLiteral("qDb"), (double) r.qDb);
        o.insert(QStringLiteral("valid"), r.valid);
        pts.append(o);
    }
    root.insert(QStringLiteral("points"), pts);
    const QString path = QFileInfo(calPath).absolutePath()
                       + QStringLiteral("/rtlsdr_stage_calibration_raw.json");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        qWarning("RTLSDRThread::calSaveStageRaw: cannot write %s: %s",
                 path.toUtf8().constData(), f.errorString().toUtf8().constData());
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    f.close();
    return true;
}

void RTLSDRThread::calFinishStages()
{
    if (m_calPhase == 1) {
        for (int i = 0; i < 16; i++) {
            m_calLnaResult[i] = m_calStageQ[i] - m_calStageQ[0];
        }
        calStartStagePhase(2);
        return;
    }

    for (int i = 0; i < 16; i++) {
        m_calMixResult[i] = m_calStageQ[i] - m_calStageQ[0];
    }
    QVector<float> lnaDb, mixDb;
    for (int i = 0; i < 16; i++) {
        lnaDb.append(m_calLnaResult[i]);
        mixDb.append(m_calMixResult[i]);
    }
    QJsonObject meta;
    meta.insert(QStringLiteral("frequencyHz"), (double) m_settings.m_centerFrequency);
    meta.insert(QStringLiteral("deviceSampleRate"), m_settings.m_devSampleRate);
    meta.insert(QStringLiteral("createdUtc"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    meta.insert(QStringLiteral("lnaSweep"), QStringLiteral("MIX=0, LNA 0..15; VGA pin word auto-levelled near -25 dBFS inside word -5000..5500"));
    meta.insert(QStringLiteral("mixSweep"), QStringLiteral("LNA=8, MIX 0..15; VGA pin word auto-levelled near -25 dBFS inside word -5000..5500"));
    meta.insert(QStringLiteral("method"), QStringLiteral("relative stage gain from level - VGA gain using the calibrated VGA curve; index 0 reference = 0 dB"));
    QString savedPath, error;
    if (!rtlsdrCalibrationSaveStages(lnaDb, mixDb, meta, &savedPath, &error)) {
        setCalMessage(QStringLiteral("calibration failed: %1").arg(error));
        m_calOk.store(false);
        calStop(true);
        return;
    }
    const QString stageRawPath = QFileInfo(savedPath).absolutePath()
                               + QStringLiteral("/rtlsdr_stage_calibration_raw.json");
    calSaveStageRaw(savedPath, meta);
    m_calOk.store(true);
    m_calProgress.store(m_calTotal.load());
    setCalMessage(QStringLiteral("calibration saved: VGA + LNA/MIX (%1); raw stage: %2")
                  .arg(savedPath, stageRawPath));
    qInfo("RTLSDRThread::calFinishStages: saved LNA/MIX calibration %s", savedPath.toUtf8().constData());
    calStop(true);
}

void RTLSDRThread::calStop(bool restore)
{
    m_calTimer.stop();
    m_calDwellState = 0;
    const bool wasRunning = m_calRunning.exchange(false);
    m_calStopRequested.store(false);

    if (restore) {
        const bool origPin = (m_calOrig0c & 0x10) != 0;
        auto restoreIfAgc = [&]() {
            if (m_calOrigIfAgcValid) {
                if (!rtl2832SetIfAgcWord(m_dev, m_calOrigIfAgcWord, m_calOrigIfAgcEnabled)) {
                    qWarning("RTLSDRThread::calStop: restoring IF_AGC state failed");
                }
            }
        };
        if (origPin) {
            restoreIfAgc();
        }
        if (m_calOrigValid) {
            const R82xxRegValue writes[3] = {
                { 0x05, m_calOrig05 }, { 0x07, m_calOrig07 }, { 0x0c, m_calOrig0c }
            };
            if (!r82xxApplyRegs(m_dev, writes, 3)) {
                qWarning("RTLSDRThread::calStop: restoring original R820T registers failed");
            } else {
                m_reg05.store(m_calOrig05);
                m_reg07.store(m_calOrig07);
                m_reg0c.store(m_calOrig0c);
            }
        }
        if (!origPin) {
            restoreIfAgc();
        }
        if (rtlsdr_set_agc_mode(m_dev, m_calOrigDagc ? 1 : 0) < 0) {
            qWarning("RTLSDRThread::calStop: restoring DAGC state failed");
        }
        if (m_calRestoreSwAgc && m_settings.m_swAgc && !m_swAgcActive.load()) {
            if (!swAgcStart()) {
                qWarning("RTLSDRThread::calStop: restoring Software AGC failed");
            }
        }
        readChipRegisters();
        readRtl2832AgcRegisters();
    }

    if (wasRunning) {
        m_calRan.store(true);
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

    m_reg01.store(block[0x01]);
    m_reg02.store(block[0x02]);
    m_reg03.store(block[0x03]);
    m_reg04.store(block[0x04]);
    m_reg05.store(block[0x05]);
    m_reg07.store(block[0x07]);
    m_reg0c.store(block[0x0c]);
    m_reg0d.store(block[0x0d]);
    m_reg0e.store(block[0x0e]);

    // Decode the actual R820T IF filter bandwidth from page 0 registers 0x0A and 0x0B,
    // exactly as r82xx_set_bandwidth() programs them. The RF bandwidth control is only the
    // request; the chip quantises it to these low-pass steps plus high-pass corners.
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

    // raw demod bytes for the exploration levers
    uint8_t r = 0;
    if (rtl2832ReadReg(m_dev, 0, 0x08, &r)) m_p0_08.store(r);
    if (rtl2832ReadReg(m_dev, 0, 0x19, &r)) m_p0_19.store(r);
    if (rtl2832ReadReg(m_dev, 1, 0xB1, &r)) m_p1_b1.store(r);
    if (rtl2832ReadReg(m_dev, 1, 0x0C, &r)) m_p1_0c.store(r);
    if (rtl2832ReadReg(m_dev, 1, 0x0E, &r)) m_p1_0e.store(r);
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
    for (int i = 0; i < 20; i++) {
        if (!rtl2832WriteReg(m_dev, 1, 0x1c + i, buf[i])) {
            wrote = false;
            break;
        }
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

    bool rollbackOk = true;
    for (int i = 0; i < 20; i++) {
        if (!rtl2832WriteReg(m_dev, 1, 0x1c + i, old[i])) {
            rollbackOk = false;
        }
    }
    for (int i = 0; i < 20; i++) {
        uint8_t got = 0;
        if (!rtl2832ReadReg(m_dev, 1, 0x1c + i, &got) || got != old[i]) {
            rollbackOk = false;
            break;
        }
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

bool RTLSDRThread::swAgcApplyStages(int lna, int mix, int val)
{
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
    return swAgcApplyValue(val);
}

bool RTLSDRThread::swAgcStart()
{
    if (!r82xxRawApi().available()) {
        return false;
    }
    if (m_swAgcActive.load()) {
        return true;
    }

    const int lnaCur = m_reg05.load() >= 0 ? (m_reg05.load() & 0x0f) : (m_settings.m_lnaGain & 0x0f);
    const int mixCur = m_reg07.load() >= 0 ? (m_reg07.load() & 0x0f) : (m_settings.m_mixGain & 0x0f);
    int wordCur = m_pinWordActual.load();
    if (wordCur < kR82xxIfAgcRawMin || wordCur > kR82xxIfAgcRawMax) {
        wordCur = r82xxClampIfAgcRaw(m_swAgcValue.load());
    }
    const int startPos = rtlSdrAgcLadderPosForStages(lnaCur, mixCur, wordCur);
    const int startPctMilli = startPos * 1000;
    const RtlSdrGainStep start = rtlSdrGainStepForPercentTenths(startPos * 10);

    // Apply the starting percentage-tandem stage values (unless a hardware AGC owns LNA or
    // MIX), then connect the R820T VAGC pin (R0C[4]=1).
    if (!swAgcApplyStages(start.lna, start.mix, start.vgaWord)) {
        qWarning("RTLSDRThread::swAgcStart: could not write starting gain stages");
        return false;
    }
    if (!r82xxWriteField(m_dev, 0x0c, 0x10, 0x10)) {
        qWarning("RTLSDRThread::swAgcStart: could not enable R820T VAGC pin mode");
        return false;
    }

    m_swAgcPctMilli.store(startPctMilli);
    m_swAgcLnaTarget.store(start.lna);
    m_swAgcMixTarget.store(start.mix);
    m_swAgcLnaApplied.store(start.lna);
    m_swAgcMixApplied.store(start.mix);
    m_swAgcValue.store(start.vgaWord);
    m_swAgcApplied.store(start.vgaWord);
    m_swAgcRmsSmooth = -120.0f;
    m_swAgcBlocks = 0;
    m_adsbClipGuard.reset();
    m_swAgcDriven.store(start.vgaWord);
    m_agcIfVal.store(start.vgaWord);
    m_swAgcActive.store(true);
    readChipRegisters();
    return true;
}

void RTLSDRThread::swAgcStop(bool /*vgaMode*/)
{
    m_swAgcActive.store(false);
    m_centerTimer.stop();
    m_swAgcDriven.store(-99999);
    // Do not release the VGA pin or IF_AGC_MAN: when Software AGC is switched off, the
    // manual VGA slider word still drives the 14-bit input. applySettings restores that word.
    readChipRegisters();
}

void RTLSDRThread::swAgcStep(float rmsDb, float clipPct, float peakDb)
{
    const float target = (float) m_swAgcTargetTenths.load() / 10.0f; // adjustable dBFS RMS target
    const int profileIdx = m_swAgcProfile.load();
    const SwAgcProfile &prof = swAgcProfileFor(profileIdx);
    const bool adsbClipGuard = (profileIdx == RTLSDRSettings::SWAGC_PROFILE_ADSB);

    // Gain-domain SAGC on one shared percentage of range: LNA index (0..15), MIX index
    // (0..14) and VGA pin word (-8192..8191) all move by the same percentage. The RMS error
    // changes that percentage; the resulting VGA word is the actual VGA control value.
    // Hardware LNA/MIX AGCs, when enabled, keep ownership of their stage (swAgcApplyStages
    // leaves those registers alone).
    // Local dB change of the percentage-tandem ladder around the current point: the VGA
    // curve slope varies across its word range and LNA/MIX add discrete steps, so using one
    // global totalRangeDb made the loop gain vary with the operating point.
    auto totalDbAtPct = [](float p) -> float {
        p = qBound(0.0f, p, 100.0f);
        const float f = p / 100.0f;
        const int l = qBound(0, (int) std::lround(f * (float) kRtlSdrGainMaxLnaIndex), kRtlSdrGainMaxLnaIndex);
        const int m = qBound(0, (int) std::lround(f * (float) kRtlSdrGainMaxMixIndex), kRtlSdrGainMaxMixIndex);
        const int w = qBound(kRtlSdrVgaRawMin,
                             (int) std::lround((double) kRtlSdrVgaRawMin
                                               + (double) f * (double) (kRtlSdrVgaRawMax - kRtlSdrVgaRawMin)),
                             kRtlSdrVgaRawMax);
        return rtlsdrLnaGainDb(l) + rtlsdrMixGainDb(m) + r82xxIfAgcRawToGainDb(w);
    };

    int pctMilli = qBound(0, m_swAgcPctMilli.load(), 100000);
    const float pct = (float) pctMilli / 1000.0f;
    const float slopeSpan = qMin(100.0f, pct + 0.5f) - qMax(0.0f, pct - 0.5f);
    const float slopeDbPerPct = qBound(0.15f,
        slopeSpan > 0.01f ? (totalDbAtPct(pct + 0.5f) - totalDbAtPct(pct - 0.5f)) / slopeSpan : 1.0f,
        2.0f);

    float newPct = pct;
    if (adsbClipGuard) {
        newPct = m_adsbClipGuard.apply(pct, slopeDbPerPct, clipPct, peakDb,
                                       prof.clipBackoffDb,
                                       [&](float p) { return totalDbAtPct(p); });
    } else {
        // Only back off on sustained clipping, same threshold as before.
        const float clipThresholdPct = 0.1f;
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
        newPct = qBound(0.0f, pct + deltaTotalDb / slopeDbPerPct, 100.0f);
    }
    const int newPctMilli = qBound(0, (int) std::lround(newPct * 1000.0f), 100000);
    m_swAgcPctMilli.store(newPctMilli);

    const float targetPct = (float) newPctMilli / 1000.0f;
    auto chooseStageIndex = [&](int cur, int maxIdx) -> int {
        int cand = (int) std::lround(targetPct / 100.0f * (float) maxIdx);
        cand = qBound(0, cand, maxIdx);
        if (cur >= 0 && cur <= maxIdx) {
            const float curCentre = 100.0f * (float) cur / (float) maxIdx;
            const float candCentre = 100.0f * (float) cand / (float) maxIdx;
            if (std::fabs(targetPct - curCentre) <= std::fabs(targetPct - candCentre) + 1.5f) {
                return cur; // 1.5% hysteresis to stop dither at index boundaries
            }
        }
        return cand;
    };
    const int lna = chooseStageIndex(m_swAgcLnaApplied.load(), kRtlSdrGainMaxLnaIndex);
    const int mix = chooseStageIndex(m_swAgcMixApplied.load(), kRtlSdrGainMaxMixIndex);
    int vgaWord = (int) std::lround((double) kRtlSdrVgaRawMin
                                    + (double) targetPct / 100.0 * (double) (kRtlSdrVgaRawMax - kRtlSdrVgaRawMin));
    vgaWord = qBound(kRtlSdrVgaRawMin, vgaWord, kRtlSdrVgaRawMax);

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
    if (m_swAgcActive.load() && stageChanged && !m_swAgcApplyPending.exchange(true)) {
        QMetaObject::invokeMethod(m_controlContext, [this]() {
            m_swAgcApplyPending.store(false);
            if (!m_swAgcActive.load()) {
                return;
            }
            const int l = m_swAgcLnaTarget.load();
            const int m = m_swAgcMixTarget.load();
            const int w = r82xxClampIfAgcRaw(m_swAgcValue.load());
            if (l != m_swAgcLnaApplied.load() || m != m_swAgcMixApplied.load() || w != m_swAgcApplied.load()) {
                if (swAgcApplyStages(l, m, w)) {
                    m_swAgcLnaApplied.store(l);
                    m_swAgcMixApplied.store(m);
                    m_swAgcApplied.store(w);
                    m_agcIfVal.store(w);
                    m_swAgcDriven.store(w);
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
        if (!m_agcProbeRequested.exchange(false)) {
            return;
        }
        if (m_agcProbeState.load() == 1) {
            return;
        }
        if (m_deRunning.load() || m_calRunning.load() || !r82xxRawApi().available()) {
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
            // SAGC-off probe: take over the VGA pin (R0C[4]=1) so the calibrated VGA word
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
    if (m_agcProbeUseVga && !m_swAgcActive.load()) {
        agcProbeFinish(false);
        return;
    }
    const float target = (float) m_swAgcTargetTenths.load() / 10.0f;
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
        // SAGC off: hold a fixed reference output level with the calibrated VGA pin word.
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
    const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos);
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
    const float fCurrDb = (float) rtlSdrAgcLadderFrontEndTenths(pos) / 10.0f;
    const float maxDb = (float) rtlSdrAgcLadderFrontEndTenths(kRtlSdrAgcLadderSize - 1) / 10.0f;
    const float fNewDb = qBound(0.0f, fCurrDb + errorCounts / slopeCountsPerDb, maxDb);
    int newPos = pos;
    float best = 1e9f;
    for (int i = 0; i < kRtlSdrAgcLadderSize; i++) {
        const float d = std::fabs((float) rtlSdrAgcLadderFrontEndTenths(i) / 10.0f - fNewDb);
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

bool RTLSDRThread::applySettings(const RTLSDRSettings& settings, const QStringList& settingsKeys, bool force)
{
    qDebug() << "RTLSDRThread::applySettings: force: " << force << settings.getDebugString(settingsKeys, force);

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

    const bool rawOk = r82xxRawApi().available();

    // Stock librtlsdr has no raw register access exports. Keep the standard tuning controls
    // and the stock composite gain / tuner AGC working through the ordinary library API; the
    // added raw-register controls are disabled in the GUI with a notice.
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

    if ((settingsKeys.contains("loPpmCorrection") && (settings.m_loPpmCorrection != m_settings.m_loPpmCorrection)) || force)
    {
        int rc = rtlsdr_set_freq_correction(m_dev, settings.m_loPpmCorrection);

        // -2 means the correction already had this value. Startup applies the
        // settings with force, so 0 ppm would otherwise always be reported as
        // a failure on a device that is working perfectly.
        if ((rc < 0) && (rc != -2)) {
            qCritical("RTLSDRThread::applySettings: could not set LO ppm correction: %d (error %d)", settings.m_loPpmCorrection, rc);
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
    bool retuned = false;

    if (applyCenterFrequency || force)
    {
        if (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) != 0) {
            qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) failed", deviceCenterFrequency);
            // Retry after PLL has settled
            QThread::msleep(5);
            if (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) != 0) {
                qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) failed after retry", deviceCenterFrequency);
                m_ioErrors++;
                centerFrequencyOk = false;
                if (previousDeviceCenterFrequency > 0) {
                    if (rtlsdr_set_center_freq(m_dev, previousDeviceCenterFrequency) == 0) {
                        qWarning("RTLSDRThread::applySettings: restored previous centre frequency %lld", previousDeviceCenterFrequency);
                    } else {
                        qWarning("RTLSDRThread::applySettings: failed to restore previous centre frequency %lld", previousDeviceCenterFrequency);
                    }
                }
            }
        } else {
            qDebug("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld)", deviceCenterFrequency);
        }
        retuned = centerFrequencyOk;
    }

    if ((settingsKeys.contains("noModMode") && (settings.m_noModMode != m_settings.m_noModMode)) || force)
    {
        qDebug() << "RTLSDRThread::applySettings: set noModMode to " << settings.m_noModMode;

        // Direct Modes: 0: off, 1: I, 2: Q, 3: NoMod.
        const int directMode = settings.m_noModMode ? 3 : 0;
        const int rc = rtlsdr_set_direct_sampling(m_dev, directMode);
        if (rc < 0) {
            qCritical("RTLSDRThread::applySettings: could not set direct sampling mode %d (error %d)", directMode, rc);
            m_ioErrors++;
        }
    }

    // Always pass an rfBandwidth change to the driver, even if this object's copy already has
    // the requested value (a previous update can be lost if the device was busy). The R820T
    // bandwidth change also moves int_freq/IF DDC; retune after it so the RF centre stays on
    // the tuned frequency.
    if (settingsKeys.contains("rfBandwidth") || force)
    {
        if (rtlsdr_set_tuner_bandwidth(m_dev, settings.m_rfBandwidth) != 0) {
            qCritical("RTLSDRThread::applySettings: could not set RF bandwidth to %u", settings.m_rfBandwidth);
            m_ioErrors++;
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
            if (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) != 0) {
                qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) after bandwidth change failed", deviceCenterFrequency);
                QThread::msleep(5);
                if (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) != 0) {
                    qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) after bandwidth change failed after retry", deviceCenterFrequency);
                    m_ioErrors++;
                    centerFrequencyOk = false;
                    if (previousDeviceCenterFrequency > 0) {
                        if (rtlsdr_set_center_freq(m_dev, previousDeviceCenterFrequency) == 0) {
                            qWarning("RTLSDRThread::applySettings: restored previous centre frequency %lld", previousDeviceCenterFrequency);
                        } else {
                            qWarning("RTLSDRThread::applySettings: failed to restore previous centre frequency %lld", previousDeviceCenterFrequency);
                        }
                    }
                }
            }
        }
        retuned = rfBandwidthOk && centerFrequencyOk;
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
    const bool swAgcOn = settings.m_swAgc && !settings.m_agc;
    const bool swAgcStarting = swAgcOn && !m_swAgcActive.load();
    // Leaving Software AGC must put the manual gain controls back on the chip. During SAGC
    // the loop owns LNA/MIX/VGA registers, so settings still hold the manual positions the
    // panel displays; without restoring them the chip can stay at the last SAGC value
    // (typically maximum gain after the ADS-B clip guard) while the UI shows a lower gain.
    const bool swAgcStopping = rawOk && !swAgcOn && m_swAgcActive.load();
    const bool setLna = settingsKeys.contains("lnaGain") || force || swAgcStopping;
    const bool setLnaMode = settingsKeys.contains("lnaGainMode") || force || swAgcStopping;
    const bool setMix = settingsKeys.contains("mixGain") || force || swAgcStopping;
    const bool setMixMode = settingsKeys.contains("mixGainMode") || force || swAgcStopping;
    // r82xx_set_freq() calls r82xx_set_vga_gain(), which overwrites R0C (VGA code and pin bit)
    // with the driver's fixed code 8 on every tune. Restore the user's VGA fields after any
    // retune so changing frequency or bandwidth does not silently reset this stage.
    const bool setVga = settingsKeys.contains("vgaCode") || force || retuned || swAgcStopping;
    const bool setVgaMode = settingsKeys.contains("vgaMode") || force || retuned || swAgcStopping;
    const bool setLth = settingsKeys.contains("lnaVthHigh") || force;
    const bool setLtl = settingsKeys.contains("lnaVthLow") || force;
    const bool setMth = settingsKeys.contains("mixVthHigh") || force;
    const bool setMtl = settingsKeys.contains("mixVthLow") || force;

    // Only talk to the tuner when one of its fields actually changed: unrelated settings
    // (sample rate, corrections, ...) must not put an I2C round trip on the bus.
    if (rawOk && (setLna || setLnaMode || setMix || setMixMode || setVga || setVgaMode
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
    // 0 = off, 1 = on). R25 is above the readable block (R0..R0F), so it is written as a
    // whole byte with the bits the driver itself leaves: 0x6c (polyfil 0x60 | 0x0c) plus
    // bit 7 when checked. Write-only: nothing can read it back; the transfer result is checked.
    if (rawOk && (settingsKeys.contains("rfFiltPwr") || force)) {
        const uint8_t r19 = (uint8_t) (0x6c | (settings.m_rfFiltPwr ? 0x80 : 0x00));
        if (r82xxWriteForced(m_dev, 0x19, r19)) {
            chipTouched = true;
        } else {
            qWarning("RTLSDRThread::applySettings: R25 RF filter power write failed");
        }
    }
    // R26 (0x1A) bits 7:6 RFMUX: 00 = tracking filter in circuit, 01 = bypass, bits 1:0 are
    // the polymux selector. Use the exact band table from librtlsdr tuner_r82xx.c freq_ranges[]
    // (see rtlSdrDefaultRfMuxPloe): < 310 MHz filter in circuit, >= 310 MHz bypass. The switch
    // state is auto-set to that band default when tuning and is still explicitly settable:
    // checked forces bypass (bit 6), unchecked forces filter in circuit (earlier design).
    // 0x28 keeps the driver's 60 Hz AGC clock (bit 5) and PLL 8 kHz autotune (bit 3)
    // settings; a bare 0x20 here used to clear the PLL autotune bit on every settings message.
    if (rawOk && (settingsKeys.contains("rfFiltBypass") || retuned || force))
    {
        const qint64 deviceFreq = DeviceSampleSource::calculateDeviceCenterFrequency(
                settings.m_centerFrequency,
                settings.m_transverterDeltaFrequency,
                settings.m_log2Decim,
                (DeviceSampleSource::fcPos_t) settings.m_fcPos,
                settings.m_devSampleRate,
                DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD,
                settings.m_transverterMode);
        const uint8_t driverMux = rtlSdrDefaultRfMuxPloe((quint64) deviceFreq);
        const uint8_t polymux = driverMux & 0x03;
        const uint8_t r26 = (uint8_t) (0x28 | polymux | (settings.m_rfFiltBypass ? 0x40 : 0x00));
        if (r82xxWriteForced(m_dev, 0x1a, r26)) {
            chipTouched = true;
        } else {
            qWarning("RTLSDRThread::applySettings: R26 RF mux write failed");
        }
    }

    // RTL2832U AGC fields: each field is written with its other register bits preserved,
    // clamped to its documented field range and verified by readback. The three IF_AGC_MAN
    // fields are handled together below because they form one signed 14-bit value plus its
    // output-enable bit.
    if (rawOk && (settingsKeys.contains("rtlAgc") || force || swAgcStopping)) {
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

    if (rawOk && (settingsKeys.contains("swAgc") || settingsKeys.contains("agcMode") || force
                  || (settingsKeys.contains("agc") && settings.m_agc))) {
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
            } else if (rtl2832EnsureSafeIfAgcDrive(m_dev, &ifAgcDriveChanged)
                       && r82xxWriteField(m_dev, 0x0c, 0x10, 0x10)) {
                chipTouched = true;
            } else {
                qWarning("RTLSDRThread::applySettings: could not restore Software AGC pin mode");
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

    if (rawOk && (chipTouched || force
        || settingsKeys.contains("rfBandwidth")
        || settingsKeys.contains("centerFrequency")
        || settingsKeys.contains("devSampleRate"))) {
        readChipRegisters();
    }
    // The 30-field RTL2832U AGC readback is only needed when a field changed (the field
    // writers update their cache entry directly) or when a driver call changed the demodulator
    // state. Re-reading every field on each slider tick added ~30 USB transfers per update.
    if (rawOk && (force || ifAgcDriveChanged || settingsKeys.contains("agc")
                  || settingsKeys.contains("noModMode") || settingsKeys.contains("devSampleRate"))) {
        readRtl2832AgcRegisters();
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
    if (!sampleRateOk) {
        m_settings.m_devSampleRate = previousSettings.m_devSampleRate;
        m_settings.m_lowSampleRate = previousSettings.m_lowSampleRate;
    }
    if (!rfBandwidthOk) {
        m_settings.m_rfBandwidth = previousSettings.m_rfBandwidth;
    }
    if (!centerFrequencyOk) {
        m_settings.m_centerFrequency = previousSettings.m_centerFrequency;
        m_settings.m_fcPos = previousSettings.m_fcPos;
        m_settings.m_log2Decim = previousSettings.m_log2Decim;
        m_settings.m_transverterMode = previousSettings.m_transverterMode;
        m_settings.m_transverterDeltaFrequency = previousSettings.m_transverterDeltaFrequency;
    }
    m_swAgcTargetTenths.store(qBound(-600, settings.m_swAgcTargetTenths, 0));
    m_swAgcProfile.store(qBound(0, settings.m_swAgcProfile, kSwAgcProfileCount - 1));

    if (swAgcOn && settings.m_swAgcProfile == RTLSDRSettings::SWAGC_PROFILE_ADSB
            && (settingsKeys.contains("swAgcProfile") || settingsKeys.contains("swAgc") || force)) {
        // ADS-B clip guard starts at maximum gain and only backs off when pulses clip.
        m_swAgcPctMilli.store(100000);
        m_adsbClipGuard.reset();
    }

    return true;
}
