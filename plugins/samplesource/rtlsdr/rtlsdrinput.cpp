///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014-2015 John Greb <hexameron@spam.no>                         //
// Copyright (C) 2015-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2018 beta-tester <alpha-beta-release@gmx.net>                   //
// Copyright (C) 2022-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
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

#include <string.h>
#include <errno.h>

#include <QDebug>
#include <cmath>
#include <QPointer>
#include <QNetworkReply>
#include <QBuffer>
#include <QTimer>
#include <QThread>

#include "SWGDeviceSettings.h"
#include "SWGRtlSdrSettings.h"
#include "SWGDeviceState.h"
#include "SWGDeviceReport.h"
#include "SWGRtlSdrReport.h"

#include "rtlsdrinput.h"
#include "device/deviceapi.h"
#include "rtlsdrfields.h"
#include "rtlsdrgainmap.h"
#include "rtlsdrthread.h"
#include "dsp/dspcommands.h"
#ifdef ANDROID
#include "util/android.h"
#endif

#ifdef _WIN32
# ifndef NOMINMAX
#  define NOMINMAX
# endif
# include <windows.h>
#else
# include <dlfcn.h>
#endif

namespace {

} // namespace

MESSAGE_CLASS_DEFINITION(RTLSDRInput::MsgConfigureRTLSDR, Message)
MESSAGE_CLASS_DEFINITION(RTLSDRInput::MsgStartStop, Message)
MESSAGE_CLASS_DEFINITION(RTLSDRInput::MsgSaveReplay, Message)

const quint64 RTLSDRInput::frequencyLowRangeMin = 0UL;
const quint64 RTLSDRInput::frequencyLowRangeMax = 275000UL;
const quint64 RTLSDRInput::frequencyHighRangeMax = 2400000UL;
const int RTLSDRInput::sampleRateLowRangeMin = 225001;
const int RTLSDRInput::sampleRateLowRangeMax = 300000;
const int RTLSDRInput::sampleRateHighRangeMin = 900001;
const int RTLSDRInput::sampleRateHighRangeMax = 3200000;

RTLSDRInput::RTLSDRInput(DeviceAPI *deviceAPI) :
    m_deviceAPI(deviceAPI),
	m_settings(),
	m_dev(nullptr),
	m_rtlSDRThread(nullptr),
	m_workerGeneration(0),
	m_deviceNeedsReopen(false),
	m_handleLost(false),
	m_lastSampleBlockCount(0),
	m_sampleStallSeconds(0),
	m_handleOpen(false),
	m_deviceUnavailable(false),
	m_deviceDescription("RTLSDR"),
    m_tunerType(RTLSDR_TUNER_UNKNOWN),
    m_running(false),
    // Before openDevice() succeeds the tuner is unknown, and openDevice() sets
    // this only after the USB strings have been read. Left uninitialized it is
    // garbage when the open fails (dongle busy or gone), and the GUI turns that
    // into a frequency range whose minimum is above its maximum, which leaves
    // the frequency dial able to reach only the two clamp values.
    m_frequencyHighRangeMin(24000UL)
{
    m_sampleFifo.setLabel(m_deviceDescription);
    if (!openDevice()) {
        m_deviceUnavailable.store(true);
    }

    m_deviceAPI->setNbSourceStreams(1);

    m_networkManager = new QNetworkAccessManager();
    QObject::connect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &RTLSDRInput::networkManagerFinished
    );

    m_healthTimer.setInterval(1000);
    QObject::connect(&m_healthTimer, &QTimer::timeout, this, &RTLSDRInput::checkDeviceResponsive);
}

RTLSDRInput::~RTLSDRInput()
{
    qDebug("RTLSDRInput::~RTLSDRInput");
    m_healthTimer.stop();

    // A queued finished() signal can still carry a lambda that refers to this
    // object: a configuration reload deletes the source while the worker exits.
    // Drop the connection explicitly rather than relying on the receiver being
    // torn down in a particular order.
    if (m_rtlSDRThread) {
        QObject::disconnect(m_rtlSDRThread, nullptr, this, nullptr);
    }
    QObject::disconnect(
        m_networkManager,
        &QNetworkAccessManager::finished,
        this,
        &RTLSDRInput::networkManagerFinished
    );
    delete m_networkManager;

    // stop() joins the worker, records whether the stream reported a lost device, and
    // closes (or, for a lost device, abandons) the handle.
    stop();
}

void RTLSDRInput::destroy()
{
    delete this;
}

bool RTLSDRInput::openDevice()
{
    // The failure paths below must not call stop(): openDevice() runs from
    // start(), which holds m_mutex, and stop() takes the same non-recursive
    // mutex (self-deadlock freezes the DSP engine and with it the GUI). Nothing
    // is streaming at this point, so drop the half-open handle instead.
    if (m_dev != nullptr)
    {
        closeDevice();
    }

    char vendor[256];
    char product[256];
    char serial[256];
    int numberOfGains;

    // Keep the FIFO allocation across a reopen during in-place recovery: the DSP engine
    // keeps draining it while the device is reset, and setSize() clears the ring.
    if (m_sampleFifo.size() != (unsigned int) (96000 * 4)) {
        if (!m_sampleFifo.setSize(96000 * 4))
        {
            qCritical("RTLSDRInput::openDevice: Could not allocate SampleFifo");
            return false;
        }
    }

    m_sampleFifo.setWrittenSignalRateDivider(32);

    int device;

#ifdef ANDROID
    int fd;
    if ((fd = Android::openUSBDevice(m_deviceAPI->getSamplingDeviceSerial())) < 0)
    {
        qCritical("RTLSDRInput::openDevice: could not open USB device %s", qPrintable(m_deviceAPI->getSamplingDeviceSerial()));
        return false;
    }
    if ((rtlsdr_open_fd(&m_dev, fd)) < 0)
    {
        qCritical("RTLSDRInput::openDevice: could not open RTLSDR: %s", strerror(errno));
        return false;
    }
#else
    {
        const QString deviceSerial = m_deviceAPI->getSamplingDeviceSerial();
        if (!deviceSerial.isEmpty()) {
            device = rtlsdr_get_index_by_serial(qPrintable(deviceSerial));
        } else {
            device = -1;
        }

        if ((device < 0) && deviceSerial.isEmpty()) {
            const int count = rtlsdr_get_device_count();
            const int sequence = (int) m_deviceAPI->getSamplingDeviceSequence();
            if ((sequence >= 0) && (sequence < count)) {
                device = sequence;
                qWarning("RTLSDRInput::openDevice: sampling device serial is empty; using RTL-SDR #%d", device);
            } else if (count == 1) {
                device = 0;
                qWarning("RTLSDRInput::openDevice: sampling device serial is empty; using the only RTL-SDR");
            }
        }

        if (device < 0)
        {
            qCritical("RTLSDRInput::openDevice: could not get RTLSDR serial number %s (error %d, %u device(s) on bus)",
                    qPrintable(deviceSerial), device, rtlsdr_get_device_count());
            return false;
        }
    }

    if ((rtlsdr_open(&m_dev, device)) < 0)
    {
        m_dev = nullptr;
        m_handleOpen.store(false);
        qCritical("RTLSDRInput::openDevice: could not open RTLSDR #%d: %s", device, strerror(errno));
        return false;
    }
#endif

    // A fresh handle is now open. If a later setup step fails, closeDevice() must
    // close it normally instead of treating it as the old lost handle and
    // abandoning it; otherwise our own abandoned handle keeps the device claimed
    // and every later reopen fails with "could not get RTLSDR serial number".
    m_handleOpen.store(true);
    m_deviceNeedsReopen = false;
    m_handleLost = false;

    vendor[0] = '\0';
    product[0] = '\0';
    serial[0] = '\0';

    if ((rtlsdr_get_usb_strings(m_dev, vendor, product, serial)) < 0)
    {
        qCritical("RTLSDRInput::openDevice: error accessing USB device");
        closeDevice();
        return false;
    }

    m_tunerType = rtlsdr_get_tuner_type(m_dev);

    if (m_deviceAPI->getSamplingDeviceSerial().isEmpty() && (serial[0] != '\0')) {
        m_deviceAPI->setSamplingDeviceSerial(QString::fromUtf8(serial));
    }

    qInfo("RTLSDRInput::openDevice: open: %s %s, SN: %s Tuner: %s", vendor, product, serial, qPrintable(getTunerName()));
    m_deviceDescription = QString("%1 (SN %2)").arg(product).arg(serial);

    if ((vendor == QStringLiteral("RTLSDRBlog")) && (product == QStringLiteral("Blog V4"))) {
        m_frequencyHighRangeMin = 0;
    } else {
        m_frequencyHighRangeMin = 24000UL;
    }

    if ((rtlsdr_set_sample_rate(m_dev, 1152000)) < 0)
    {
        qCritical("RTLSDRInput::openDevice: could not set sample rate: 1152k S/s");
        closeDevice();
        return false;
    }

    if ((rtlsdr_set_tuner_gain_mode(m_dev, 1)) < 0)
    {
        qCritical("RTLSDRInput::openDevice: error setting tuner gain mode");
        closeDevice();
        return false;
    }

    if ((rtlsdr_set_agc_mode(m_dev, 0)) < 0)
    {
        qCritical("RTLSDRInput::openDevice: error setting agc mode");
        closeDevice();
        return false;
    }

    numberOfGains = rtlsdr_get_tuner_gains(m_dev, nullptr);

    if (numberOfGains < 0)
    {
        qCritical("RTLSDRInput::openDevice: error getting number of gain values supported");
        closeDevice();
        return false;
    }

    m_gains.resize(numberOfGains);

    if (rtlsdr_get_tuner_gains(m_dev, &m_gains[0]) < 0)
    {
        qCritical("RTLSDRInput::openDevice: error getting gain values");
        closeDevice();
        return false;
    }
    else
    {
        qDebug() << "RTLSDRInput::openDevice: " << m_gains.size() << "gains";
    }

    if ((rtlsdr_reset_buffer(m_dev)) < 0)
    {
        qCritical("RTLSDRInput::openDevice: could not reset USB EP buffers: %s", strerror(errno));
        closeDevice();
        return false;
    }

    return true;
}

void RTLSDRInput::init()
{
    applySettings(m_settings, QList<QString>(), true);
}

void RTLSDRInput::startWorkerLocked()
{
    qDebug("RTLSDRInput::start");

    m_rtlSDRThread = new RTLSDRThread(m_dev, &m_sampleFifo, &m_replayBuffer, m_settings, this);

    // rtlsdr_read_async() can return after a USB glitch, ending the worker on its
    // own. Identify the worker by a generation counter, and guard the receiver with a
    // QPointer: a configuration reload can delete this source while a finished()
    // signal is still queued.
    quint64 generation = ++m_workerGeneration;
    QPointer<RTLSDRInput> self(this);
    connect(m_rtlSDRThread, &QThread::finished, this, [this, self, generation]() {
        if (!self) {
            return; // the source was deleted while the signal was queued
        }

        bool engineStillRunning = false;
        {
            // This handler runs in the source's thread while start() and stop()
            // run in the DSP engine thread. Take the same mutex as they do, so
            // an exit that overlaps a restart cannot clear the new worker.
            QMutexLocker mutexLocker(&m_mutex);
            if (generation != m_workerGeneration) {
                return; // worker was already replaced or stopped normally
            }
            // Join the control thread before dropping the pointer; the worker also does
            // this at the end of run(), and it is idempotent.
            bool lost = false;
            if (m_rtlSDRThread) {
                const float lastGainDb = m_rtlSDRThread->swAgcGainDb();
                if (m_rtlSDRThread->swAgcActive() && lastGainDb >= 0.0f) {
                    m_settings.m_swAgcGainDb = lastGainDb;
                }
                lost = m_rtlSDRThread->errorExit() || m_rtlSDRThread->deviceLost();
                m_rtlSDRThread->shutdownControl();
            }
            m_rtlSDRThread = nullptr;
            m_running = false; // allow an explicit Run to create a new worker
            // librtlsdr leaves its async transfers in an unusable state when
            // rtlsdr_read_async() returns after a USB error (dev_lost). Reusing
            // that handle crashes in libusb, so force a close/reopen before
            // streaming again.
            m_deviceNeedsReopen = true;
            m_handleLost = lost;
            m_deviceUnavailable.store(true);
            engineStillRunning = (m_deviceAPI->state() == DeviceAPI::StRunning);
        }

        QMetaObject::invokeMethod(this, [this]() {
            m_healthTimer.stop();
        }, Qt::QueuedConnection);

        if (engineStillRunning) {
            qWarning("RTLSDRInput: USB error; streaming stopped. Replug the dongle, then press Run.");
            m_deviceAPI->getDeviceEngineInputMessageQueue()->push(new DSPAcquisitionError(
                QStringLiteral("RTL-SDR USB stream stopped. Press Run to retry; if it cannot open, unplug and replug the dongle, then press Run.")));
        } else {
            qWarning("RTLSDRInput: USB error; streaming stopped");
        }
    });
    // connect deleteLater after the handler above so the handler runs first and
    // clears m_rtlSDRThread while the object is still alive
    connect(m_rtlSDRThread, &QThread::finished, m_rtlSDRThread, &QObject::deleteLater);

    m_lastSampleBlockCount = 0;
    m_sampleStallSeconds = 0;
    m_rtlSDRThread->startWork();
    m_running = true;
    m_workerElapsed.start();

    // The worker's constructor already applied these settings on the control thread,
    // before streaming started. Applying them again here queued a second full force
    // apply (tuner re-init, retune, FIR upload, raw register reads) on top of the live
    // bulk stream, which is when the control endpoint stalls (-9) began.
    if (m_guiMessageQueue) {
        // Refresh the GUI's device capabilities and Run button on every (re)start.
        m_guiMessageQueue->push(MsgStartStop::create(true));
    }

    // Watch the link for the whole run. start() can run on the DSP engine thread while
    // RTLSDRInput (and its QTimer) lives in the GUI thread, so arm the timer in the
    // object's own thread.
    QMetaObject::invokeMethod(this, [this]() {
        if (m_running) {
            m_healthTimer.start(1000);
        }
    }, Qt::QueuedConnection);
}

bool RTLSDRInput::start()
{
	QMutexLocker mutexLocker(&m_mutex);

    if (m_running) {
        return true;
    }

    if (m_deviceNeedsReopen)
    {
        qDebug("RTLSDRInput::start: reopening device after read error");
        // closeDevice() also clears a handle that is already closed: a previous
        // failed open leaves m_dev null, and the reopen has to happen before the
        // null check below or Run could never succeed.
        closeDevice();

        if (!openDevice()) {
            m_deviceUnavailable.store(true);
            return false;
        }

        m_deviceNeedsReopen = false;
    }

    if (!m_dev) {
        // The constructor may have failed to open the device (or a previous
        // open attempt failed). Pressing Run retries the open explicitly.
        if (!openDevice()) {
            m_deviceUnavailable.store(true);
            return false;
        }
        m_deviceNeedsReopen = false;
    }

    m_deviceUnavailable.store(false);
    startWorkerLocked();
	return true;
}

void RTLSDRInput::reportDeviceFailure(const QString& errorMessage)
{
    qWarning("RTLSDRInput: %s", qPrintable(errorMessage));
    m_deviceUnavailable.store(true);
    if (MessageQueue *queue = m_deviceAPI->getDeviceEngineInputMessageQueue()) {
        queue->push(new DSPAcquisitionError(errorMessage));
    }
}

void RTLSDRInput::checkDeviceResponsive()
{
    int errors = 0;
    bool noSamples = false;

    {
        QMutexLocker mutexLocker(&m_mutex);

        if (!m_running || !m_rtlSDRThread) {
            return;
        }
        // Only persistent control-link failures count as a lost device. A rejected
        // tune (PLL lock failure) is handled by the settings rollback and must not
        // tear down a working stream.
        const int rawErrors = m_rtlSDRThread->rawControlErrors();
        if (rawErrors >= 4) {
            errors = rawErrors;
        } else {
            // A hot unplug can leave the reopened handle "running" with no USB error while
            // no sample callbacks arrive, leaving the GUI frozen at the last levels. Watch
            // the callback block counter as well as the control-link error count.
            const quint64 blocks = m_rtlSDRThread->sampleBlockCount();
            if (blocks != m_lastSampleBlockCount) {
                m_lastSampleBlockCount = blocks;
                m_sampleStallSeconds = 0;
                return;
            }
            if (!m_workerElapsed.isValid() || (m_workerElapsed.elapsed() < 4000)) {
                return; // startup / configuration grace period
            }
            if (++m_sampleStallSeconds < 4) {
                return;
            }
            noSamples = true;
        }

        m_healthTimer.stop();
        RTLSDRThread *worker = m_rtlSDRThread;
        m_rtlSDRThread = nullptr;
        ++m_workerGeneration; // ignore the finished() signal from this stop
        if (worker) {
            worker->stopWork();
            worker->shutdownControl();
            // A control-transfer stall or stalled stream on a device that is still on
            // the bus is cancelled cleanly, so its handle can be closed and the USB
            // interface claim released before the reopen. Only dev_lost poisons it.
            m_handleLost = worker->errorExit() || worker->deviceLost();
        }
        m_running = false;
        m_deviceNeedsReopen = true;
        m_deviceUnavailable.store(true);
        m_sampleStallSeconds = 0;
    }

    if (errors > 0) {
        qCritical("RTLSDRInput::checkDeviceResponsive: %d control transfer(s) failed, stopping", errors);
    } else if (noSamples) {
        qCritical("RTLSDRInput::checkDeviceResponsive: no sample blocks received, stopping");
    }

    reportDeviceFailure(QStringLiteral(
        "RTL-SDR stopped responding. Press Run to retry; if it cannot open, unplug and replug the dongle, then press Run."));
}

void RTLSDRInput::closeDevice()
{
    // Never close/free the librtlsdr handle while the control thread can still issue a
    // usb control transfer. stopWork() joins the control thread before cancelling the read.
    if (m_rtlSDRThread) {
        m_rtlSDRThread->stopWork();
        m_rtlSDRThread->shutdownControl();
    }

    if (m_dev != nullptr)
    {
        // A handle left behind by a failed async read (m_deviceNeedsReopen) is not safe
        // for any USB access: rtlsdr_close() faults in libusb_close() (dump 8820), and
        // trying rtlsdr_deinit_baseband() on it faults in libusb_free_transfer() inside
        // the control transfer (dump 27724). Abandon the handle without touching the
        // USB stack; openDevice() creates a fresh one when the device re-enumerates.
        if (!m_handleLost)
        {
            rtlsdr_close(m_dev);
        }
        else
        {
            qWarning("RTLSDRInput::closeDevice: handle from lost device, abandoning it without USB access");
        }

        m_dev = nullptr;
    }

    m_handleOpen.store(false);
    m_deviceDescription.clear();
}

static bool rtlsdrSettingsKeyEquals(const RTLSDRSettings& a, const RTLSDRSettings& b, const QString& key)
{
    if (key == QLatin1String("centerFrequency")) return a.m_centerFrequency == b.m_centerFrequency;
    if (key == QLatin1String("centerFrequencyNormal")) return a.m_centerFrequencyNormal == b.m_centerFrequencyNormal;
    if (key == QLatin1String("centerFrequencyDs")) return a.m_centerFrequencyDs == b.m_centerFrequencyDs;
    if (key == QLatin1String("fcPos")) return a.m_fcPos == b.m_fcPos;
    if (key == QLatin1String("log2Decim")) return a.m_log2Decim == b.m_log2Decim;
    if (key == QLatin1String("transverterMode")) return a.m_transverterMode == b.m_transverterMode;
    if (key == QLatin1String("transverterDeltaFrequency")) {
        return a.m_transverterDeltaFrequency == b.m_transverterDeltaFrequency;
    }
    if (key == QLatin1String("devSampleRate")) return a.m_devSampleRate == b.m_devSampleRate;
    if (key == QLatin1String("lowSampleRate")) return a.m_lowSampleRate == b.m_lowSampleRate;
    if (key == QLatin1String("rfBandwidth")) return a.m_rfBandwidth == b.m_rfBandwidth;
    if (key == QLatin1String("loPpmCorrection")) return a.m_loPpmCorrection == b.m_loPpmCorrection;
    return false;
}

void RTLSDRInput::rollbackThreadSettings(const RTLSDRSettings& attempted, const RTLSDRSettings& accepted,
        const QStringList& failedKeys)
{
    QStringList revertKeys;
    for (const QString& key : failedKeys) {
        // A newer request may already have replaced the failed value; do not undo it.
        if (rtlsdrSettingsKeyEquals(m_settings, attempted, key)
                && !rtlsdrSettingsKeyEquals(m_settings, accepted, key)) {
            revertKeys.append(key);
        }
    }
    if (revertKeys.isEmpty()) {
        return;
    }

    m_settings.applySettings(revertKeys, accepted);

    if (m_guiMessageQueue) {
        MsgConfigureRTLSDR* messageToGUI = MsgConfigureRTLSDR::create(m_settings, revertKeys, false);
        m_guiMessageQueue->push(messageToGUI);
    }

    const bool forwardChange = revertKeys.contains("centerFrequency")
        || revertKeys.contains("fcPos")
        || revertKeys.contains("log2Decim")
        || revertKeys.contains("devSampleRate")
        || revertKeys.contains("transverterMode")
        || revertKeys.contains("transverterDeltaFrequency");
    if (forwardChange) {
        int sampleRate = m_settings.m_devSampleRate / (1 << m_settings.m_log2Decim);
        auto *notif = new DSPSignalNotification(sampleRate, m_settings.m_centerFrequency);
        m_deviceAPI->getDeviceEngineInputMessageQueue()->push(notif);
    }

    qWarning("RTLSDRInput: hardware kept previous settings; rolled back: %s",
             qPrintable(revertKeys.join(",")));
}

void RTLSDRInput::stop()
{
	QMutexLocker mutexLocker(&m_mutex);

    QMetaObject::invokeMethod(this, [this]() {
        m_healthTimer.stop();
    }, Qt::QueuedConnection);

    if (!m_running && !m_rtlSDRThread && !m_dev) {
        return;
    }

    qDebug("RTLSDRInput::stop");

	if (m_rtlSDRThread)
	{
        const float lastGainDb = m_rtlSDRThread->swAgcGainDb();
        if (m_rtlSDRThread->swAgcActive() && lastGainDb >= 0.0f) {
            m_settings.m_swAgcGainDb = lastGainDb;
        }
        RTLSDRThread *worker = m_rtlSDRThread;
        worker->stopWork();
        worker->shutdownControl();
        // Check after the join: if the stream actually saw dev_lost, the handle is
        // poisoned and must be abandoned. A clean cancel keeps it safe to close so the
        // USB interface claim is released for the next open.
        if (worker->errorExit() || worker->deviceLost()) {
            m_handleLost = true;
            m_deviceNeedsReopen = true;
        }
		m_rtlSDRThread = nullptr; // Deleted automatically when thread finishes
	}

	++m_workerGeneration; // ignore the finished() signal from this normal stop
	m_running = false;

    // Stop must release the USB device and power the tuner down. The next Start opens
    // and initialises a fresh handle, which also resets a dongle left in a bad state
    // instead of reusing a wedged handle.
    closeDevice();
}

QByteArray RTLSDRInput::serialize() const
{
    RTLSDRSettings settings = m_settings;
    if (m_rtlSDRThread) {
        const float lastGainDb = m_rtlSDRThread->swAgcGainDb();
        if (m_rtlSDRThread->swAgcActive() && lastGainDb >= 0.0f) {
            settings.m_swAgcGainDb = lastGainDb;
        }
    }
    return settings.serialize();
}

bool RTLSDRInput::deserialize(const QByteArray& data)
{
    bool success = true;

    if (!m_settings.deserialize(data))
    {
        m_settings.resetToDefaults();
        success = false;
    }

    MsgConfigureRTLSDR* message = MsgConfigureRTLSDR::create(m_settings, QList<QString>(), true);
    m_inputMessageQueue.push(message);

    if (m_guiMessageQueue)
    {
        MsgConfigureRTLSDR* messageToGUI = MsgConfigureRTLSDR::create(m_settings, QList<QString>(), true);
        m_guiMessageQueue->push(messageToGUI);
    }

    return success;
}

const QString& RTLSDRInput::getDeviceDescription() const
{
	return m_deviceDescription;
}

int RTLSDRInput::getSampleRate() const
{
	int rate = m_settings.m_devSampleRate;
	return (rate / (1<<m_settings.m_log2Decim));
}

quint64 RTLSDRInput::getCenterFrequency() const
{
	return m_settings.m_centerFrequency;
}

void RTLSDRInput::setCenterFrequency(qint64 centerFrequency)
{
    RTLSDRSettings settings = m_settings;
    settings.m_centerFrequency = centerFrequency;
    QStringList keys{"centerFrequency"};
    if (settings.m_noModMode) {
        settings.m_centerFrequencyDs = centerFrequency;
        keys.append("centerFrequencyDs");
    } else {
        settings.m_centerFrequencyNormal = centerFrequency;
        keys.append("centerFrequencyNormal");
    }

    MsgConfigureRTLSDR* message = MsgConfigureRTLSDR::create(settings, keys, false);
    m_inputMessageQueue.push(message);

    if (m_guiMessageQueue)
    {
        MsgConfigureRTLSDR* messageToGUI = MsgConfigureRTLSDR::create(settings, keys, false);
        m_guiMessageQueue->push(messageToGUI);
    }
}

bool RTLSDRInput::handleMessage(const Message& message)
{
    if (MsgConfigureRTLSDR::match(message))
    {
        auto& conf = (const MsgConfigureRTLSDR&) message;
        qDebug() << "RTLSDRInput::handleMessage: MsgConfigureRTLSDR";

        bool success = applySettings(conf.getSettings(), conf.getSettingsKeys(), conf.getForce());

        if (!success)
        {
            qDebug("RTLSDRInput::handleMessage: config error");
        }

        return true;
    }
    else if (MsgStartStop::match(message))
    {
        auto& cmd = (const MsgStartStop&) message;
        qDebug() << "RTLSDRInput::handleMessage: MsgStartStop: " << (cmd.getStartStop() ? "start" : "stop");

        if (cmd.getStartStop())
        {
            if (m_deviceAPI->initDeviceEngine()) {
                m_deviceAPI->startDeviceEngine();
            }
        }
        else
        {
            m_deviceAPI->stopDeviceEngine();
        }

        if (m_settings.m_useReverseAPI) {
            webapiReverseSendStartStop(cmd.getStartStop());
        }

        return true;
    }
    else if (MsgSaveReplay::match(message))
    {
        auto& cmd = (const MsgSaveReplay&) message;
        m_replayBuffer.save(cmd.getFilename(), m_settings.m_devSampleRate, getCenterFrequency());
        return true;
    }
    else
    {
        return false;
    }
}

static void rtlsdrEnforceStockFallback(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        bool revertRawFields,
        QStringList *changedKeys);
static void rtlsdrFreezeSwAgcStages(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        const QStringList& requestedKeys,
        QStringList *changedKeys,
        int appliedLna,
        int appliedMix,
        int appliedWord);
static void rtlsdrKeepSwAgcStageOwnership(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        const QStringList& keys);
static QStringList rtlsdrClearStaleManualIfNco(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        const QStringList& keys);

bool RTLSDRInput::applySettings(const RTLSDRSettings& settingsIn, const QList<QString>& settingsKeys, bool force)
{
    RTLSDRSettings settings = settingsIn;

    // Stock librtlsdr fallback: force SAGC off and reject raw-register-only changes so the
    // settings, the GUI and the WebAPI never claim controls that have no backing registers.
    QStringList fallbackKeys;
    if (!hasRawRegisterAccess()) {
        rtlsdrEnforceStockFallback(settings, m_settings, !force, &fallbackKeys);
    } else {
        // Turning SAGC off must freeze the last stages the loop applied, not revert to old
        // manual positions; while SAGC owns the stages raw stage edits are ignored.
        rtlsdrFreezeSwAgcStages(settings, m_settings, settingsKeys, &fallbackKeys,
                getSwAgcLnaApplied(), getSwAgcMixApplied(), getSwAgcAppliedWord());
        rtlsdrKeepSwAgcStageOwnership(settings, m_settings, settingsKeys);
    }

    // Drop a carried-over manual IF NCO word whenever the tuner IF/frequency/decimation changes;
    // otherwise the stale absolute word is re-applied after the driver has moved int_freq and
    // reports a tuning offset that changes with RFBW until Reset NCO.
    const QStringList ncoClearedKeys = rtlsdrClearStaleManualIfNco(settings, m_settings, settingsKeys);

    // Keep values the device cannot use out of the pipeline, and out of the GUI and the API
    // response. The Web API accepts whatever JSON it is given, and an out of range sample rate
    // used to travel all the way through: the driver refused it, the DSP was told rate=-1, the
    // spectrum was built with a negative span, and the channel stayed unusable afterwards.
    QList<QString> normalisedKeys = settings.normalise();
    QStringList effectiveKeys(settingsKeys);
    for (const QString &key : ncoClearedKeys) {
        if (!effectiveKeys.contains(key)) effectiveKeys.append(key);
    }
    for (const QString &key : normalisedKeys) {
        if (!effectiveKeys.contains(key)) effectiveKeys.append(key);
    }
    for (const QString &key : fallbackKeys) {
        if (!effectiveKeys.contains(key)) effectiveKeys.append(key);
    }

    // Follow the original librtlsdr R820T band table whenever the frequency is chosen (or on a
    // forced load): the tracking filter is in circuit below 310 MHz and bypassed at 310 MHz
    // and above. The driver applies the table to the LO frequency (RF + IF), and Blog V4/V4L
    // dongles upconvert and force bypass at HF, so mirror that decision here for the UI switch.
    if (force || settingsKeys.contains("centerFrequency")
        || settingsKeys.contains("devSampleRate")
        || settingsKeys.contains("log2Decim")
        || settingsKeys.contains("fcPos")
        || settingsKeys.contains("transverterMode")
        || settingsKeys.contains("transverterDeltaFrequency"))
    {
        const qint64 deviceFreq = DeviceSampleSource::calculateDeviceCenterFrequency(
                settings.m_centerFrequency,
                settings.m_transverterDeltaFrequency,
                settings.m_log2Decim,
                (DeviceSampleSource::fcPos_t) settings.m_fcPos,
                settings.m_devSampleRate,
                DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD,
                settings.m_transverterMode);
        const bool blogV4 = m_deviceDescription.contains(QStringLiteral("Blog V4"));
        const qint64 effectiveBw = (settings.m_rfBandwidth > 0)
                ? settings.m_rfBandwidth : settings.m_devSampleRate;
        const bool bandBypass = rtlSdrDefaultRfFilterBypassForTuning(
                (quint64) deviceFreq, effectiveBw, blogV4);

        if (settings.m_rfFiltBypass != bandBypass)
        {
            settings.m_rfFiltBypass = bandBypass;

            if (!normalisedKeys.contains(QStringLiteral("rfFiltBypass"))) {
                normalisedKeys.append(QStringLiteral("rfFiltBypass"));
            }
            if (!effectiveKeys.contains(QStringLiteral("rfFiltBypass"))) {
                effectiveKeys.append(QStringLiteral("rfFiltBypass"));
            }
        }
    }

    // The GUI keeps its own copy of the settings. If a restored configuration carried a value the
    // device cannot use, hand it the corrected fields only: a forced copy of everything would also
    // overwrite an edit - a frequency change, say - made while this reply was in flight.
    QStringList guiKeys(normalisedKeys);
    for (const QString &key : ncoClearedKeys) {
        if (!guiKeys.contains(key)) guiKeys.append(key);
    }
    for (const QString &key : fallbackKeys) {
        if (!guiKeys.contains(key)) guiKeys.append(key);
    }
    if (!guiKeys.isEmpty() && m_guiMessageQueue)
    {
        MsgConfigureRTLSDR *msgToGUI = MsgConfigureRTLSDR::create(settings, guiKeys, false);
        m_guiMessageQueue->push(msgToGUI);
    }

    qDebug() << "RTLSDRInput::applySettings: force: " << force << settings.getDebugString(effectiveKeys, force);
    bool forwardChange = false;

    if (settingsKeys.contains("dcBlock") || settingsKeys.contains("iqImbalance") || force)
    {
        m_deviceAPI->configureCorrections(settings.m_dcBlock, settings.m_iqImbalance);
        qDebug("RTLSDRInput::applySettings: corrections: DC block: %s IQ imbalance: %s",
                settings.m_dcBlock ? "true" : "false",
                settings.m_iqImbalance ? "true" : "false");
    }

    if (settingsKeys.contains("devSampleRate") || force)
    {
        if (settings.m_devSampleRate != m_settings.m_devSampleRate) {
            m_replayBuffer.clear();
        }
    }

    if (settingsKeys.contains("centerFrequency")
        || settingsKeys.contains("fcPos")
        || settingsKeys.contains("log2Decim")
        || settingsKeys.contains("devSampleRate")
        || settingsKeys.contains("transverterMode")
        || settingsKeys.contains("transverterDeltaFrequency")
        || force)
    {
        forwardChange = true;
    }

    if (settings.m_useReverseAPI)
    {
        bool fullUpdate = (settingsKeys.contains("useReverseAPI") && settings.m_useReverseAPI) ||
            settingsKeys.contains("reverseAPIAddress") ||
            settingsKeys.contains("reverseAPIPort") ||
            settingsKeys.contains("reverseAPIDeviceIndex");
        webapiReverseSendSettings(settingsKeys, settings, fullUpdate || force);
    }

    if (m_rtlSDRThread)
    {
        MsgConfigureRTLSDR* message = MsgConfigureRTLSDR::create(settings, effectiveKeys, force);
        m_rtlSDRThread->getInputMessageQueue()->push(message);
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(effectiveKeys, settings);
    }

    if (settingsKeys.contains("replayLength") || settingsKeys.contains("devSampleRate") || force) {
        m_replayBuffer.setSize(m_settings.m_replayLength, m_settings.m_devSampleRate);
    }

    if (settingsKeys.contains("replayOffset") || settingsKeys.contains("devSampleRate")  || force) {
        m_replayBuffer.setReadOffset(((unsigned)(m_settings.m_replayOffset * (float) m_settings.m_devSampleRate)) * 2);
    }

    if (settingsKeys.contains("replayLoop") || force) {
        m_replayBuffer.setLoop(m_settings.m_replayLoop);
    }

    if (forwardChange)
    {
        int sampleRate = m_settings.m_devSampleRate/(1<<m_settings.m_log2Decim);
        auto *notif = new DSPSignalNotification(sampleRate, m_settings.m_centerFrequency);
        m_deviceAPI->getDeviceEngineInputMessageQueue()->push(notif);
    }

    return true;
}


float RTLSDRInput::getPeakDbfs() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->peakDbfs() : 0.0f;
}

float RTLSDRInput::getRmsDbfs() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->rmsDbfs() : 0.0f;
}

float RTLSDRInput::getClipPercent() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->clipPercent() : 0.0f;
}

void RTLSDRInput::getMagSqLevels(double& avg, double& peak, int& nbSamples)
{
    if (m_rtlSDRThread) {
        m_rtlSDRThread->getMagSqLevels(avg, peak, nbSamples);
    } else {
        avg = 1e-12;
        peak = 1e-12;
        nbSamples = 1;
    }
}

float RTLSDRInput::getLatchedPeakDbfs() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->latchedPeakDbfs() : -120.0f;
}

float RTLSDRInput::getLatchedRmsDbfs() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->latchedRmsDbfs() : -120.0f;
}

float RTLSDRInput::getLatchedClipPercent() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->latchedClipPercent() : 0.0f;
}

float RTLSDRInput::getWindowPeakDbfs() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->windowPeakDbfs() : -120.0f;
}

float RTLSDRInput::getWindowRmsDbfs() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->windowRmsDbfs() : -120.0f;
}

float RTLSDRInput::getWindowClipPercent() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->windowClipPercent() : 0.0f;
}

int RTLSDRInput::getAppliedGain() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->appliedGain() : 0;
}

QString RTLSDRInput::getTunerName() const
{
    const static QStringList names = {"Unknown", "E4000", "FC0012", "FC0013", "FC2580", "R820T", "R828D"};

    const int tunerType = (int) m_tunerType;

    if (tunerType >= 0 && tunerType < names.size()) {
        return names[tunerType];
    } else {
        return names[0];
    }
}

void RTLSDRInput::set_ds_mode(int on)
{
	const int rc = rtlsdr_set_direct_sampling(m_dev, on);
	if (rc < 0) {
		qWarning("RTLSDRInput::set_ds_mode: rtlsdr_set_direct_sampling(%d) failed (error %d)", on, rc);
	}
}

int RTLSDRInput::webapiSettingsGet(
                SWGSDRangel::SWGDeviceSettings& response,
                QString& errorMessage)
{
    (void) errorMessage;
    response.setRtlSdrSettings(new SWGSDRangel::SWGRtlSdrSettings());
    response.getRtlSdrSettings()->init();
    webapiFormatDeviceSettings(response, m_settings, hasRawRegisterAccess());
    return 200;
}

// The stock Web API gain value (tenths of a dB of common per-stage target gain) maps onto
// the R820T stages with the same parallel equalised ladder as the GUI Gain slider
// (rtlsdrgainmap.h). With SAGC on, only LNA and MIX are set and the VGA is left to SAGC.

static QString rtlsdrPinWordString(const QString &s, int word)
{
    word = qBound(kR82xxIfAgcRawMin, word, kR82xxIfAgcRawMax);
    const int raw = word & 0x3fff;
    QString out = fieldStringSet(s, QStringLiteral("if_agc_man"), 1);
    out = fieldStringSet(out, QStringLiteral("if_agc_man_hi"), (raw >> 8) & 0x3f);
    out = fieldStringSet(out, QStringLiteral("if_agc_man_lo"), raw & 0xff);
    return out;
}

// Stock librtlsdr has none of the raw R82xx/RTL2832U register exports. In that fallback the
// plugin must not pretend that register-backed settings were applied: SAGC is forced off,
// raw-only fields stay at their previous values, and only the stock tuner gain / DAGC /
// tuning paths are used. (lnaGainMode is kept because the stock fallback uses it as the
// manual/auto selector for rtlsdr_set_tuner_gain_mode.)
static void rtlsdrEnforceStockFallback(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        bool revertRawFields,
        QStringList *changedKeys)
{
    auto mark = [&](const QString& key) {
        if (changedKeys && !changedKeys->contains(key)) changedKeys->append(key);
    };
    if (settings.m_swAgc) {
        settings.m_swAgc = false;
        mark(QStringLiteral("swAgc"));
    }
    if (settings.m_agcMode != RTLSDRSettings::AGC_MODE_OFF) {
        settings.m_agcMode = RTLSDRSettings::AGC_MODE_OFF;
        mark(QStringLiteral("agcMode"));
    }
    if (!revertRawFields) return;
#define RTLSDR_STOCK_REVERT(field, key) \
    if (settings.field != previous.field) { settings.field = previous.field; mark(QStringLiteral(key)); }
    RTLSDR_STOCK_REVERT(m_lnaGain, "lnaGain")
    RTLSDR_STOCK_REVERT(m_mixGain, "mixGain")
    RTLSDR_STOCK_REVERT(m_mixGainMode, "mixGainMode")
    RTLSDR_STOCK_REVERT(m_vgaCode, "vgaCode")
    RTLSDR_STOCK_REVERT(m_vgaMode, "vgaMode")
    RTLSDR_STOCK_REVERT(m_rtlAgc, "rtlAgc")
    RTLSDR_STOCK_REVERT(m_agcClock, "agcClock")
    RTLSDR_STOCK_REVERT(m_pdet1Enable, "pdet1Enable")
    RTLSDR_STOCK_REVERT(m_pdet3Enable, "pdet3Enable")
    RTLSDR_STOCK_REVERT(m_agcClockEnable, "agcClockEnable")
    RTLSDR_STOCK_REVERT(m_pdet3Gain, "pdet3Gain")
    RTLSDR_STOCK_REVERT(m_pdet1Gain, "pdet1Gain")
    RTLSDR_STOCK_REVERT(m_pdet2Gain, "pdet2Gain")
    RTLSDR_STOCK_REVERT(m_pdetClock, "pdetClock")
    RTLSDR_STOCK_REVERT(m_filterExt, "filterExtEnable")
    RTLSDR_STOCK_REVERT(m_lnaVthHigh, "lnaVthHigh")
    RTLSDR_STOCK_REVERT(m_lnaVthLow, "lnaVthLow")
    RTLSDR_STOCK_REVERT(m_mixVthHigh, "mixVthHigh")
    RTLSDR_STOCK_REVERT(m_mixVthLow, "mixVthLow")
    RTLSDR_STOCK_REVERT(m_rfFiltPwr, "rfFiltPwr")
    RTLSDR_STOCK_REVERT(m_rfFiltBypass, "rfFiltBypass")
    RTLSDR_STOCK_REVERT(m_swAgcTargetDb, "swAgcTarget")
    RTLSDR_STOCK_REVERT(m_swAgcTargetTenths, "swAgcTarget")
    RTLSDR_STOCK_REVERT(m_swAgcProfile, "swAgcProfile")
    RTLSDR_STOCK_REVERT(m_swAgcCustom, "swAgcCustom")
    RTLSDR_STOCK_REVERT(m_firProfile, "firProfile")
    RTLSDR_STOCK_REVERT(m_firTaps, "firTaps")
#undef RTLSDR_STOCK_REVERT
}

// When SAGC is switched off (or DAGC is turned on, which stops SAGC), the hardware keeps the
// last stages the loop applied. Carry those applied values into the settings and keys so the
// GUI, WebAPI and thread all freeze the same LNA/MIX/VGA values instead of restoring the old
// pre-SAGC manual positions.
static void rtlsdrFreezeSwAgcStages(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        const QStringList& requestedKeys,
        QStringList *changedKeys,
        int appliedLna,
        int appliedMix,
        int appliedWord)
{
    const bool wasOn = previous.m_swAgc && !previous.m_agc;
    const bool nowOn = settings.m_swAgc && !settings.m_agc;
    if (!wasOn || nowOn) {
        return;
    }
    auto mark = [&](const QString& key) {
        if (changedKeys && !changedKeys->contains(key)) changedKeys->append(key);
    };
    if (!requestedKeys.contains(QStringLiteral("lnaGain"))) {
        if (appliedLna >= 0 && appliedLna <= 15) {
            settings.m_lnaGain = appliedLna;
            mark(QStringLiteral("lnaGain"));
        }
    }
    if (!requestedKeys.contains(QStringLiteral("mixGain"))) {
        if (appliedMix >= 0 && appliedMix <= 15) {
            settings.m_mixGain = appliedMix;
            mark(QStringLiteral("mixGain"));
        }
    }
    if (!requestedKeys.contains(QStringLiteral("rtlAgc"))) {
        if (appliedWord >= kR82xxIfAgcRawMin && appliedWord <= kR82xxIfAgcRawMax) {
            settings.m_rtlAgc = rtlsdrPinWordString(settings.m_rtlAgc, appliedWord);
            mark(QStringLiteral("rtlAgc"));
        }
    }
    if (!requestedKeys.contains(QStringLiteral("vgaMode"))) {
        settings.m_vgaMode = true;
        mark(QStringLiteral("vgaMode"));
    }
}

// Merge explicit manual IF NCO bytes from an incoming rtlAgc string into the previous one.
// Used while SAGC owns the IF_AGC_MAN word: the AGC fields stay under SAGC control, but the
// manual p1_19/p1_1a/p1_1b experiment levers are not silently discarded. When the incoming
// message explicitly carries the rtlAgc key, its absence of those keys clears the override
// (the Reset NCO button); messages that do not touch rtlAgc keep the previous override.
static QString rtlsdrMergeManualIfNcoFields(
        const QString &previous, const QString &incoming, bool explicitRtlAgc)
{
    QString merged = previous;
    const char *keys[] = { "p1_19", "p1_1a", "p1_1b" };
    if (explicitRtlAgc) {
        for (const char *k : keys) {
            merged = fieldStringRemove(merged, QString::fromLatin1(k));
        }
    }
    const QMap<QString, int> in = parseFieldString(incoming);
    for (const char *k : keys) {
        const QString key = QString::fromLatin1(k);
        if (in.contains(key)) {
            merged = fieldStringSet(merged, key, in.value(key));
        }
    }
    return merged;
}

// A manual IF NCO override (rtlAgc p1_19/p1_1a/p1_1b) is a one-shot correction tied to the
// current R820T IF centre. r82xx_set_bandwidth changes int_freq when RFBW changes, and retuning
// changes the PLL error, so carrying an old absolute NCO word across a tuning/RFBW/decimation/
// sample-rate/PPM change applies a stale DDC offset (observed as tuning error that changes with
// RFBW, e.g. 27 kHz) until Reset NCO rewrites the driver base word. Strip only carried-over
// fields (same value as the previous settings); an explicitly changed value in the same request
// is still allowed through.
static bool rtlsdrSameManualNcoField(
        const QString &incoming,
        const QString &previous,
        const QString &key)
{
    const QMap<QString, int> in = parseFieldString(incoming);
    if (!in.contains(key)) {
        return false;
    }
    const QMap<QString, int> prev = parseFieldString(previous);
    return prev.contains(key) && prev.value(key) == in.value(key);
}

static QStringList rtlsdrClearStaleManualIfNco(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        const QStringList& keys)
{
    QStringList changed;
    const bool tuningChange = keys.contains(QStringLiteral("centerFrequency"))
            || keys.contains(QStringLiteral("fcPos"))
            || keys.contains(QStringLiteral("log2Decim"))
            || keys.contains(QStringLiteral("devSampleRate"))
            || keys.contains(QStringLiteral("rfBandwidth"))
            || keys.contains(QStringLiteral("loPpmCorrection"))
            || keys.contains(QStringLiteral("transverterMode"))
            || keys.contains(QStringLiteral("transverterDeltaFrequency"))
            || keys.contains(QStringLiteral("noModMode"));
    if (!tuningChange) {
        return changed;
    }

    const char *ncoKeys[] = { "p1_19", "p1_1a", "p1_1b" };
    for (const char *rawKey : ncoKeys) {
        const QString key = QString::fromLatin1(rawKey);
        if (rtlsdrSameManualNcoField(settings.m_rtlAgc, previous.m_rtlAgc, key)) {
            settings.m_rtlAgc = fieldStringRemove(settings.m_rtlAgc, key);
            if (!changed.contains(QStringLiteral("rtlAgc"))) {
                changed.append(QStringLiteral("rtlAgc"));
            }
        }
    }
    return changed;
}

// While SAGC remains active it owns the LNA, MIX and VGA stage fields; raw stage edits through
// the WebAPI or a stale GUI message are ignored (AGC mode bits remain editable so the hardware
// LNA/MIX AGC checkboxes still work while SAGC is on). Compare values rather than only watching
// the keys: a full settings object from an unrelated GUI edit can carry stale stage values
// without those keys in its changed-key list.
static void rtlsdrKeepSwAgcStageOwnership(
        RTLSDRSettings& settings,
        const RTLSDRSettings& previous,
        const QStringList& keys)
{
    const bool wasOn = previous.m_swAgc && !previous.m_agc;
    const bool nowOn = settings.m_swAgc && !settings.m_agc;
    if (!wasOn || !nowOn) {
        return;
    }
    if (settings.m_lnaGain != previous.m_lnaGain) settings.m_lnaGain = previous.m_lnaGain;
    if (settings.m_mixGain != previous.m_mixGain) settings.m_mixGain = previous.m_mixGain;
    if (settings.m_rtlAgc != previous.m_rtlAgc) {
        settings.m_rtlAgc = rtlsdrMergeManualIfNcoFields(
                previous.m_rtlAgc, settings.m_rtlAgc, keys.contains(QStringLiteral("rtlAgc")));
    }
}

int RTLSDRInput::webapiSettingsPutPatch(
                bool force,
                const QStringList& deviceSettingsKeys,
                SWGSDRangel::SWGDeviceSettings& response, // query + response
                QString& errorMessage)
{
    (void) errorMessage;
    RTLSDRSettings settings = m_settings;
    QStringList keys = deviceSettingsKeys;
    webapiUpdateDeviceSettings(settings, deviceSettingsKeys, response);
    const bool oldNoModMode = m_settings.m_noModMode;
    const bool modeChanged = deviceSettingsKeys.contains("noModMode")
            && (settings.m_noModMode != oldNoModMode);
    if (modeChanged)
    {
        if (settings.m_noModMode) {
            settings.m_centerFrequencyNormal = m_settings.m_centerFrequency;
            if (!keys.contains("centerFrequency")) {
                settings.m_centerFrequency = settings.m_centerFrequencyDs;
                keys.append("centerFrequency");
            } else {
                settings.m_centerFrequencyDs = settings.m_centerFrequency;
                keys.append("centerFrequencyDs");
            }
            if (!keys.contains("centerFrequencyNormal")) keys.append("centerFrequencyNormal");
        } else {
            settings.m_centerFrequencyDs = m_settings.m_centerFrequency;
            if (!keys.contains("centerFrequency")) {
                settings.m_centerFrequency = settings.m_centerFrequencyNormal;
                keys.append("centerFrequency");
            } else {
                settings.m_centerFrequencyNormal = settings.m_centerFrequency;
                keys.append("centerFrequencyNormal");
            }
            if (!keys.contains("centerFrequencyDs")) keys.append("centerFrequencyDs");
        }
    } else if (keys.contains("centerFrequency")) {
        if (settings.m_noModMode) {
            settings.m_centerFrequencyDs = settings.m_centerFrequency;
            if (!keys.contains("centerFrequencyDs")) keys.append("centerFrequencyDs");
        } else {
            settings.m_centerFrequencyNormal = settings.m_centerFrequency;
            if (!keys.contains("centerFrequencyNormal")) keys.append("centerFrequencyNormal");
        }
    }
    const bool rawOk = hasRawRegisterAccess();
    // The stock `gain` key is the composite tuner gain used by MCP tune_gain and older API
    // clients. With raw register access translate it into the explicit stage fields so it
    // reaches the chip and the response shows the resulting LNA, mixer and VGA values. With
    // stock librtlsdr apply settings.m_gain directly through the standard tuner gain API.
    if (keys.contains("gain"))
    {
        if (rawOk) {
            if (settings.m_swAgc && !settings.m_agc) {
                const bool clipGuard = RtlSdrSwAgcProfileStore::resolve(
                        qBound(0, settings.m_swAgcProfile, 255),
                        settings.m_swAgcProfiles, settings.m_swAgcCustom).mode
                        == RtlSdrSwAgcCustomProfile::SENSOR_PEAK;
                if (clipGuard) {
                    const int pos = rtlSdrAgcLadderPosForGain(settings.m_gain);
                    requestSwAgcGainOverride((float) pos * kRtlSdrAgcLadderStepDb);
                }
            } else {
                int lnaIdx = 0, mixIdx = 0, vgaWord = 0;
                rtlSdrGainToStages(settings.m_gain, &lnaIdx, &mixIdx, &vgaWord,
                                   rtlSdrEffectiveGainDist(settings.m_gainDistribution, false));
                if (!keys.contains("lnaGain")) settings.m_lnaGain = lnaIdx;
                if (!keys.contains("lnaGainMode")) settings.m_lnaGainMode = true;
                if (!keys.contains("mixGain")) settings.m_mixGain = mixIdx;
                if (!keys.contains("mixGainMode")) settings.m_mixGainMode = false;
                if (!keys.contains("vgaMode")) settings.m_vgaMode = true;
                if (!keys.contains("rtlAgc")) settings.m_rtlAgc = rtlsdrPinWordString(settings.m_rtlAgc, vgaWord);
                for (const QString &k : QStringList{"lnaGain", "lnaGainMode", "mixGain", "mixGainMode", "vgaMode", "rtlAgc"}) {
                    if (!keys.contains(k)) keys.append(k);
                }
            }
        } else {
            if (!keys.contains("lnaGainMode")) {
                settings.m_lnaGainMode = true; // manual tuner gain mode for the stock API
                keys.append("lnaGainMode");
            }
        }
    }
    if (!rawOk) {
        rtlsdrEnforceStockFallback(settings, m_settings, true, &keys);
    } else {
        rtlsdrFreezeSwAgcStages(settings, m_settings, keys, &keys,
                getSwAgcLnaApplied(), getSwAgcMixApplied(), getSwAgcAppliedWord());
        rtlsdrKeepSwAgcStageOwnership(settings, m_settings, deviceSettingsKeys);
    }
    // Drop a carried-over manual IF NCO word on retune/RFBW/decimation/sample-rate/PPM changes,
    // as in applySettings(), so the WebAPI response and the GUI both lose the stale override.
    const QStringList ncoClearedKeys = rtlsdrClearStaleManualIfNco(settings, m_settings, keys);
    for (const QString &key : ncoClearedKeys) {
        if (!keys.contains(key)) keys.append(key);
    }
    // The GUI message and the API response must carry the same values the backend will use, or
    // the displayed sample rate disagrees with the one actually in effect. Also pass any key
    // that normalise() corrected to the device thread so the corrected value is applied.
    const QList<QString> normalisedKeys = settings.normalise();
    for (const QString &key : normalisedKeys) {
        if (!keys.contains(key)) keys.append(key);
    }

    MsgConfigureRTLSDR *msg = MsgConfigureRTLSDR::create(settings, keys, force);
    m_inputMessageQueue.push(msg);

    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgConfigureRTLSDR *msgToGUI = MsgConfigureRTLSDR::create(settings, keys, force);
        m_guiMessageQueue->push(msgToGUI);
    }

    webapiFormatDeviceSettings(response, settings, hasRawRegisterAccess());
    return 200;
}

void RTLSDRInput::webapiUpdateDeviceSettings(
        RTLSDRSettings& settings,
        const QStringList& deviceSettingsKeys,
        SWGSDRangel::SWGDeviceSettings& response)
{
    if (deviceSettingsKeys.contains("title")) {
        settings.m_title = *response.getRtlSdrSettings()->getTitle();
    }
    if (deviceSettingsKeys.contains("agc")) {
        settings.m_agc = response.getRtlSdrSettings()->getAgc() != 0;
    }
    if (deviceSettingsKeys.contains("centerFrequency")) {
        settings.m_centerFrequency = response.getRtlSdrSettings()->getCenterFrequency();
    }
    if (deviceSettingsKeys.contains("dcBlock")) {
        settings.m_dcBlock = response.getRtlSdrSettings()->getDcBlock() != 0;
    }
    if (deviceSettingsKeys.contains("devSampleRate")) {
        settings.m_devSampleRate = response.getRtlSdrSettings()->getDevSampleRate();
    }
    if (deviceSettingsKeys.contains("fcPos")) {
        settings.m_fcPos = (RTLSDRSettings::fcPos_t) response.getRtlSdrSettings()->getFcPos();
    }
    if (deviceSettingsKeys.contains("gain")) {
        settings.m_gain = response.getRtlSdrSettings()->getGain();
    }
    if (deviceSettingsKeys.contains("iqImbalance")) {
        settings.m_iqImbalance = response.getRtlSdrSettings()->getIqImbalance() != 0;
    }
    if (deviceSettingsKeys.contains("loPpmCorrection")) {
        settings.m_loPpmCorrection = response.getRtlSdrSettings()->getLoPpmCorrection();
    }
    if (deviceSettingsKeys.contains("log2Decim")) {
        settings.m_log2Decim = response.getRtlSdrSettings()->getLog2Decim();
    }
    if (deviceSettingsKeys.contains("iqOrder")) {
        settings.m_iqOrder = response.getRtlSdrSettings()->getIqOrder() != 0;
    }
    if (deviceSettingsKeys.contains("lowSampleRate")) {
        settings.m_lowSampleRate = response.getRtlSdrSettings()->getLowSampleRate() != 0;
    }
    if (deviceSettingsKeys.contains("noModMode")) {
        settings.m_noModMode = response.getRtlSdrSettings()->getNoModMode() != 0;
    }
    if (deviceSettingsKeys.contains("offsetTuning")) {
        settings.m_offsetTuning = response.getRtlSdrSettings()->getOffsetTuning() != 0;
    }
    if (deviceSettingsKeys.contains("transverterDeltaFrequency")) {
        settings.m_transverterDeltaFrequency = response.getRtlSdrSettings()->getTransverterDeltaFrequency();
    }
    if (deviceSettingsKeys.contains("transverterMode")) {
        settings.m_transverterMode = response.getRtlSdrSettings()->getTransverterMode() != 0;
    }
    if (deviceSettingsKeys.contains("rfBandwidth")) {
        settings.m_rfBandwidth = response.getRtlSdrSettings()->getRfBandwidth();
    }
    if (deviceSettingsKeys.contains("biasTee")) {
        settings.m_biasTee = response.getRtlSdrSettings()->getBiasTee() != 0;
    }
    if (deviceSettingsKeys.contains("lnaGain")) {
        settings.m_lnaGain = response.getRtlSdrSettings()->getLnaGain();
    }
    if (deviceSettingsKeys.contains("lnaGainMode")) {
        settings.m_lnaGainMode = response.getRtlSdrSettings()->getLnaGainMode() != 0;
    }
    if (deviceSettingsKeys.contains("mixGain")) {
        settings.m_mixGain = response.getRtlSdrSettings()->getMixGain();
    }
    if (deviceSettingsKeys.contains("mixGainMode")) {
        settings.m_mixGainMode = response.getRtlSdrSettings()->getMixGainMode() != 0;
    }
    if (deviceSettingsKeys.contains("vgaCode")) {
        settings.m_vgaCode = response.getRtlSdrSettings()->getVgaCode();
    }
    if (deviceSettingsKeys.contains("vgaMode")) {
        settings.m_vgaMode = response.getRtlSdrSettings()->getVgaMode() != 0;
    }
    if (deviceSettingsKeys.contains("lnaVthHigh")) {
        settings.m_lnaVthHigh = response.getRtlSdrSettings()->getLnaVthHigh();
    }
    if (deviceSettingsKeys.contains("lnaVthLow")) {
        settings.m_lnaVthLow = response.getRtlSdrSettings()->getLnaVthLow();
    }
    if (deviceSettingsKeys.contains("mixVthHigh")) {
        settings.m_mixVthHigh = response.getRtlSdrSettings()->getMixVthHigh();
    }
    if (deviceSettingsKeys.contains("mixVthLow")) {
        settings.m_mixVthLow = response.getRtlSdrSettings()->getMixVthLow();
    }
    if (deviceSettingsKeys.contains("agcClock")) {
        settings.m_agcClock = response.getRtlSdrSettings()->getAgcClock();
    }
    if (deviceSettingsKeys.contains("pdet1Enable")) {
        settings.m_pdet1Enable = response.getRtlSdrSettings()->getPdet1Enable() != 0;
    }
    if (deviceSettingsKeys.contains("pdet3Enable")) {
        settings.m_pdet3Enable = response.getRtlSdrSettings()->getPdet3Enable() != 0;
    }
    if (deviceSettingsKeys.contains("agcClockEnable")) {
        settings.m_agcClockEnable = response.getRtlSdrSettings()->getAgcClockEnable() != 0;
    }
    if (deviceSettingsKeys.contains("pdet3Gain")) {
        settings.m_pdet3Gain = response.getRtlSdrSettings()->getPdet3Gain();
    }
    if (deviceSettingsKeys.contains("pdet1Gain")) {
        settings.m_pdet1Gain = response.getRtlSdrSettings()->getPdet1Gain();
    }
    if (deviceSettingsKeys.contains("pdet2Gain")) {
        settings.m_pdet2Gain = response.getRtlSdrSettings()->getPdet2Gain();
    }
    if (deviceSettingsKeys.contains("pdetClock")) {
        settings.m_pdetClock = response.getRtlSdrSettings()->getPdetClock();
    }
    if (deviceSettingsKeys.contains("filterExtEnable")) {
        settings.m_filterExt = response.getRtlSdrSettings()->getFilterExtEnable() != 0;
    }
    if (deviceSettingsKeys.contains("rfFiltPwr")) {
        settings.m_rfFiltPwr = response.getRtlSdrSettings()->getRfFiltPwr() != 0;
    }
    if (deviceSettingsKeys.contains("rfFiltBypass")) {
        settings.m_rfFiltBypass = response.getRtlSdrSettings()->getRfFiltBypass() != 0;
    }
    if (deviceSettingsKeys.contains("swAgc")) {
        settings.m_swAgc = response.getRtlSdrSettings()->getSwAgc() != 0;
    }
    if (deviceSettingsKeys.contains("swAgcTarget")) {
        settings.m_swAgcTargetDb = response.getRtlSdrSettings()->getSwAgcTarget();
        if (settings.m_swAgcTargetDb < -60) settings.m_swAgcTargetDb = -60;
        if (settings.m_swAgcTargetDb > 0) settings.m_swAgcTargetDb = 0;
        // The WebAPI field is whole dB; the GUI/internal field keeps tenths.
        settings.m_swAgcTargetTenths = settings.m_swAgcTargetDb * 10;
    }
    if (deviceSettingsKeys.contains("swAgcProfile")) {
        settings.m_swAgcProfile = response.getRtlSdrSettings()->getSwAgcProfile();
        if (settings.m_swAgcProfile < 0 || settings.m_swAgcProfile > 255) settings.m_swAgcProfile = 0;
    }
    if (deviceSettingsKeys.contains("swAgcCustom")) {
        QString *v = response.getRtlSdrSettings()->getSwAgcCustom();
        settings.m_swAgcCustom = v ? *v : QString();
    }
    if (deviceSettingsKeys.contains("gainDistribution")) {
        settings.m_gainDistribution = response.getRtlSdrSettings()->getGainDistribution();
        if (settings.m_gainDistribution < RTL_SDR_GAIN_DIST_AUTO) {
            settings.m_gainDistribution = RTL_SDR_GAIN_DIST_AUTO;
        }
        if (settings.m_gainDistribution >= RTL_SDR_GAIN_DIST_COUNT) {
            settings.m_gainDistribution = RTL_SDR_GAIN_DIST_AUTO;
        }
    }
    if (deviceSettingsKeys.contains("agcMode")) {
        settings.m_agcMode = response.getRtlSdrSettings()->getAgcMode();
    }
    if (deviceSettingsKeys.contains("showControls")) {
        settings.m_showControls = response.getRtlSdrSettings()->getShowControls();
    }
    if (deviceSettingsKeys.contains("firProfile")) {
        settings.m_firProfile = response.getRtlSdrSettings()->getFirProfile();
        if (settings.m_firProfile < 0) settings.m_firProfile = 0;
        if (settings.m_firProfile > 2) settings.m_firProfile = 2;
    }
    if (deviceSettingsKeys.contains("firTaps")) {
        QString *v = response.getRtlSdrSettings()->getFirTaps();
        settings.m_firTaps = v ? *v : QString();
    }
    if (deviceSettingsKeys.contains("rtlAgc")) {
        QString *v = response.getRtlSdrSettings()->getRtlAgc();
        settings.m_rtlAgc = v ? *v : QString();
    }
    if (deviceSettingsKeys.contains("useReverseAPI")) {
        settings.m_useReverseAPI = response.getRtlSdrSettings()->getUseReverseApi() != 0;
    }
    if (deviceSettingsKeys.contains("reverseAPIAddress")) {
        settings.m_reverseAPIAddress = *response.getRtlSdrSettings()->getReverseApiAddress();
    }
    if (deviceSettingsKeys.contains("reverseAPIPort")) {
        settings.m_reverseAPIPort = (uint16_t) response.getRtlSdrSettings()->getReverseApiPort();
    }
    if (deviceSettingsKeys.contains("reverseAPIDeviceIndex")) {
        settings.m_reverseAPIDeviceIndex = (uint16_t) response.getRtlSdrSettings()->getReverseApiDeviceIndex();
    }
}

void RTLSDRInput::webapiFormatDeviceSettings(
        SWGSDRangel::SWGDeviceSettings& response,
        const RTLSDRSettings& settings)
{
    webapiFormatDeviceSettings(response, settings, rtlsdrRawRegisterAccessAvailable());
}

void RTLSDRInput::webapiFormatDeviceSettings(
        SWGSDRangel::SWGDeviceSettings& response,
        const RTLSDRSettings& settings,
        bool rawRegisterAccess)
{
    if (response.getRtlSdrSettings()->getTitle()) {
        *response.getRtlSdrSettings()->getTitle() = settings.m_title;
    } else {
        response.getRtlSdrSettings()->setTitle(new QString(settings.m_title));
    }

    response.getRtlSdrSettings()->setAgc(settings.m_agc ? 1 : 0);
    response.getRtlSdrSettings()->setCenterFrequency(settings.m_centerFrequency);
    response.getRtlSdrSettings()->setDcBlock(settings.m_dcBlock ? 1 : 0);
    response.getRtlSdrSettings()->setDevSampleRate(settings.m_devSampleRate);
    response.getRtlSdrSettings()->setFcPos((int) settings.m_fcPos);
    response.getRtlSdrSettings()->setGain(settings.m_gain);
    response.getRtlSdrSettings()->setIqImbalance(settings.m_iqImbalance ? 1 : 0);
    response.getRtlSdrSettings()->setLoPpmCorrection(settings.m_loPpmCorrection);
    response.getRtlSdrSettings()->setLog2Decim(settings.m_log2Decim);
    response.getRtlSdrSettings()->setIqOrder(settings.m_iqOrder ? 1 : 0);
    response.getRtlSdrSettings()->setLowSampleRate(settings.m_lowSampleRate ? 1 : 0);
    response.getRtlSdrSettings()->setNoModMode(settings.m_noModMode ? 1 : 0);
    response.getRtlSdrSettings()->setOffsetTuning(settings.m_offsetTuning ? 1 : 0);
    response.getRtlSdrSettings()->setBiasTee(settings.m_biasTee ? 1 : 0);
    response.getRtlSdrSettings()->setLnaGain(settings.m_lnaGain);
    response.getRtlSdrSettings()->setLnaGainMode(settings.m_lnaGainMode ? 1 : 0);
    response.getRtlSdrSettings()->setMixGain(settings.m_mixGain);
    response.getRtlSdrSettings()->setMixGainMode(settings.m_mixGainMode ? 1 : 0);
    response.getRtlSdrSettings()->setVgaCode(settings.m_vgaCode);
    response.getRtlSdrSettings()->setVgaMode(settings.m_vgaMode ? 1 : 0);
    response.getRtlSdrSettings()->setLnaVthHigh(settings.m_lnaVthHigh);
    response.getRtlSdrSettings()->setLnaVthLow(settings.m_lnaVthLow);
    response.getRtlSdrSettings()->setMixVthHigh(settings.m_mixVthHigh);
    response.getRtlSdrSettings()->setMixVthLow(settings.m_mixVthLow);
    response.getRtlSdrSettings()->setAgcClock(settings.m_agcClock);
    response.getRtlSdrSettings()->setPdet1Enable(settings.m_pdet1Enable ? 1 : 0);
    response.getRtlSdrSettings()->setPdet3Enable(settings.m_pdet3Enable ? 1 : 0);
    response.getRtlSdrSettings()->setAgcClockEnable(settings.m_agcClockEnable ? 1 : 0);
    response.getRtlSdrSettings()->setPdet3Gain(settings.m_pdet3Gain);
    response.getRtlSdrSettings()->setPdet1Gain(settings.m_pdet1Gain);
    response.getRtlSdrSettings()->setPdet2Gain(settings.m_pdet2Gain);
    response.getRtlSdrSettings()->setPdetClock(settings.m_pdetClock);
    response.getRtlSdrSettings()->setFilterExtEnable(settings.m_filterExt ? 1 : 0);
    response.getRtlSdrSettings()->setRfFiltPwr(settings.m_rfFiltPwr ? 1 : 0);
    response.getRtlSdrSettings()->setRfFiltBypass(settings.m_rfFiltBypass ? 1 : 0);
    const bool rawOk = rawRegisterAccess;
    response.getRtlSdrSettings()->setSwAgc((rawOk && settings.m_swAgc) ? 1 : 0);
    response.getRtlSdrSettings()->setSwAgcTarget(settings.m_swAgcTargetDb);
    response.getRtlSdrSettings()->setSwAgcProfile(settings.m_swAgcProfile);
    if (response.getRtlSdrSettings()->getSwAgcCustom()) {
        *response.getRtlSdrSettings()->getSwAgcCustom() = settings.m_swAgcCustom;
    } else {
        response.getRtlSdrSettings()->setSwAgcCustom(new QString(settings.m_swAgcCustom));
    }
    response.getRtlSdrSettings()->setGainDistribution(settings.m_gainDistribution);
    response.getRtlSdrSettings()->setAgcMode(rawOk ? settings.m_agcMode : (int) RTLSDRSettings::AGC_MODE_OFF);
    response.getRtlSdrSettings()->setShowControls(settings.m_showControls);
    response.getRtlSdrSettings()->setFirProfile(settings.m_firProfile);
    if (response.getRtlSdrSettings()->getFirTaps()) {
        *response.getRtlSdrSettings()->getFirTaps() = settings.m_firTaps;
    } else {
        response.getRtlSdrSettings()->setFirTaps(new QString(settings.m_firTaps));
    }
    response.getRtlSdrSettings()->setRtlAgc(new QString(settings.m_rtlAgc));
    response.getRtlSdrSettings()->setTransverterDeltaFrequency(settings.m_transverterDeltaFrequency);
    response.getRtlSdrSettings()->setTransverterMode(settings.m_transverterMode ? 1 : 0);
    response.getRtlSdrSettings()->setRfBandwidth(settings.m_rfBandwidth);

    response.getRtlSdrSettings()->setUseReverseApi(settings.m_useReverseAPI ? 1 : 0);

    if (response.getRtlSdrSettings()->getReverseApiAddress()) {
        *response.getRtlSdrSettings()->getReverseApiAddress() = settings.m_reverseAPIAddress;
    } else {
        response.getRtlSdrSettings()->setReverseApiAddress(new QString(settings.m_reverseAPIAddress));
    }

    response.getRtlSdrSettings()->setReverseApiPort(settings.m_reverseAPIPort);
    response.getRtlSdrSettings()->setReverseApiDeviceIndex(settings.m_reverseAPIDeviceIndex);
}

int RTLSDRInput::webapiRunGet(
        SWGSDRangel::SWGDeviceState& response,
        QString& errorMessage)
{
    (void) errorMessage;
    m_deviceAPI->getDeviceEngineStateStr(*response.getState());
    return 200;
}

int RTLSDRInput::webapiRun(
        bool run,
        SWGSDRangel::SWGDeviceState& response,
        QString& errorMessage)
{
    (void) errorMessage;
    m_deviceAPI->getDeviceEngineStateStr(*response.getState());
    MsgStartStop *message = MsgStartStop::create(run);
    m_inputMessageQueue.push(message);

    if (m_guiMessageQueue) // forward to GUI if any
    {
        MsgStartStop *msgToGUI = MsgStartStop::create(run);
        m_guiMessageQueue->push(msgToGUI);
    }

    return 200;
}

int RTLSDRInput::webapiReportGet(
        SWGSDRangel::SWGDeviceReport& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setRtlSdrReport(new SWGSDRangel::SWGRtlSdrReport());
    response.getRtlSdrReport()->init();
    webapiFormatDeviceReport(response);
    return 200;
}

void RTLSDRInput::webapiFormatDeviceReport(SWGSDRangel::SWGDeviceReport& response) const
{
    response.getRtlSdrReport()->setGains(new QList<SWGSDRangel::SWGGain*>);

    for (auto it = getGains().begin(); it != getGains().end(); ++it)
    {
        response.getRtlSdrReport()->getGains()->append(new SWGSDRangel::SWGGain);
        response.getRtlSdrReport()->getGains()->back()->setGainCb(*it);
    }

    if (response.getRtlSdrReport()->getTunerType()) {
        *response.getRtlSdrReport()->getTunerType() = getTunerName();
    } else {
        response.getRtlSdrReport()->setTunerType(new QString(getTunerName()));
    }

    // Live receiver state, so measurements can be taken without the GUI: the level readout the
    // panel shows, plus what the R82xx registers actually hold right now.
    response.getRtlSdrReport()->setPeakTenthsDbfs((qint32) std::lround(getPeakDbfs() * 10.0f));
    response.getRtlSdrReport()->setRmsTenthsDbfs((qint32) std::lround(getRmsDbfs() * 10.0f));
    response.getRtlSdrReport()->setClipHundredths((qint32) std::lround(getClipPercent() * 100.0f));
    response.getRtlSdrReport()->setSnrTenthsDb((qint32) std::lround(getSnrDb() * 10.0f));
    response.getRtlSdrReport()->setRawRegisterAccess(hasRawRegisterAccess() ? 1 : 0);
    response.getRtlSdrReport()->setWindowPeakTenthsDbfs((qint32) std::lround(getWindowPeakDbfs() * 10.0f));
    response.getRtlSdrReport()->setWindowRmsTenthsDbfs((qint32) std::lround(getWindowRmsDbfs() * 10.0f));
    response.getRtlSdrReport()->setWindowClipHundredths((qint32) std::lround(getWindowClipPercent() * 100.0f));
    response.getRtlSdrReport()->setReg00(getReg00());
    response.getRtlSdrReport()->setReg01(getReg01());
    response.getRtlSdrReport()->setReg02(getReg02());
    response.getRtlSdrReport()->setReg03(getReg03());
    response.getRtlSdrReport()->setReg04(getReg04());
    response.getRtlSdrReport()->setReg05(getReg05());
    response.getRtlSdrReport()->setReg06(getReg06());
    response.getRtlSdrReport()->setReg07(getReg07());
    response.getRtlSdrReport()->setReg08(getReg08());
    response.getRtlSdrReport()->setReg09(getReg09());
    response.getRtlSdrReport()->setReg0A(getReg0a());
    response.getRtlSdrReport()->setReg0B(getReg0b());
    response.getRtlSdrReport()->setReg0C(getReg0c());
    response.getRtlSdrReport()->setReg0D(getReg0d());
    response.getRtlSdrReport()->setReg0E(getReg0e());
    response.getRtlSdrReport()->setReg0F(getReg0f());
    response.getRtlSdrReport()->setAgcLnaIndex(getAgcR3LnaIndex());
    response.getRtlSdrReport()->setAgcMixIndex(getAgcR3MixIndex());
    response.getRtlSdrReport()->setAgcLnaTenthsDb(getAgcR3LnaDbTenths());
    response.getRtlSdrReport()->setAgcMixTenthsDb(getAgcR3MixDbTenths());
    response.getRtlSdrReport()->setAgcIfVal(getRtlAgcIfVal());
    response.getRtlSdrReport()->setAgcRfVal(getRtlAgcRfVal());
    response.getRtlSdrReport()->setAagcLock(getRtlAgcLock());
    response.getRtlSdrReport()->setDagcVal(getRtlAgcDagcVal());
    response.getRtlSdrReport()->setP0_08(getP0_08());
    response.getRtlSdrReport()->setP0_19(getP0_19());
    response.getRtlSdrReport()->setP1_b1(getP1_b1());
    response.getRtlSdrReport()->setP1_0c(getP1_0c());
    response.getRtlSdrReport()->setP1_0e(getP1_0e());
}

void RTLSDRInput::webapiReverseSendSettings(const QList<QString>& deviceSettingsKeys, const RTLSDRSettings& settings, bool force)
{
    auto *swgDeviceSettings = new SWGSDRangel::SWGDeviceSettings();
    swgDeviceSettings->setDirection(0); // single Rx
    swgDeviceSettings->setDeviceHwType(new QString("RTLSDR"));
    swgDeviceSettings->setOriginatorIndex(m_deviceAPI->getDeviceSetIndex());
    swgDeviceSettings->setRtlSdrSettings(new SWGSDRangel::SWGRtlSdrSettings());
    SWGSDRangel::SWGRtlSdrSettings *swgRtlSdrSettings = swgDeviceSettings->getRtlSdrSettings();

    // transfer data that has been modified. When force is on transfer all data except reverse API data

    if (deviceSettingsKeys.contains("title") || force) {
        swgRtlSdrSettings->setTitle(new QString(settings.m_title));
    }
    if (deviceSettingsKeys.contains("agc") || force) {
        swgRtlSdrSettings->setAgc(settings.m_agc ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("centerFrequency") || force) {
        swgRtlSdrSettings->setCenterFrequency(settings.m_centerFrequency);
    }
    if (deviceSettingsKeys.contains("dcBlock") || force) {
        swgRtlSdrSettings->setDcBlock(settings.m_dcBlock ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("devSampleRate") || force) {
        swgRtlSdrSettings->setDevSampleRate(settings.m_devSampleRate);
    }
    if (deviceSettingsKeys.contains("fcPos") || force) {
        swgRtlSdrSettings->setFcPos(settings.m_fcPos);
    }
    if (deviceSettingsKeys.contains("gain") || force) {
        swgRtlSdrSettings->setGain(settings.m_gain);
    }
    if (deviceSettingsKeys.contains("iqImbalance") || force) {
        swgRtlSdrSettings->setIqImbalance(settings.m_iqImbalance ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("loPpmCorrection") || force) {
        swgRtlSdrSettings->setLoPpmCorrection(settings.m_loPpmCorrection);
    }
    if (deviceSettingsKeys.contains("log2Decim") || force) {
        swgRtlSdrSettings->setLog2Decim(settings.m_log2Decim);
    }
    if (deviceSettingsKeys.contains("iqOrder") || force) {
        swgRtlSdrSettings->setIqOrder(settings.m_iqOrder ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("lowSampleRate") || force) {
        swgRtlSdrSettings->setLowSampleRate(settings.m_lowSampleRate);
    }
    if (deviceSettingsKeys.contains("noModMode") || force) {
        swgRtlSdrSettings->setNoModMode(settings.m_noModMode ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("offsetTuning") || force) {
        swgRtlSdrSettings->setOffsetTuning(settings.m_offsetTuning ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("transverterDeltaFrequency") || force) {
        swgRtlSdrSettings->setTransverterDeltaFrequency(settings.m_transverterDeltaFrequency);
    }
    if (deviceSettingsKeys.contains("transverterMode") || force) {
        swgRtlSdrSettings->setTransverterMode(settings.m_transverterMode ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("rfBandwidth") || force) {
        swgRtlSdrSettings->setRfBandwidth(settings.m_rfBandwidth);
    }
    if (deviceSettingsKeys.contains("biasTee") || force) {
        swgRtlSdrSettings->setBiasTee(settings.m_biasTee ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("rfFiltPwr") || force) {
        swgRtlSdrSettings->setRfFiltPwr(settings.m_rfFiltPwr ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("rfFiltBypass") || force) {
        swgRtlSdrSettings->setRfFiltBypass(settings.m_rfFiltBypass ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("agcClock") || force) {
        swgRtlSdrSettings->setAgcClock(settings.m_agcClock);
    }
    if (deviceSettingsKeys.contains("pdet1Enable") || force) {
        swgRtlSdrSettings->setPdet1Enable(settings.m_pdet1Enable ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("pdet3Enable") || force) {
        swgRtlSdrSettings->setPdet3Enable(settings.m_pdet3Enable ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("agcClockEnable") || force) {
        swgRtlSdrSettings->setAgcClockEnable(settings.m_agcClockEnable ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("pdet3Gain") || force) {
        swgRtlSdrSettings->setPdet3Gain(settings.m_pdet3Gain);
    }
    if (deviceSettingsKeys.contains("pdet1Gain") || force) {
        swgRtlSdrSettings->setPdet1Gain(settings.m_pdet1Gain);
    }
    if (deviceSettingsKeys.contains("pdet2Gain") || force) {
        swgRtlSdrSettings->setPdet2Gain(settings.m_pdet2Gain);
    }
    if (deviceSettingsKeys.contains("pdetClock") || force) {
        swgRtlSdrSettings->setPdetClock(settings.m_pdetClock);
    }
    if (deviceSettingsKeys.contains("filterExtEnable") || force) {
        swgRtlSdrSettings->setFilterExtEnable(settings.m_filterExt ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("swAgc") || force) {
        swgRtlSdrSettings->setSwAgc(settings.m_swAgc ? 1 : 0);
    }
    if (deviceSettingsKeys.contains("swAgcTarget") || force) {
        swgRtlSdrSettings->setSwAgcTarget(settings.m_swAgcTargetDb);
    }
    if (deviceSettingsKeys.contains("swAgcProfile") || force) {
        swgRtlSdrSettings->setSwAgcProfile(settings.m_swAgcProfile);
    }
    if (deviceSettingsKeys.contains("swAgcCustom") || force) {
        if (swgRtlSdrSettings->getSwAgcCustom()) {
            *swgRtlSdrSettings->getSwAgcCustom() = settings.m_swAgcCustom;
        } else {
            swgRtlSdrSettings->setSwAgcCustom(new QString(settings.m_swAgcCustom));
        }
    }
    if (deviceSettingsKeys.contains("gainDistribution") || force) {
        swgRtlSdrSettings->setGainDistribution(settings.m_gainDistribution);
    }
    if (deviceSettingsKeys.contains("agcMode") || force) {
        swgRtlSdrSettings->setAgcMode(settings.m_agcMode);
    }
    if (deviceSettingsKeys.contains("showControls") || force) {
        swgRtlSdrSettings->setShowControls(settings.m_showControls);
    }
    if (deviceSettingsKeys.contains("firProfile") || force) {
        swgRtlSdrSettings->setFirProfile(settings.m_firProfile);
    }
    if (deviceSettingsKeys.contains("firTaps") || force) {
        swgRtlSdrSettings->setFirTaps(new QString(settings.m_firTaps));
    }
    if (deviceSettingsKeys.contains("rtlAgc") || force) {
        swgRtlSdrSettings->setRtlAgc(new QString(settings.m_rtlAgc));
    }

    QString channelSettingsURL = QString("http://%1:%2/sdrangel/deviceset/%3/device/settings")
            .arg(settings.m_reverseAPIAddress)
            .arg(settings.m_reverseAPIPort)
            .arg(settings.m_reverseAPIDeviceIndex);
    m_networkRequest.setUrl(QUrl(channelSettingsURL));
    m_networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    auto *buffer = new QBuffer();
    buffer->open(QBuffer::ReadWrite);
    buffer->write(swgDeviceSettings->asJson().toUtf8());
    buffer->seek(0);

    // Always use PATCH to avoid passing reverse API settings
    QNetworkReply *reply = m_networkManager->sendCustomRequest(m_networkRequest, "PATCH", buffer);
    buffer->setParent(reply);

    delete swgDeviceSettings;
}

void RTLSDRInput::webapiReverseSendStartStop(bool start)
{
    auto *swgDeviceSettings = new SWGSDRangel::SWGDeviceSettings();
    swgDeviceSettings->setDirection(0); // single Rx
    swgDeviceSettings->setDeviceHwType(new QString("RTLSDR"));
    swgDeviceSettings->setOriginatorIndex(m_deviceAPI->getDeviceSetIndex());

    QString channelSettingsURL = QString("http://%1:%2/sdrangel/deviceset/%3/device/run")
            .arg(m_settings.m_reverseAPIAddress)
            .arg(m_settings.m_reverseAPIPort)
            .arg(m_settings.m_reverseAPIDeviceIndex);
    m_networkRequest.setUrl(QUrl(channelSettingsURL));
    m_networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    auto *buffer = new QBuffer();
    buffer->open(QBuffer::ReadWrite);
    buffer->write(swgDeviceSettings->asJson().toUtf8());
    buffer->seek(0);
    QNetworkReply *reply;

    if (start) {
        reply = m_networkManager->sendCustomRequest(m_networkRequest, "POST", buffer);
    } else {
        reply = m_networkManager->sendCustomRequest(m_networkRequest, "DELETE", buffer);
    }

    buffer->setParent(reply);
    delete swgDeviceSettings;
}

void RTLSDRInput::networkManagerFinished(QNetworkReply *reply) const
{
    QNetworkReply::NetworkError replyError = reply->error();

    if (replyError)
    {
        qWarning() << "TestSourceInput::networkManagerFinished:"
                << " error(" << (int) replyError
                << "): " << replyError
                << ": " << reply->errorString();
    }
    else
    {
        QString answer = reply->readAll();
        answer.chop(1); // remove last \n
        qDebug("RTLSDRInput::networkManagerFinished: reply:\n%s", answer.toStdString().c_str());
    }

    reply->deleteLater();
}

bool RTLSDRInput::deRan() const { return m_rtlSDRThread ? m_rtlSDRThread->deRan() : false; }
int RTLSDRInput::deResultVga() const { return m_rtlSDRThread ? m_rtlSDRThread->deResultVga() : -1; }
int RTLSDRInput::deResultMix() const { return m_rtlSDRThread ? m_rtlSDRThread->deResultMix() : -1; }
int RTLSDRInput::deResultLna() const { return m_rtlSDRThread ? m_rtlSDRThread->deResultLna() : -1; }
int RTLSDRInput::getDeProgress() const { return m_rtlSDRThread ? m_rtlSDRThread->deProgress() : 0; }
int RTLSDRInput::getDeTotal() const { return m_rtlSDRThread ? m_rtlSDRThread->deTotal() : 16; }
int RTLSDRInput::getDeStage() const { return m_rtlSDRThread ? m_rtlSDRThread->deStage() : 0; }
int RTLSDRInput::getDeStageBest() const { return m_rtlSDRThread ? m_rtlSDRThread->deStageBest() : -1; }
int RTLSDRInput::getDeBestLna() const { return m_rtlSDRThread ? m_rtlSDRThread->deBestLna() : -1; }
int RTLSDRInput::getIfBandwidthHz() const { return m_rtlSDRThread ? m_rtlSDRThread->ifBandwidthHz() : -1; }
int RTLSDRInput::getFreqErrorTenthsHz() const { return m_rtlSDRThread ? m_rtlSDRThread->freqErrorTenthsHz() : RTLSDRThread::kFreqErrorInvalid; }
int RTLSDRInput::getIfFreqRegWord() const { return m_rtlSDRThread ? m_rtlSDRThread->ifFreqRegWord() : RTLSDRThread::kIfFreqRegInvalid; }
int RTLSDRInput::getRtlXtalHz() const { return m_rtlSDRThread ? m_rtlSDRThread->rtlXtalHz() : 0; }
int RTLSDRInput::getFirSumHalf() const { return m_rtlSDRThread ? m_rtlSDRThread->firSumHalf() : -1; }
bool RTLSDRInput::getFirTaps(int taps[16]) const { return m_rtlSDRThread ? m_rtlSDRThread->firTaps(taps) : false; }
bool RTLSDRInput::hasRawRegisterAccess() const
{
    rtlsdr_tuner tunerType = m_tunerType;
    if ((tunerType == RTLSDR_TUNER_UNKNOWN) && m_dev) {
        tunerType = rtlsdr_get_tuner_type(m_dev);
    }
    return ((tunerType == RTLSDR_TUNER_R820T) || (tunerType == RTLSDR_TUNER_R828D))
            && rtlsdrRawRegisterAccessAvailable();
}
void RTLSDRInput::clearDeResult() { if (m_rtlSDRThread) m_rtlSDRThread->clearDeResult(); }
void RTLSDRInput::requestDeStop() { if (m_rtlSDRThread) m_rtlSDRThread->requestDeStop(); }
void RTLSDRInput::requestDeStart() { if (m_rtlSDRThread) m_rtlSDRThread->requestDeStart(); }
bool RTLSDRInput::isDeRunning() const { return m_rtlSDRThread ? m_rtlSDRThread->deRunning() : false; }
float RTLSDRInput::getSnrDb() const { return m_rtlSDRThread ? m_rtlSDRThread->snrDb() : -1.0f; }
int RTLSDRInput::getReg00() const { return m_rtlSDRThread ? m_rtlSDRThread->reg00() : -1; }
int RTLSDRInput::getReg01() const { return m_rtlSDRThread ? m_rtlSDRThread->reg01() : -1; }
int RTLSDRInput::getReg02() const { return m_rtlSDRThread ? m_rtlSDRThread->reg02() : -1; }
int RTLSDRInput::getReg03() const { return m_rtlSDRThread ? m_rtlSDRThread->reg03() : -1; }
int RTLSDRInput::getReg04() const { return m_rtlSDRThread ? m_rtlSDRThread->reg04() : -1; }
int RTLSDRInput::getReg05() const { return m_rtlSDRThread ? m_rtlSDRThread->reg05() : -1; }
int RTLSDRInput::getReg06() const { return m_rtlSDRThread ? m_rtlSDRThread->reg06() : -1; }
int RTLSDRInput::getReg07() const { return m_rtlSDRThread ? m_rtlSDRThread->reg07() : -1; }
int RTLSDRInput::getReg08() const { return m_rtlSDRThread ? m_rtlSDRThread->reg08() : -1; }
int RTLSDRInput::getReg09() const { return m_rtlSDRThread ? m_rtlSDRThread->reg09() : -1; }
int RTLSDRInput::getReg0a() const { return m_rtlSDRThread ? m_rtlSDRThread->reg0a() : -1; }
int RTLSDRInput::getReg0b() const { return m_rtlSDRThread ? m_rtlSDRThread->reg0b() : -1; }
int RTLSDRInput::getReg0c() const { return m_rtlSDRThread ? m_rtlSDRThread->reg0c() : -1; }
int RTLSDRInput::getReg0d() const { return m_rtlSDRThread ? m_rtlSDRThread->reg0d() : -1; }
int RTLSDRInput::getReg0e() const { return m_rtlSDRThread ? m_rtlSDRThread->reg0e() : -1; }
int RTLSDRInput::getReg0f() const { return m_rtlSDRThread ? m_rtlSDRThread->reg0f() : -1; }
int RTLSDRInput::getRtlAgcField(int index) const { return m_rtlSDRThread ? m_rtlSDRThread->rtlAgcField(index) : -1; }
int RTLSDRInput::getRtlAgcIfVal() const { return m_rtlSDRThread ? m_rtlSDRThread->rtlAgcIfVal() : -1; }
int RTLSDRInput::getSwAgcDriven() const { return m_rtlSDRThread ? m_rtlSDRThread->swAgcDriven() : -99999; }
int RTLSDRInput::getSwAgcLnaApplied() const { return m_rtlSDRThread ? m_rtlSDRThread->swAgcLnaApplied() : -1; }
int RTLSDRInput::getSwAgcMixApplied() const { return m_rtlSDRThread ? m_rtlSDRThread->swAgcMixApplied() : -1; }
int RTLSDRInput::getSwAgcAppliedWord() const { return m_rtlSDRThread ? m_rtlSDRThread->swAgcAppliedWord() : -99999; }
int RTLSDRInput::getSwAgcOutput() const { return m_rtlSDRThread ? m_rtlSDRThread->swAgcOutput() : -99999; }
float RTLSDRInput::getSwAgcOutputDb() const { return m_rtlSDRThread ? m_rtlSDRThread->swAgcGainDb() : -1.0f; }
float RTLSDRInput::getAdsbDeviceRssiDb() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->adsbDeviceRssiDb() : -120.0f;
}
bool RTLSDRInput::isAdsbDeviceRssiValid() const
{
    return m_rtlSDRThread && m_rtlSDRThread->adsbDeviceRssiValid();
}
quint64 RTLSDRInput::getAdsbDeviceRssiMatches() const
{
    return m_rtlSDRThread ? m_rtlSDRThread->adsbDeviceRssiMatches() : 0;
}
void RTLSDRInput::requestSwAgcGainOverride(float gainDb) { if (m_rtlSDRThread) m_rtlSDRThread->requestSwAgcGainOverride(gainDb); }
void RTLSDRInput::requestAgcGainProbe() { if (m_rtlSDRThread) m_rtlSDRThread->requestAgcGainProbe(); }
int RTLSDRInput::getAgcProbeState() const { return m_rtlSDRThread ? m_rtlSDRThread->agcProbeState() : 0; }
int RTLSDRInput::getAgcProbeLnaDbTenths() const { return m_rtlSDRThread ? m_rtlSDRThread->agcProbeLnaDbTenths() : -99999; }
int RTLSDRInput::getAgcProbeMixDbTenths() const { return m_rtlSDRThread ? m_rtlSDRThread->agcProbeMixDbTenths() : -99999; }
int RTLSDRInput::getAgcR3LnaIndex() const { return m_rtlSDRThread ? m_rtlSDRThread->agcR3LnaIndex() : -1; }
int RTLSDRInput::getAgcR3MixIndex() const { return m_rtlSDRThread ? m_rtlSDRThread->agcR3MixIndex() : -1; }
int RTLSDRInput::getAgcR3LnaDbTenths() const { return m_rtlSDRThread ? m_rtlSDRThread->agcR3LnaDbTenths() : -99999; }
int RTLSDRInput::getAgcR3MixDbTenths() const { return m_rtlSDRThread ? m_rtlSDRThread->agcR3MixDbTenths() : -99999; }
int RTLSDRInput::getRtlAgcRfVal() const { return m_rtlSDRThread ? m_rtlSDRThread->rtlAgcRfVal() : -1; }
int RTLSDRInput::getRtlAgcLock() const { return m_rtlSDRThread ? m_rtlSDRThread->aagcLock() : -1; }
int RTLSDRInput::getRtlAgcDagcVal() const { return m_rtlSDRThread ? m_rtlSDRThread->dagcVal() : -1; }
int RTLSDRInput::getP0_08() const { return m_rtlSDRThread ? m_rtlSDRThread->p0_08() : -1; }
int RTLSDRInput::getP0_19() const { return m_rtlSDRThread ? m_rtlSDRThread->p0_19() : -1; }
int RTLSDRInput::getP1_b1() const { return m_rtlSDRThread ? m_rtlSDRThread->p1_b1() : -1; }
int RTLSDRInput::getP1_0c() const { return m_rtlSDRThread ? m_rtlSDRThread->p1_0c() : -1; }
int RTLSDRInput::getP1_0e() const { return m_rtlSDRThread ? m_rtlSDRThread->p1_0e() : -1; }

