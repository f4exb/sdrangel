///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2020 Jon Beniston, M7RCE <jon@beniston.com>                     //
// Copyright (C) 2020 Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#include <errno.h>
#include <algorithm>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

#include <QDebug>

#include <uhd/types/stream_cmd.hpp>

#include "dsp/dspcommands.h"
#include "usrp/deviceusrpparam.h"
#include "usrpinputthread.h"
#include "usrpinput.h"

USRPInputThread::USRPInputThread(DeviceUSRPParams *deviceParams, int channel, SampleSinkFifo* sampleFifo,
  ReplayBuffer<qint16> *replayBuffer, MessageQueue *reportQueue, QObject* parent) :
    QThread(parent),
    m_running(false),
    m_started(false),
    m_runStarted(false),
    m_packets(0),
    m_overflows(0),
    m_timeouts(0),
    m_receiving(false),
    m_failed(false),
    m_generation(0),
    m_buf(nullptr),
    m_buf8(nullptr),
    m_bufSamples(0),
    m_sampleFifo(sampleFifo),
    m_replayBuffer(replayBuffer),
    m_log2Decim(0),
    m_deviceParams(deviceParams),
    m_channel(channel),
    m_reportQueue(reportQueue),
    m_detached(false)
{
    setObjectName("USRPInput");
    // Executes in the thread this object was created in (the device engine thread), not in run()
    connect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, this, &USRPInputThread::handleInputMessages);
}

USRPInputThread::~USRPInputThread()
{
    stopWork();
    delete[] m_buf;
    delete[] m_buf8;
}

// Set stream once it has been created. Must be called before startWork()
void USRPInputThread::setStream(uhd::rx_streamer::sptr stream, size_t bufSamples, bool sc8)
{
    m_stream = stream;
    m_bufSamples = bufSamples;
    m_convertBuffer.resize(bufSamples);
    delete[] m_buf;
    delete[] m_buf8;
    // *2 as samples are I+Q
    m_buf = new qint16[2*bufSamples];
    std::fill(m_buf, m_buf + 2*bufSamples, 0);
    m_buf8 = sc8 ? new qint8[2*bufSamples] : nullptr;
}

void USRPInputThread::issueStreamCmd(bool start)
{
    uhd::stream_cmd_t stream_cmd(start ? uhd::stream_cmd_t::STREAM_MODE_START_CONTINUOUS : uhd::stream_cmd_t::STREAM_MODE_STOP_CONTINUOUS);
    stream_cmd.num_samps = size_t(0);
    stream_cmd.stream_now = true;
    stream_cmd.time_spec = uhd::time_spec_t();

    if (m_stream)
    {
        m_stream->issue_stream_cmd(stream_cmd);
        qDebug() << "USRPInputThread::issueStreamCmd " << (start ? "start" : "stop");
    }
    else
    {
        qDebug() << "USRPInputThread::issueStreamCmd m_stream is null";
    }
}

// Release reference to stream, so it's destroyed before the device. Thread must be stopped.
void USRPInputThread::releaseStream()
{
    m_stream = nullptr;
}

void USRPInputThread::startWork()
{
    if (m_started) return; // return if running already
    if (m_failed) return; // E.g. resumed by a buddy before our stop: the device may be gone

    // A buddy's stream found the device gone (unplugged) while we were suspended: don't call the device,
    // UHD can abort the process then. Stop as if our own stream had failed
    if (deviceGone())
    {
        m_failed = true;
        reportFailure("Receive stopped: the device is gone");
        return;
    }

    if (!m_stream)
    {
        qWarning("USRPInputThread::startWork: no stream");
        return;
    }

    try
    {
        // Start streaming
        issueStreamCmd(true);

        // Counts aren't reset here: a thread is created for each start, and buddies stop and start it again while
        // setting up their streams, which reset them
        m_receiving = false;

        qDebug("USRPInputThread::startWork: stream started");
    }
    catch (std::exception& e)
    {
        qDebug() << "USRPInputThread::startWork: exception: " << e.what();
    }

    // Wait for run() to start. Use a separate flag to m_running, as run() may exit immediately on error
    m_runStarted = false;
    m_started = true;
    m_startWaitMutex.lock();
    start();
    while (!m_runStarted) {
        m_startWaiter.wait(&m_startWaitMutex, 100);
    }
    m_startWaitMutex.unlock();
}

void USRPInputThread::stopWork()
{
    if (!m_started) return; // return if not running

    m_started = false;
    m_running = false;
    wait();

    // After the stream failed (E.g. the device was unplugged), don't call the device, which may be gone:
    // UHD can abort the process then. Also when a buddy's stream found the device gone (suspended by its stop)
    if (m_failed || deviceGone())
    {
        qDebug("USRPInputThread::stopWork: stream failed: not stopped on the device");
        return;
    }

    try
    {
        uhd::rx_metadata_t md;

        // Stop streaming
        issueStreamCmd(false);

        // Clear out any data left in the stream, otherwise we'll get an
        // exception 'recv buffer smaller than vrt packet offset' when restarting
        // Limit number of iterations, in case device has been disconnected
        const int maxFlushes = 1000;
        md.end_of_burst = false;
        md.error_code = uhd::rx_metadata_t::ERROR_CODE_NONE;
        for (int i = 0; (i < maxFlushes) && !md.end_of_burst && (md.error_code != uhd::rx_metadata_t::ERROR_CODE_TIMEOUT); i++)
        {
            try
            {
                md.reset();
                recv(md, 0.1);
            }
            catch (std::exception& e)
            {
                qDebug() << "USRPInputThread::stopWork: exception while flushing buffers: " << e.what();
                break;
            }
        }

        qDebug("USRPInputThread::stopWork: stream stopped");
    }
    catch (std::exception& e)
    {
        qDebug() << "USRPInputThread::stopWork: exception: " << e.what();
    }
}

// Receive samples into m_buf. recv() calls for different streams on the same device
// may need to be serialised (See DeviceUSRPRecvLock)
size_t USRPInputThread::recv(uhd::rx_metadata_t& md, double timeout)
{
    char *buf = m_buf8 ? reinterpret_cast<char *>(m_buf8) : reinterpret_cast<char *>(m_buf);

    if (!m_deviceParams || !m_deviceParams->m_recvLock.isEnabled()) {
        return m_stream->recv(buf, m_bufSamples, md, timeout);
    }

    // Without a buddy's stream, wait in recv() (no pause, whose length depends on the OS timer resolution). Under the
    // lock all the same, in case a buddy's stream starts meanwhile
    const bool otherInUse = (m_channel >= 0) && (m_channel < 2) && m_deviceParams->m_rxStreamInUse[1 - m_channel];

    if (!otherInUse)
    {
        std::lock_guard<DeviceUSRPRecvLock> recvLock(m_deviceParams->m_recvLock);
        return m_stream->recv(buf, m_bufSamples, md, timeout);
    }

    // Streams of buddies share one transport, so recv() calls are serialised. Holding the lock while waiting for our
    // samples kept a buddy's samples, which may already be there, from being read: with a slower buddy, whose buffer
    // takes longer to fill, our stream overflowed (measured on a B210: 30.72 MS/s with a 0.96 MS/s buddy overflowed
    // about 3 times a second, with a 30.72 MS/s buddy not). So only take what has arrived while holding the lock,
    // and wait without it, until the buffer is full: decimators need whole buffers
    const size_t bytesPerSample = m_buf8 ? 2 * sizeof(qint8) : 2 * sizeof(qint16);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeout);
    size_t received = 0;
    uhd::rx_metadata_t packetMd;

    while (true)
    {
        size_t samples;

        {
            std::lock_guard<DeviceUSRPRecvLock> recvLock(m_deviceParams->m_recvLock);
            samples = m_stream->recv(buf + received * bytesPerSample, m_bufSamples - received, packetMd, 0.0);
        }

        if ((received == 0) && (samples > 0)) {
            md = packetMd; // Metadata (time) of the first samples
        }

        received += samples;

        if ((packetMd.error_code != uhd::rx_metadata_t::ERROR_CODE_NONE) && (packetMd.error_code != uhd::rx_metadata_t::ERROR_CODE_TIMEOUT))
        {
            // Overflow or other error: return what we have with it
            const uhd::time_spec_t timeSpec = md.time_spec;
            md = packetMd;
            if (received > samples) {
                md.time_spec = timeSpec;
            }
            return received;
        }

        if ((received >= m_bufSamples) || packetMd.end_of_burst)
        {
            md.error_code = uhd::rx_metadata_t::ERROR_CODE_NONE;
            md.end_of_burst = packetMd.end_of_burst; // Stream stopped (See stopWork)
            return received;
        }

        if (std::chrono::steady_clock::now() >= deadline)
        {
            // Partially filled buffer: return what we have, rather than reporting a timeout, which would restart the stream
            md.error_code = received > 0 ? uhd::rx_metadata_t::ERROR_CODE_NONE : uhd::rx_metadata_t::ERROR_CODE_TIMEOUT;
            return received;
        }

        // Nothing more there yet. UHD queues 256 packets (about 17 ms at 61.44 MS/s in 16 bits, more at the lower
        // rates of two Rx streams), so a pause well below a packet's duration at low rates (about 4 ms at 1 MS/s)
        // costs no samples and little CPU
        if (samples == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
    }
}

void USRPInputThread::setLog2Decimation(unsigned int log2_decim)
{
    m_log2Decim = log2_decim;
}

void USRPInputThread::run()
{
    uhd::rx_metadata_t md;

    // Higher priority, so streaming isn't delayed by other threads
    DeviceUSRP::setStreamingThreadPriority();

    // Hold mutex, so wake can't occur between startWork() checking m_runStarted and waiting
    m_startWaitMutex.lock();
    m_running = true;
    m_runStarted = true;
    m_startWaiter.wakeAll();
    m_startWaitMutex.unlock();

    try
    {
        while (m_running)
        {
            md.reset();
            const size_t samples_received = recv(md, DeviceUSRP::m_streamTimeout);

            m_packets++;
            if (samples_received != m_bufSamples)
            {
                qDebug("USRPInputThread::run - received %zu/%zu samples", samples_received, m_bufSamples);
            }
            if (md.error_code ==  uhd::rx_metadata_t::ERROR_CODE_TIMEOUT)
            {
                qDebug("USRPInputThread::run - timeout - ending thread");
                m_timeouts++;
                m_receiving = false;
                // Restart streaming
                issueStreamCmd(false);
                issueStreamCmd(true);
                qDebug("USRPInputThread::run - timeout - restarting");
            }
            else if (md.error_code ==  uhd::rx_metadata_t::ERROR_CODE_OVERFLOW)
            {
                qDebug("USRPInputThread::run - overflow");
                m_overflows++;
            }
            else if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_LATE_COMMAND)
                qDebug("USRPInputThread::run - late command error");
            else if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_BROKEN_CHAIN)
                qDebug("USRPInputThread::run - broken chain error");
            else if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_ALIGNMENT)
                qDebug("USRPInputThread::run - alignment error");
            else if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_BAD_PACKET)
                qDebug("USRPInputThread::run - bad packet error");

            if (samples_received > 0)
            {
                m_receiving = true;

                // 8 bit samples widened to 16, full scale as 16 bit samples' (outside the device's receive lock)
                if (m_buf8)
                {
                    for (size_t i = 0; i < 2 * samples_received; i++) {
                        m_buf[i] = (qint16) (m_buf8[i] * 256);
                    }
                }

                callbackIQ(m_buf, 2 * samples_received);
            }
        }
    }
    catch (std::exception& e)
    {
        // The stream can't continue (E.g. the device was unplugged). Show it: without this the device
        // stayed "running" and its stream "active", while no samples came any more
        qWarning() << "USRPInputThread::run: receive stopped:" << e.what();
        m_failed = true;

        // No more sensor polls, until a stream starts again, and if the device is gone no more device calls at all
        DeviceUSRP::streamFailed(m_deviceParams, e.what());
        reportFailure(QString("Receive stopped: %1").arg(e.what()));
    }

    m_receiving = false;
    m_running = false;
}

void USRPInputThread::reportFailure(const QString& reason)
{
    // Not m_configMutex: it can be held by handleInputMessages while a buddy that holds the device mutex
    // waits in stopWork() for this thread to end, and handleInputMessages may wait for the device mutex
    QMutexLocker reportLocker(&m_reportMutex);

    if (!m_detached && m_reportQueue) {
        m_reportQueue->push(DeviceUSRPShared::MsgStreamFailed::create(m_generation, reason));
    }
}

bool USRPInputThread::deviceGone() const
{
    return m_deviceParams && m_deviceParams->m_deviceGone;
}

//  Decimate according to specified log2 (ex: log2=4 => decim=16)
void USRPInputThread::callbackIQ(const qint16* inBuf, qint32 len)
{
    SampleVector::iterator it = m_convertBuffer.begin();

    // Save data to replay buffer
    m_replayBuffer->lock();
    bool replayEnabled = m_replayBuffer->getSize() > 0;
    if (replayEnabled) {
        m_replayBuffer->write(inBuf, len);
    }

    const qint16* buf = inBuf;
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

        switch (m_log2Decim)
        {
        case 0:
            m_decimatorsIQ.decimate1(&it, buf, len);
            break;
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

    m_replayBuffer->unlock();

    m_sampleFifo->write(m_convertBuffer.begin(), it);
}

void USRPInputThread::getStreamStatus(bool& active, quint32& overflows, quint32& timeouts)
{
    //qDebug() << "USRPInputThread::getStreamStatus " << m_packets << " " << m_overflows << " " << m_timeouts;
    active = m_running && m_receiving;
    overflows = m_overflows;
    timeouts = m_timeouts;
}


// Stop applying settings to the device and sending reports, waiting for any settings being applied to complete.
// Used when stopping from a thread other than the device engine thread (E.g. when USRPInput is being destroyed)
void USRPInputThread::detach()
{
    QMutexLocker mutexLocker(&m_configMutex); // Wait for settings being applied
    QMutexLocker reportLocker(&m_reportMutex);
    m_detached = true;
}

void USRPInputThread::handleInputMessages()
{
    QMutexLocker mutexLocker(&m_configMutex);
    Message* message;

    // Merge consecutive configuration messages, so we only apply the latest settings.
    // This avoids a backlog of slow device calls (E.g. when a slider is dragged)
    bool pendingConfig = false;
    USRPInputSettings settings;
    QList<QString> settingsKeys;
    bool force = false;

    auto applyPendingConfig = [&]() {
        if (pendingConfig)
        {
            if (settingsKeys.contains("log2SoftDecim") || force) {
                setLog2Decimation(settings.m_log2SoftDecim);
            }
            applyDeviceSettings(m_deviceParams, m_channel, settings, settingsKeys, force, true, true, m_reportQueue);
            pendingConfig = false;
            settingsKeys.clear();
            force = false;
        }
    };

    while ((message = m_inputMessageQueue.pop()) != nullptr)
    {
        if (m_detached)
        {
            delete message;
            continue;
        }

        if (USRPInput::MsgConfigureUSRP::match(*message))
        {
            const USRPInput::MsgConfigureUSRP& conf = (const USRPInput::MsgConfigureUSRP&) *message;

            if (conf.getForce() || !pendingConfig)
            {
                settings = conf.getSettings();
                settingsKeys = conf.getSettingsKeys();
                force = force || conf.getForce();
            }
            else
            {
                settings.applySettings(conf.getSettingsKeys(), conf.getSettings());
                for (const auto& key : conf.getSettingsKeys())
                {
                    if (!settingsKeys.contains(key)) {
                        settingsKeys.append(key);
                    }
                }
            }
            pendingConfig = true;
        }
        else
        {
            // Keep ordering with respect to other messages
            applyPendingConfig();

            if (DeviceUSRPShared::MsgReadDeviceSampleRate::match(*message)) {
                readBackSampleRate();
            } else {
                qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
            }
        }

        delete message;
    }

    if (!m_detached) {
        applyPendingConfig();
    }
}

void USRPInputThread::readBackSampleRate()
{
    uhd::usrp::multi_usrp::sptr device = m_deviceParams ? m_deviceParams->getDevice() : nullptr;

    if (!device) {
        return;
    }

    QMutexLocker mutexLocker(&m_deviceParams->m_mutex);

    try
    {
        double sampleRate = DeviceUSRP::getSampleRate(device, true, m_channel);
        double masterClockRate = device->get_master_clock_rate();

        if (m_reportQueue) {
            m_reportQueue->push(DeviceUSRPShared::MsgReportDeviceSettings::create(true, sampleRate, masterClockRate, false, "", false));
        }
    }
    catch (std::exception& e)
    {
        qDebug() << "USRPInputThread::readBackSampleRate: exception: " << e.what();
    }
}

// Apply settings to the device and send what was actually set to reportQueue.
// applyChannelSettings - apply settings that require the channel to be acquired. If false, only GPIO settings are applied.
// applyBandwidth - apply LPF bandwidth, which shouldn't be applied until after the stream is created
void USRPInputThread::applyDeviceSettings(
    DeviceUSRPParams *deviceParams,
    int channel,
    const USRPInputSettings& settings,
    const QList<QString>& settingsKeys,
    bool force,
    bool applyChannelSettings,
    bool applyBandwidth,
    MessageQueue *reportQueue)
{
    uhd::usrp::multi_usrp::sptr device = deviceParams ? deviceParams->getDevice() : nullptr;

    if (!device) {
        return;
    }

    QMutexLocker mutexLocker(&deviceParams->m_mutex);
    bool reapplySomeSettings = false;
    bool checkRates          = false;
    bool checkClockSource    = false;
    QString sampleRateError; // Shown in the GUI: E.g. a rate refused while both chains run

    // Apply each setting separately, so a failure (E.g. an antenna name not supported by the
    // daughterboard) doesn't prevent other settings from being applied
    auto apply = [](const char *what, const std::function<void()>& func) {
        try {
            func();
        } catch (std::exception &e) {
            qWarning() << "USRPInputThread::applyDeviceSettings: failed to set" << what << ":" << e.what();
        }
    };

    auto setGain = [&]() {
        if (settings.m_gainMode == USRPInputSettings::GAIN_AUTO)
        {
            try {
                device->set_rx_agc(true, channel);
                qDebug() << "USRPInputThread::applyDeviceSettings: AGC enabled for channel " << channel;
            } catch (uhd::not_implemented_error &e) {
                qDebug() << "USRPInputThread::applyDeviceSettings: AGC not implemented on this radio. Please set to manual.";
            }
        }
        else
        {
            try {
                device->set_rx_agc(false, channel);
                DeviceUSRP::restoreManualRxGains(device);
            } catch (uhd::not_implemented_error &e) {
                // Ignore
            }
            device->set_rx_gain(settings.m_gain, channel);
            qDebug() << "USRPInputThread::applyDeviceSettings: gain set to " << settings.m_gain << " for channel " << channel;
        }
    };

    if (applyChannelSettings)
    {
        if (settingsKeys.contains("clockSource") || force)
        {
            try
            {
                device->set_clock_source(settings.m_clockSource.toStdString(), 0);
                qDebug() << "USRPInputThread::applyDeviceSettings: clock set to " << settings.m_clockSource;
            }
            catch (std::exception &e)
            {
                // An exception will be thrown if the clock is not detected
                // however, get_clock_source called below will still say the clock has is set
                qCritical() << "USRPInputThread::applyDeviceSettings: could not set clock " << settings.m_clockSource;
                // So, default back to internal
                apply("clock source to internal", [&]() { device->set_clock_source("internal", 0); });
            }
            // Report actual clock source, in case requested clock couldn't be set
            checkClockSource = true;
            reapplySomeSettings = true;
        }

        if (settingsKeys.contains("devSampleRate") || force)
        {
            try
            {
                DeviceUSRP::setSampleRate(deviceParams, true, channel, settings.m_devSampleRate);
                qDebug("USRPInputThread::applyDeviceSettings: sample rate set to %d", settings.m_devSampleRate);
            }
            catch (std::exception &e)
            {
                qWarning() << "USRPInputThread::applyDeviceSettings: failed to set sample rate:" << e.what();
                sampleRateError = QString::fromStdString(e.what());
            }
            checkRates = true;
            reapplySomeSettings = true;
        }

        if (settingsKeys.contains("centerFrequency")
            || settingsKeys.contains("loOffset")
            || settingsKeys.contains("transverterMode")
            || settingsKeys.contains("transverterDeltaFrequency")
            || force)
        {
            apply("frequency", [&]() {
                qint64 deviceCenterFrequency = settings.m_centerFrequency;
                deviceCenterFrequency -= settings.m_transverterMode ? settings.m_transverterDeltaFrequency : 0;
                deviceCenterFrequency = deviceCenterFrequency < 0 ? 0 : deviceCenterFrequency;
                uhd::tune_request_t tuneRequest = settings.m_loOffset != 0
                    ? uhd::tune_request_t(deviceCenterFrequency, settings.m_loOffset)
                    : uhd::tune_request_t(deviceCenterFrequency);
                device->set_rx_freq(tuneRequest, channel);
                qDebug("USRPInputThread::applyDeviceSettings: frequency set to %lld with LO offset %d", deviceCenterFrequency, settings.m_loOffset);
            });
        }

        if (settingsKeys.contains("dcBlock") || force) {
            apply("DC offset correction", [&]() { device->set_rx_dc_offset(settings.m_dcBlock, channel); });
        }

        if (settingsKeys.contains("iqCorrection") || force) {
            apply("IQ correction", [&]() { device->set_rx_iq_balance(settings.m_iqCorrection, channel); });
        }

        if (settingsKeys.contains("gainMode") || settingsKeys.contains("gain") || force) {
            apply("gain", setGain);
        }

        if (applyBandwidth && (settingsKeys.contains("lpfBW") || force))
        {
            apply("LPF bandwidth", [&]() {
                DeviceUSRP::setBandwidth(deviceParams, true, channel, settings.m_lpfBW);
                qDebug("USRPInputThread::applyDeviceSettings: LPF BW: %f for channel %d", settings.m_lpfBW, channel);
            });
        }

        if (settingsKeys.contains("antennaPath") || force)
        {
            apply("antenna", [&]() {
                device->set_rx_antenna(settings.m_antennaPath.toStdString(), channel);
                qDebug("USRPInputThread::applyDeviceSettings: antenna set to %s on channel %d", qPrintable(settings.m_antennaPath), channel);
            });
        }
    }

    const std::string gpioBank = "FP0"; // Front Panel GPIO
    // The GPIO is the device's, not the channel's: when all settings are applied (E.g. on start), don't overwrite
    // what a buddy with a stream set (measured on a B210: a starting buddy set direction and pins to 0). Changes always apply
    const bool forceGPIO = force && !DeviceUSRP::otherStreamInUse(deviceParams, true, channel);

    if (settingsKeys.contains("gpioDir") || forceGPIO)
    {
        apply("GPIO direction", [&]() {
            std::vector<std::string> banks = device->get_gpio_banks(0);

            if (std::find(banks.begin(), banks.end(), gpioBank) != banks.end())
            {
                device->set_gpio_attr(gpioBank, "CTRL", ~settings.m_gpioDir, 0xff); // 0 for GPIO, 1 for ATR
                device->set_gpio_attr(gpioBank, "DDR", settings.m_gpioDir, 0xff); // 0 for input, 1 for output
                qDebug() << "USRPInputThread::applyDeviceSettings: set GPIO dir to" << settings.m_gpioDir;
            }
        });
    }

    if (settingsKeys.contains("gpioPins") || forceGPIO)
    {
        apply("GPIO pins", [&]() {
            std::vector<std::string> banks = device->get_gpio_banks(0);

            if (std::find(banks.begin(), banks.end(), gpioBank) != banks.end())
            {
                device->set_gpio_attr(gpioBank, "OUT", settings.m_gpioPins, 0xff);
                qDebug() << "USRPInputThread::applyDeviceSettings: set GPIO pins to" << settings.m_gpioPins;
            }
        });
    }

    if (reapplySomeSettings && applyBandwidth)
    {
        // Need to re-set bandwidth (and AGC / gain for Rx) after changing sample rate or clock source
        apply("LPF bandwidth", [&]() { DeviceUSRP::setBandwidth(deviceParams, true, channel, settings.m_lpfBW); });
        apply("gain", setGain);
    }

    // Report what was actually set, so USRPInput can update its settings and inform buddies and GUI
    double sampleRate = 0.0;
    double masterClockRate = 0.0;
    QString clockSource;

    if (checkRates)
    {
        try
        {
            // Check if requested rate could actually be met and what master clock rate we ended up with
            sampleRate = DeviceUSRP::getSampleRate(device, true, channel);
            masterClockRate = device->get_master_clock_rate();
            qDebug("USRPInputThread::applyDeviceSettings: actual sample rate %f master_clock_rate %f", sampleRate, masterClockRate);
        }
        catch (std::exception &e)
        {
            qDebug() << "USRPInputThread::applyDeviceSettings: could not get sample rate: " << e.what();
            checkRates = false;
        }
    }

    if (checkClockSource)
    {
        try
        {
            clockSource = QString::fromStdString(device->get_clock_source(0));
            qDebug() << "USRPInputThread::applyDeviceSettings: clock source is " << clockSource;
        }
        catch (std::exception &e)
        {
            qDebug() << "USRPInputThread::applyDeviceSettings: could not get clock source: " << e.what();
            checkClockSource = false;
        }
    }

    if ((checkRates || checkClockSource) && reportQueue) {
        reportQueue->push(DeviceUSRPShared::MsgReportDeviceSettings::create(checkRates, sampleRate, masterClockRate, checkClockSource, clockSource, true, sampleRateError, settings.m_devSampleRate));
    }
}
