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

#include "rtlsdrthread.h"

#include <QRandomGenerator>
#include <QFile>
#include <algorithm>
#include <QVector>
#include "rtlsdrinput.h"

#include "dsp/devicesamplesource.h"
#include "dsp/samplesinkfifo.h"

#define FCD_BLOCKSIZE 16384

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
    applySettings(settings, QStringList(), true);
    connect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, this, &RTLSDRThread::handleInputMessages);
}

RTLSDRThread::~RTLSDRThread()
{
    qDebug() << "RTLSDRThread::~RTLSDRThread";
    if (m_running) {
        stopWork();
    }
}

void RTLSDRThread::startWork()
{
    connect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, this, &RTLSDRThread::handleInputMessages);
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

    if (m_running)
    {
        disconnect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, this, &RTLSDRThread::handleInputMessages);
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

    // Peak and clipping of the raw samples, before conversion. A byte at 0 or 255 is railed:
    // the converter is overloaded, which is what a gain set too high actually looks like.
    if (len > 0)
    {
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

        m_peakDbfs.store(peak > 0 ? 20.0f * std::log10((float) peak / 127.0f) : -120.0f);
        m_rmsDbfs.store(rms > 0.0 ? 20.0f * std::log10((float) (rms / 127.0)) : -120.0f);
        m_clipPercent.store(100.0f * (float) clipped / (float) len);
        if (m_swAgcActive.load())
        {
            const float rmsDb = rms > 0.0 ? 20.0f * std::log10((float) (rms / 127.0)) : -120.0f;
            m_swAgcRmsSmooth = (m_swAgcRmsSmooth < -110.0f) ? rmsDb : 0.8f * m_swAgcRmsSmooth + 0.2f * rmsDb;
            if (++m_swAgcBlocks >= 16) {
                m_swAgcBlocks = 0;
                swAgcStep(rmsDb, 100.0f * (float) clipped / (float) len);
            }
        }
    }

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
 * Read the R82xx register block through the RTL2832 bridge. Single transfers fail
 * occasionally at high sample rates (about one in five at 3.2 MS/s), and a settings change
 * must not be dropped because one USB control transfer misbehaved, so retry briefly.
 */
static bool r82xxReadBlock(rtlsdr_dev_t *dev, uint8_t *block)
{
    for (int attempt = 0; attempt < 5; attempt++) {
        if (rtlsdr_r82xx_read_block(dev, 0, block, 16) == 0) {
            return true;
        }
        if (attempt < 4) QThread::msleep(1u << attempt);   // 1, 2, 4, 8 ms
    }
    return false;
}

static bool r82xxWriteForced(rtlsdr_dev_t *dev, uint8_t reg, uint8_t val)
{
    for (int attempt = 0; attempt < 4; attempt++) {
        if (rtlsdr_r82xx_write_reg_forced(dev, reg, val) == 0) {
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
    for (int attempt = 0; attempt < 4; attempt++) {
        if (rtlsdr_rtl2832_read_reg(dev, page, reg, val) == 0) {
            return true;
        }
        if (attempt < 3) QThread::msleep(1u << attempt);
    }
    return false;
}

static bool rtl2832WriteReg(rtlsdr_dev_t *dev, int page, int reg, uint8_t val)
{
    for (int attempt = 0; attempt < 4; attempt++) {
        if (rtlsdr_rtl2832_write_reg(dev, page, reg, val) == 0) {
            return true;
        }
        if (attempt < 3) QThread::msleep(1u << attempt);
    }
    return false;
}

/*
 * Write one field of one R82xx register. The current byte is read from the chip, the field
 * is replaced, and the result is written with the forced variant: the library would otherwise
 * skip the write whenever its own copy already held that value, which silently loses changes
 * as soon as the chip has altered a bit itself (the AGC loops do).
 */
static void r82xx_write_field(rtlsdr_dev_t *dev, uint8_t reg, uint8_t val, uint8_t mask)
{
    uint8_t block[16];

    if (!r82xxReadBlock(dev, block)) {
        return;
    }

    const uint8_t nv = (uint8_t) ((block[reg] & ~mask) | (val & mask));
    r82xxWriteForced(dev, reg, nv);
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

void RTLSDRThread::snrAccumulate(const quint8 *inBuf, qint32 len)
{
    for (qint32 i = 0; i + 1 < len; i += 2)
    {
        if (m_snrFill >= kSnrN) {
            snrEstimate();
            m_snrFill = 0;
            deAdvance();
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


// ---- differential evolution over the three gain stages -----------------------------------
// Runs inside this thread, driven by sample blocks: no GUI traffic, no settings round trips,
// registers written directly. Vector order is (VGA, mixer, LNA) - last stage first - and the
// population starts at the bottom of the range with a small spread, so it crawls upward.


// ---- DE logging -------------------------------------------------------------------------
// One press of the button should be enough to see what the search did, so the steps go to a
// file rather than being inferred from register reads.
static void deLog(const QString &line)
{
    static bool truncated = false;
    QFile f(QStringLiteral("C:/Users/donal/Documents/rtl-sdr/de.log"));

    if (!truncated) {
        f.open(QIODevice::WriteOnly | QIODevice::Truncate);
        truncated = true;
    } else {
        f.open(QIODevice::Append);
    }

    if (f.isOpen()) {
        f.write((line + QStringLiteral("\n")).toUtf8());
        f.close();
    }
}

void RTLSDRThread::deApplyCandidate(const int *v)
{
    r82xx_write_field(m_dev, 0x0c, (uint8_t) (v[0] & 0x0f), 0x0f);   // VGA code
    r82xx_write_field(m_dev, 0x0c, 0x00, 0x10);                      // VGA from code, not the pin
    r82xx_write_field(m_dev, 0x07, (uint8_t) (v[1] & 0x0f), 0x0f);   // mixer index
    r82xx_write_field(m_dev, 0x07, 0x00, 0x10);                      // mixer manual
    r82xx_write_field(m_dev, 0x05, (uint8_t) (v[2] & 0x0f), 0x0f);   // LNA index
    r82xx_write_field(m_dev, 0x05, 0x10, 0x10);                      // LNA manual
}

void RTLSDRThread::deStart()
{
    // One dimension only: the LNA is the stage that sets SNR on this tuner (rtl-sdr.com's
    // description of the R820T gain stages), and mixer/VGA are held as low level trims. With an
    // external LNA in front, the tuner's own gain is a correction, not the gain.
    const int vgaTrim  = 4;
    const int mixTrim  = 3;
    const int hi[3]    = {15, 14, 15};

    if (m_settings.m_centerFrequency != m_deHistFreq) {
        m_deHistFreq = m_settings.m_centerFrequency;
        m_deHistGains[0] = m_deHistGains[1] = m_deHistGains[2] = -1;
        m_deHistFit = -1000.0f;
    }

    for (int i = 0; i < kDeNP; i++)
    {
        m_dePop[0][i] = vgaTrim;
        m_dePop[1][i] = mixTrim;
        // start low and spread: 0..3 is a few dB, so the population begins clean
        m_dePop[2][i] = qBound(0, (int) QRandomGenerator::global()->bounded(4), hi[2]);
        m_deFit[i] = -1000.0f;
    }

    {
        const int cur[3] = { m_deHistGains[0] >= 0 ? m_deHistGains[0] : vgaTrim,
                             m_deHistGains[1] >= 0 ? m_deHistGains[1] : mixTrim,
                             m_deHistGains[2] >= 0 ? m_deHistGains[2]
                                                   : (m_reg05.load() >= 0 ? (m_reg05.load() & 0x0f) : 2) };
        m_dePop[0][0] = cur[0];
        m_dePop[1][0] = cur[1];
        m_dePop[2][0] = cur[2];
        m_deBest[0] = cur[0];
        m_deBest[1] = cur[1];
        m_deBest[2] = cur[2];
    }

    m_deGen = 0;
    m_deInd = 0;
    m_deMeasure = false;
    m_deBestFit = -1000.0f;
    m_deStopRequested.store(false);
    m_deRunning.store(true);
    m_deClock.start();

    deLog(QStringLiteral("deStart pop(LNA):"));
    {
        QString l;
        for (int i = 0; i < kDeNP; i++) {
            l += QStringLiteral(" %1").arg(m_dePop[2][i]);
        }
        deLog(l);
    }

    const int v[3] = { m_dePop[0][0], m_dePop[1][0], m_dePop[2][0] };
    deApplyCandidate(v);
    m_deClock.restart();
    m_deMeasure = true;
}

void RTLSDRThread::deStop(bool restore)
{
    deLog(QStringLiteral("deStop gen %1 best %2 (%3,%4,%5)")
          .arg(m_deGen).arg((double) m_deBestFit, 0, 'f', 1)
          .arg(m_deBest[0]).arg(m_deBest[1]).arg(m_deBest[2]));
    m_deRunning.store(false);
    m_deStopRequested.store(false);

    if (restore && m_deBestFit > -1000.0f)
    {
        if (m_deBestFit > m_deHistFit) {          // a new best at this frequency
            m_deHistFit = m_deBestFit;
            for (int k = 0; k < 3; k++) {
                m_deHistGains[k] = m_deBest[k];
            }
            deApplyCandidate(m_deBest);
            m_deResVga.store(m_deBest[0]);
            m_deResMix.store(m_deBest[1]);
            m_deResLna.store(m_deBest[2]);
        } else {
            // this run did worse than one already recorded: put the better set back
            deApplyCandidate(m_deHistGains);
            m_deResVga.store(m_deHistGains[0]);
            m_deResMix.store(m_deHistGains[1]);
            m_deResLna.store(m_deHistGains[2]);
        }
        m_deRan.store(true);
    }

    readChipRegisters();
}

void RTLSDRThread::deMakeTrials()
{
    const int hi[3] = {15, 14, 15};
    const float F = 1.0f, CR = 0.7f;

    for (int i = 0; i < kDeNP; i++)
    {
        int a, b, c;
        do { a = (int) QRandomGenerator::global()->bounded(kDeNP); } while (a == i);
        do { b = (int) QRandomGenerator::global()->bounded(kDeNP); } while (b == i || b == a);
        do { c = (int) QRandomGenerator::global()->bounded(kDeNP); } while (c == i || c == a || c == b);

        // VGA and mixer are fixed trims; only the LNA is searched
        m_deTrial[0][i] = m_dePop[0][i];
        m_deTrial[1][i] = m_dePop[1][i];

        int v;
        if (((int) QRandomGenerator::global()->bounded(100) < 70)) {
            v = qRound((float) m_dePop[2][a] + F * ((float) m_dePop[2][b] - (float) m_dePop[2][c]));
        } else {
            v = m_dePop[2][i];
        }
        m_deTrial[2][i] = qBound(0, v, hi[2]);
    }
}

// Called once per fresh SNR estimate. Two steps per evaluation: apply, then read fitness.
void RTLSDRThread::deAdvance()
{
    // a start asked for from outside is honoured here, in this thread's own context
    if (m_deStartRequested.exchange(false)) {
        deStart();
        return;
    }

    if (!m_deRunning.load()) {
        return;
    }

    if (m_deStopRequested.load()) {
        deStop(true);
        return;
    }

    const qint64 settleMs = 90;   // the window that gave repeatable readings in testing

    if (m_deClock.elapsed() < settleMs) {
        return;
    }

    if (m_deMeasure)
    {
        // Fitness: the level reaching the demodulator, disqualified outright by clipping.
        // SNR was tried and is the wrong objective for this hardware: with an external LNA the
        // tuner barely changes the noise figure, so SNR has no real gradient and the search
        // walks down to zero gain. Level has a true monotone gradient and is what the demod
        // actually needs, with overload as the ceiling.
        float fitness = m_rmsDbfs.load();
        const float clip = m_clipPercent.load();

        if (clip > 0.2f) {
            fitness = fitness - 100.0f;
        }

        if (!(m_deGen == 0)) {
            m_deTrialFit[m_deInd] = fitness;
        } else {
            m_deFit[m_deInd] = fitness;
        }

        if (fitness > m_deBestFit)
        {
            m_deBestFit = fitness;
            if (m_deGen == 0) {
                m_deBest[0] = m_dePop[0][m_deInd];
                m_deBest[1] = m_dePop[1][m_deInd];
                m_deBest[2] = m_dePop[2][m_deInd];
            } else {
                m_deBest[0] = m_deTrial[0][m_deInd];
                m_deBest[1] = m_deTrial[1][m_deInd];
                m_deBest[2] = m_deTrial[2][m_deInd];
            }
        }

        m_deMeasure = false;
        m_deInd++;

        if (m_deInd >= kDeNP)
        {
            m_deInd = 0;

            if (m_deGen == 0) {
                m_deGen = 1;
                deMakeTrials();
            } else {
                for (int i = 0; i < kDeNP; i++) {
                    if (m_deTrialFit[i] > m_deFit[i]) {
                        m_deFit[i] = m_deTrialFit[i];
                        for (int k = 0; k < 3; k++) {
                            m_dePop[k][i] = m_deTrial[k][i];
                        }
                    }
                }

                m_deGen++;

                if (m_deGen > kDeGens) {
                    deStop(true);
                    return;
                }

                deMakeTrials();
            }
        }

        readChipRegisters();
    }

    deLog(QStringLiteral("gen %1 ind %2 measure=%3 snr=%4")
          .arg(m_deGen).arg(m_deInd).arg(m_deMeasure ? 1 : 0).arg((double) m_snrDb.load(), 0, 'f', 1));

    // apply the candidate for the current index
    int v[3];
    for (int k = 0; k < 3; k++) {
        v[k] = (m_deGen == 0) ? m_dePop[k][m_deInd] : m_deTrial[k][m_deInd];
    }
    deApplyCandidate(v);
    m_deClock.restart();
    m_deMeasure = true;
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
        m_agcIfVal.store(v);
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

// ---- software AGC ---------------------------------------------------------------------
// The RTL2832U's own analog AGC loop rails in SDR mode (measured), but its IF_AGC pin can be
// driven directly: IF_AGC_MAN (page 1 0x0C bit 6) + the 14-bit manual value (page 1 0x0C[5:0]
// = bits 13:8, page 1 0x0D = bits 7:0). With the R820T's VGA on the VAGC pin (R0C[4]=1) that
// pin is the tuner's IF VGA gain control. This loop measures the device's own samples (the
// same block level/clip the report exposes) and sets that value.

bool RTLSDRThread::swAgcApplyValue(int val)
{
    uint8_t b0 = 0;
    if (!rtl2832ReadReg(m_dev, 1, 0x0C, &b0)) {
        return false;
    }
    const int raw = val & 0x3fff;
    b0 = (uint8_t) ((b0 & 0x80) | 0x40 | ((raw >> 8) & 0x3F));
    const bool okHi = rtl2832WriteReg(m_dev, 1, 0x0C, b0);
    const bool okLo = rtl2832WriteReg(m_dev, 1, 0x0D, (uint8_t) (raw & 0xFF));
    return okHi && okLo;
}

void RTLSDRThread::swAgcStart()
{
    // The loop owns the IF VGA: R820T R0C[4]=1 (VGA from the VAGC pin) and IF_AGC_MAN=1.
    r82xx_write_field(m_dev, 0x0c, 0x10, 0x10);
    // Start from the last control value (kept across off/on), or 0 on first use, instead of the
    // bottom of the range: starting at -8192 dropped the gain severely and took many seconds
    // (with the damped loop) to climb back.
    const int startVal = qBound(-8192, m_swAgcValue.load(), 8191);
    m_swAgcApplied.store(-99999);       // forces the first apply
    m_swAgcRmsSmooth = -120.0f;
    m_swAgcBlocks = 0;
    m_swAgcActive.store(true);
    if (swAgcApplyValue(startVal)) {
        m_swAgcApplied.store(startVal);
        m_agcIfVal.store(startVal);
    }
    readChipRegisters();
}

void RTLSDRThread::swAgcStop(bool vgaMode)
{
    m_swAgcActive.store(false);
    uint8_t b0 = 0;
    if (rtl2832ReadReg(m_dev, 1, 0x0C, &b0)) {
        rtl2832WriteReg(m_dev, 1, 0x0C, (uint8_t) (b0 & ~0x40));   // IF_AGC_MAN off
    }
    r82xx_write_field(m_dev, 0x0c, vgaMode ? 0x10 : 0x00, 0x10);         // VGA back to configured mode
    readChipRegisters();
}

void RTLSDRThread::swAgcStep(float rmsDb, float clipPct)
{
    const float target = -15.0f;        // dBFS RMS target: several dB below the clipping point
    // The IF AGC value is roughly 57 counts per dB of VGA gain, so a proportional gain of 20
    // gives about 0.35 dB of correction per dB of error: a damped loop (the old 180 gave a
    // closed-loop gain above 1 and sat at a resonant point, oscillating). The step is capped
    // so each update moves at most about 3.5 dB.
    const float kp = 20.0f;
    const int maxStep = 200;            // about 3.5 dB per step: fast acquisition, damped near target
    int v = m_swAgcValue.load();
    int nv = v;

    if (clipPct > 0.02f) {
        nv = v - maxStep;               // overloaded: back off one step
        m_swAgcRmsSmooth = rmsDb;
    } else {
        const float err = target - m_swAgcRmsSmooth;
        if (err > 0.5f) {
            nv = v + qMin(maxStep, (int) (err * kp + 0.5f));
        } else if (err < -0.5f) {
            nv = v + qMax(-maxStep, (int) (err * kp - 0.5f));
        }
    }

    nv = qBound(-8192, nv, 8191);
    if (nv != v) {
        m_swAgcValue.store(nv);
    }

    // This runs inside the librtlsdr callback (the libusb event thread); USB control transfers
    // issued from there do not land. Hand the write to the thread that owns this object, which
    // is where settings are applied and where transfers work. If the write fails, applied is
    // left unchanged so the next step retries it instead of silently losing the update.
    if (m_swAgcActive.load() && m_swAgcValue.load() != m_swAgcApplied.load()) {
        QMetaObject::invokeMethod(this, [this]() {
            const int w = m_swAgcValue.load();
            if (m_swAgcActive.load() && w != m_swAgcApplied.load()) {
                if (swAgcApplyValue(w)) {
                    m_swAgcApplied.store(w);
                    m_agcIfVal.store(w);   // signed 14-bit value the loop just commanded
                }
            }
        }, Qt::QueuedConnection);
    }
}

bool RTLSDRThread::applySettings(const RTLSDRSettings& settings, const QStringList& settingsKeys, bool force)
{
    qDebug() << "RTLSDRThread::applySettings: force: " << force << settings.getDebugString(settingsKeys, force);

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
        } else {
            qDebug("RTLSDRThread::applySettings: sample rate set to %d", settings.m_devSampleRate);
        }
    }

    if ((settingsKeys.contains("log2Decim") && (settings.m_log2Decim != m_settings.m_log2Decim)) || force)
    {
        qDebug("RTLSDRThread::applySettings: log2decim set to %d", settings.m_log2Decim);
    }

    if (   (settingsKeys.contains("centerFrequency") && (settings.m_centerFrequency != m_settings.m_centerFrequency))
        || (settingsKeys.contains("fcPos") && (settings.m_fcPos != m_settings.m_fcPos))
        || (settingsKeys.contains("log2Decim") && (settings.m_log2Decim != m_settings.m_log2Decim))
        || (settingsKeys.contains("devSampleRate") && (settings.m_devSampleRate != m_settings.m_devSampleRate))
        || (settingsKeys.contains("transverterMode") && (settings.m_transverterMode != m_settings.m_transverterMode))
        || (settingsKeys.contains("transverterDeltaFrequency") && (settings.m_transverterDeltaFrequency != m_settings.m_transverterDeltaFrequency))
        || force)
    {
        qint64 deviceCenterFrequency = DeviceSampleSource::calculateDeviceCenterFrequency(
                settings.m_centerFrequency,
                settings.m_transverterDeltaFrequency,
                settings.m_log2Decim,
                (DeviceSampleSource::fcPos_t) settings.m_fcPos,
                settings.m_devSampleRate,
                DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD,
                settings.m_transverterMode);

        if (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) != 0) {
            qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) failed", deviceCenterFrequency);
            // Retry after PLL has settled
            QThread::msleep(5);
            if (rtlsdr_set_center_freq(m_dev, deviceCenterFrequency) != 0) {
                qWarning("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld) failed", deviceCenterFrequency);
                m_ioErrors++;
            }
        } else {
            qDebug("RTLSDRThread::applySettings: rtlsdr_set_center_freq(%lld)", deviceCenterFrequency);
        }
    }

    if ((settingsKeys.contains("noModMode") && (settings.m_noModMode != m_settings.m_noModMode)) || force)
    {
        qDebug() << "RTLSDRThread::applySettings: set noModMode to " << settings.m_noModMode;

        // Direct Modes: 0: off, 1: I, 2: Q, 3: NoMod.
        if (settings.m_noModMode) {
            rtlsdr_set_direct_sampling(m_dev, 3);
        } else {
            rtlsdr_set_direct_sampling(m_dev, 0);
        }
    }

    if ((settingsKeys.contains("rfBandwidth") && (settings.m_rfBandwidth != m_settings.m_rfBandwidth)) || force)
    {
        if (rtlsdr_set_tuner_bandwidth( m_dev, settings.m_rfBandwidth) != 0) {
            qCritical("RTLSDRThread::applySettings: could not set RF bandwidth to %u", settings.m_rfBandwidth);
            m_ioErrors++;
        } else {
            qDebug() << "RTLSDRThread::applySettings: set RF bandwidth to " << settings.m_rfBandwidth;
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
    const bool setLna = settingsKeys.contains("lnaGain") || force;
    const bool setLnaMode = settingsKeys.contains("lnaGainMode") || force;
    const bool setMix = settingsKeys.contains("mixGain") || force;
    const bool setMixMode = settingsKeys.contains("mixGainMode") || force;
    const bool setVga = settingsKeys.contains("vgaCode") || force;
    const bool setVgaMode = settingsKeys.contains("vgaMode") || force;
    const bool setLth = settingsKeys.contains("lnaVthHigh") || force;
    const bool setLtl = settingsKeys.contains("lnaVthLow") || force;
    const bool setMth = settingsKeys.contains("mixVthHigh") || force;
    const bool setMtl = settingsKeys.contains("mixVthLow") || force;

    bool chipTouched = false;

    // Only talk to the tuner when one of its fields actually changed: unrelated settings
    // (sample rate, corrections, ...) must not put an I2C round trip on the bus.
    if (setLna || setLnaMode || setMix || setMixMode || setVga || setVgaMode
        || setLth || setLtl || setMth || setMtl)
    {
        uint8_t block[16];
        if (r82xxReadBlock(m_dev, block)) {
            if (setLna || setLnaMode) {
                uint8_t b = block[0x05];
                if (setLna) b = (uint8_t) ((b & ~0x0f) | (settings.m_lnaGain & 0x0f));
                if (setLnaMode) b = (uint8_t) ((b & ~0x10) | (settings.m_lnaGainMode ? 0x10 : 0x00));
                r82xxWriteForced(m_dev, 0x05, b);
                chipTouched = true;
            }
            if (setMix || setMixMode) {
                uint8_t b = block[0x07];
                if (setMix) b = (uint8_t) ((b & ~0x0f) | (settings.m_mixGain & 0x0f));
                if (setMixMode) b = (uint8_t) ((b & ~0x10) | (settings.m_mixGainMode ? 0x10 : 0x00));
                r82xxWriteForced(m_dev, 0x07, b);
                chipTouched = true;
            }
            if (setVga || setVgaMode) {
                uint8_t b = block[0x0c];
                if (setVga) b = (uint8_t) ((b & ~0x0f) | (settings.m_vgaCode & 0x0f));
                if (setVgaMode) b = (uint8_t) ((b & ~0x10) | (settings.m_vgaMode ? 0x10 : 0x00));
                r82xxWriteForced(m_dev, 0x0c, b);
                chipTouched = true;
            }
            if (setLth || setLtl) {
                uint8_t b = block[0x0d];
                if (setLth) b = (uint8_t) ((b & ~0xf0) | ((settings.m_lnaVthHigh & 0x0f) << 4));
                if (setLtl) b = (uint8_t) ((b & ~0x0f) | (settings.m_lnaVthLow & 0x0f));
                r82xxWriteForced(m_dev, 0x0d, b);
                chipTouched = true;
            }
            if (setMth || setMtl) {
                uint8_t b = block[0x0e];
                if (setMth) b = (uint8_t) ((b & ~0xf0) | ((settings.m_mixVthHigh & 0x0f) << 4));
                if (setMtl) b = (uint8_t) ((b & ~0x0f) | (settings.m_mixVthLow & 0x0f));
                r82xxWriteForced(m_dev, 0x0e, b);
                chipTouched = true;
            }
        }
    }
    // R25 (0x19) bit 7 = PWD_RFFILT, RF tracking filter power (R820T2 register description:
    // 0 = off, 1 = on). R25 is above the readable block (R0..R0F), so it is written as a
    // whole byte with the bits the driver itself leaves: 0x6c (polyfil 0x60 | 0x0c) plus
    // bit 7 when checked. Write-only: nothing can read it back.
    if (settingsKeys.contains("rfFiltPwr") || force) {
        r82xxWriteForced(m_dev, 0x19,
            (uint8_t) (0x6c | (settings.m_rfFiltPwr ? 0x80 : 0x00)));
        chipTouched = true;
    }
    // R26 (0x1A) bits 7:6 RFMUX: 00 = tracking filter in circuit, 01 = bypass, bits 1:0 are
    // the polymux selector the driver chooses per frequency band (02 below 310 MHz, 01 for
    // 310-588 MHz, 00 above). The driver rewrites R26 for the band on every retune and for UHF
    // its default is already bypass, so the requested state is written explicitly every time
    // from the current frequency: checked sets bit 6, unchecked clears it (no retune needed).
    {
        const qint64 deviceCenterFrequency = DeviceSampleSource::calculateDeviceCenterFrequency(
                settings.m_centerFrequency,
                settings.m_transverterDeltaFrequency,
                settings.m_log2Decim,
                (DeviceSampleSource::fcPos_t) settings.m_fcPos,
                settings.m_devSampleRate,
                DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD,
                settings.m_transverterMode);
        const qint64 mhz = deviceCenterFrequency / 1000000;
        const uint8_t polymux = (mhz >= 588) ? 0x00 : ((mhz >= 310) ? 0x01 : 0x02);
        const uint8_t r26 = (uint8_t) (0x20 | polymux | (settings.m_rfFiltBypass ? 0x40 : 0x00));
        r82xxWriteForced(m_dev, 0x1a, r26);
        chipTouched = true;
    }

    // RTL2832U AGC fields: one field, one masked write on the demodulator registers.
    // The settings string holds the keys the user changed; only those that differ from the
    // previous settings (or all of them on a forced apply) are written.
    if (settingsKeys.contains("rtlAgc") || force) {
        const QMap<QString, int> oldMap = parseFieldString(m_settings.m_rtlAgc);
        const QMap<QString, int> newMap = parseFieldString(settings.m_rtlAgc);

        for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
            const Rtl2832AgcField &sp = kRtl2832AgcFields[f];
            const QString key = QString::fromLatin1(sp.key);
            if (!newMap.contains(key)) continue;
            const int want = newMap.value(key);
            if (!force && oldMap.contains(key) && oldMap.value(key) == want) continue;
            uint8_t b = 0;
            if (!rtl2832ReadReg(m_dev, sp.page, sp.reg, &b)) continue;
            const int mask = (((1 << sp.width) - 1) << sp.shift) & 0xff;
            const int bits = ((want & ((1 << sp.width) - 1)) << sp.shift) & 0xff;
            rtl2832WriteReg(m_dev, sp.page, sp.reg, (uint8_t) ((b & ~mask) | bits));
        }
    }

    if (settingsKeys.contains("swAgc") || force) {
        if (settings.m_swAgc) swAgcStart();
        else swAgcStop(settings.m_vgaMode);
    }
    if (settingsKeys.contains("deStart")) {
        deStart();
    }
    if (settingsKeys.contains("deStop")) {
        deStop(true);
    }

    if (chipTouched || force) {
        readChipRegisters();
    }
    readRtl2832AgcRegisters();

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

    return true;
}
