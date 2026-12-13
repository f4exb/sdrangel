///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2020, 2022-2023 Jon Beniston, M7RCE <jon@beniston.com>          //
// Copyright (C) 2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>         //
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

#include <cstdio>
#include <cstring>
#include <cmath>
#include <regex>
#include <stdexcept>
#include <algorithm>
#include <numeric>
#include <thread>
#include <utility>
#include <vector>

#include <QMutexLocker>

#include <uhd/types/device_addr.hpp>
#include <uhd/utils/thread.hpp>

#include "util/poweroftwo.h"

#include "deviceusrpparam.h"
#include "deviceusrp.h"

void DeviceUSRP::enumOriginDevices(const QString& hardwareId, PluginInterface::OriginDevices& originDevices)
{
    try
    {
        uhd::device_addr_t hint; // Discover all devices
        uhd::device_addrs_t dev_addrs = uhd::device::find(hint);

        if (dev_addrs.size() <= 0)
        {
            qDebug("DeviceUSRP::enumOriginDevices: Could not find any USRP device");
            return;
        }

        for(unsigned i = 0; i != dev_addrs.size(); i++)
        {
            QString id = QString::fromStdString(dev_addrs[i].to_string());
            QString name = QString::fromStdString(dev_addrs[i].get("name", "N/A"));
            QString serial = QString::fromStdString(dev_addrs[i].get("serial", "N/A"));
            QString product = QString::fromStdString(dev_addrs[i].get("product", "N/A"));
            QString displayedName(QString("%1[%2:$1] %3").arg(name).arg(i).arg(serial));

            qDebug() << "DeviceUSRP::enumOriginDevices: found USRP device " << displayedName;

            // Opening some devices can be a little slow, so use hardcoded number of channels,
            // for known devices
            static const QMap<QString, int> channelMap{{"B200", 1}, {"B205", 1}, {"B200mini", 1}, {"B205mini", 1}, {"B206mini", 1}, {"B210", 2}};
            if (channelMap.contains(product))
            {
                originDevices.append(PluginInterface::OriginDevice(
                        displayedName,
                        hardwareId,
                        id,
                        (int)i,
                        channelMap[product],
                        channelMap[product]
                    ));
            }
            else
            {
                DeviceUSRPParams usrpParams;
                usrpParams.open(id, true);
                usrpParams.close();

                originDevices.append(PluginInterface::OriginDevice(
                        displayedName,
                        hardwareId,
                        id,
                        (int)i,
                        usrpParams.m_nbRxChannels,
                        usrpParams.m_nbTxChannels
                    ));
            }
        }
    }
    catch (const std::exception& e)
    {
        qDebug() << "DeviceUSRP::enumOriginDevices: exception: " << e.what();
    }
}

void DeviceUSRP::waitForLock(uhd::usrp::multi_usrp::sptr usrp, const QString& clockSource, int channel, bool rx)
{
    int tries;
    const int maxTries = 100;

    try
    {
        // Wait for Ref lock - ref_locked is a motherboard sensor
        if (clockSource != "internal")
        {
            std::vector<std::string> mboardSensorNames = usrp->get_mboard_sensor_names(0);
            if (std::find(mboardSensorNames.begin(), mboardSensorNames.end(), "ref_locked") != mboardSensorNames.end())
            {
                for (tries = 0; !usrp->get_mboard_sensor("ref_locked", 0).to_bool() && (tries < maxTries); tries++)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                if (tries == maxTries)
                    qCritical("DeviceUSRP::waitForLock: Failed to lock ref");
            }
        }

        // Wait for LO lock
        std::vector<std::string> sensorNames = rx ? usrp->get_rx_sensor_names(channel) : usrp->get_tx_sensor_names(channel);
        if (std::find(sensorNames.begin(), sensorNames.end(), "lo_locked") != sensorNames.end())
        {
            for (tries = 0; !(rx ? usrp->get_rx_sensor("lo_locked", channel) : usrp->get_tx_sensor("lo_locked", channel)).to_bool() && (tries < maxTries); tries++)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (tries == maxTries)
                qCritical("DeviceUSRP::waitForLock: Failed to lock %s LO", rx ? "Rx" : "Tx");
        }
    }
    catch (const std::exception& e)
    {
        qWarning() << "DeviceUSRP::waitForLock: exception: " << e.what();
    }
}

bool DeviceUSRP::channelsShareLO(uhd::usrp::multi_usrp::sptr usrp, bool rx, int channelA, int channelB)
{
    if (!usrp || (channelA < 0) || (channelB < 0)) {
        return false;
    }
    if (channelA == channelB) {
        return true;
    }

    try
    {
        // Assume channels on the same daughterboard share an LO (E.g. B210/E310 "A:A A:B", N310 "A:0 A:1"),
        // whereas channels on different daughterboards do not (E.g. X310 "A:0 B:0")
        if (usrp->get_num_mboards() != 1) {
            return false;
        }

        uhd::usrp::subdev_spec_t spec = rx ? usrp->get_rx_subdev_spec(0) : usrp->get_tx_subdev_spec(0);

        if (((size_t) channelA >= spec.size()) || ((size_t) channelB >= spec.size())) {
            return false;
        }

        return spec[channelA].db_name == spec[channelB].db_name;
    }
    catch (const std::exception& e)
    {
        qWarning() << "DeviceUSRP::channelsShareLO: exception: " << e.what();
        return false;
    }
}

bool DeviceUSRP::getTemperature(uhd::usrp::multi_usrp::sptr usrp, bool rx, int channel, double& temperature)
{
    if (!usrp) {
        return false;
    }

    auto contains = [](const std::vector<std::string>& names, const std::string& name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };

    try
    {
        // Motherboard sensor (E.g. E3xx, N3xx)
        if (contains(usrp->get_mboard_sensor_names(0), "temp"))
        {
            temperature = usrp->get_mboard_sensor("temp", 0).to_real();
            return true;
        }

        // Frontend sensor (E.g. B2xx, where it is the AD9361 temperature)
        if ((channel >= 0) && contains(rx ? usrp->get_rx_sensor_names(channel) : usrp->get_tx_sensor_names(channel), "temp"))
        {
            temperature = (rx ? usrp->get_rx_sensor("temp", channel) : usrp->get_tx_sensor("temp", channel)).to_real();
            return true;
        }

        // Frontend sensor in other direction (E.g. B2xx only has temperature sensor on Rx frontend)
        if ((rx ? usrp->get_tx_num_channels() : usrp->get_rx_num_channels()) > 0)
        {
            if (contains(rx ? usrp->get_tx_sensor_names(0) : usrp->get_rx_sensor_names(0), "temp"))
            {
                temperature = (rx ? usrp->get_tx_sensor("temp", 0) : usrp->get_rx_sensor("temp", 0)).to_real();
                return true;
            }
        }
    }
    catch (const std::exception& e)
    {
        qDebug() << "DeviceUSRP::getTemperature: exception: " << e.what();
    }

    return false;
}

// Read about 1ms of samples per recv() call, as reading a single packet (E.g. ~1000 samples)
// per call results in a high per call overhead at high sample rates (E.g. FIFO locking and signalling).
// Must be at least the maximum number of samples in a packet and a power of two (for the decimators, see #1161).
// Upper limit avoids too large a latency if the sample rate is reduced while running.
size_t DeviceUSRP::getRecvBufferSamples(size_t maxNumSamps, int sampleRate)
{
    const size_t maxSamples = 16384;
    size_t minSamples = isPowerOfTwo(maxNumSamps) ? maxNumSamps : lowerPowerOfTwo(maxNumSamps);
    size_t samples = sampleRate > 0 ? lowerPowerOfTwo((uint32_t) (sampleRate / 1000)) : minSamples;

    samples = std::min(samples, maxSamples);
    samples = std::max(samples, minSamples);

    return samples;
}

// Set priority of streaming thread higher than normal, so it isn't delayed by other threads (E.g. GUI or DSP),
// which can cause overflows / underflows, as UHD only buffers a few ms of samples by default
void DeviceUSRP::setStreamingThreadPriority()
{
    if (!uhd::set_thread_priority_safe()) {
        qDebug("DeviceUSRP::setStreamingThreadPriority: Failed to set thread priority");
    }
}

// When UHD chooses the master clock rate automatically (B2xx), each time a channel's sample rate is set,
// it chooses one that's a multiple of the LCM of the sample rates of all channels (Rx and Tx), including
// those that haven't been changed yet. So when changing the sample rate of all channels, if no supported
// clock rate is a multiple of both the old and new rates (E.g. 8 and 9 MS/s), the clock rate is left unchanged,
// and the sample rate is coerced to what can be achieved with it (E.g. 8 MS/s).
// To avoid this, set the master clock rate for the new sample rate first, using the same rules as UHD.
bool DeviceUSRP::setMasterClockRateForSampleRate(uhd::usrp::multi_usrp::sptr usrp, double sampleRate, size_t nbChannels)
{
    const std::string autoTickRatePath = "/mboards/0/auto_tick_rate";
    uhd::property_tree::sptr properties = usrp->get_device()->get_tree();

    if (!properties->exists(autoTickRatePath) || !properties->access<bool>(autoTickRatePath).get()) {
        return false; // Master clock rate set manually
    }

    uhd::meta_range_t clockRange = usrp->get_master_clock_rate_range();
    const double minClockRate = clockRange.start();
    const double maxClockRate = clockRange.stop() / std::max(nbChannels, (size_t) 1);

    if ((sampleRate <= 0.0) || (sampleRate > maxClockRate)) {
        return false; // Let UHD report the error when the sample rate is set
    }

    const double clockRate = clockRateFor(sampleRate, minClockRate, maxClockRate);

    // Disable automatic selection while sample rates are set, even if the clock rate is already correct,
    // as otherwise it could be changed when the first channel is set
    properties->access<bool>(autoTickRatePath).set(false);

    try
    {
        if (std::abs(usrp->get_master_clock_rate() - clockRate) >= 1.0)
        {
            qDebug("DeviceUSRP::setMasterClockRateForSampleRate: setting master clock rate to %f for sample rate %f", clockRate, sampleRate);
            usrp->set_master_clock_rate(clockRate);
        }
    }
    catch (...)
    {
        // Otherwise automatic selection would be left disabled, and as this function then sees it as manual,
        // it would never be re-enabled
        properties->access<bool>(autoTickRatePath).set(true);
        throw;
    }

    return true;
}

// Highest power of 2 multiple of the sample rate that doesn't exceed the max clock rate (See ad936x_manager::get_auto_tick_rate)
double DeviceUSRP::clockRateFor(double sampleRate, double minClockRate, double maxClockRate)
{
    int multiplier = 1 << (int) std::log2(maxClockRate / sampleRate);
    if ((multiplier == 2) && (sampleRate >= minClockRate)) {
        multiplier = 1;
    }
    return sampleRate * multiplier;
}

// Two chain limit of AD936x devices (B2xx).
// With both Rx or both Tx chains in use, the AD936x sends the samples of the two channels in turn on its one data bus
// to the FPGA, so the bus runs at twice the master clock rate: "In MIMO mode, we output a clock thats 1/2 the frequency
// of the Catalina source-synchronous bus clock to be used as the radio_clk" (UHD fpga/usrp3/top/b200/b200_io.v).
// UHD therefore limits the master clock rate to its highest value divided by the number of channels
// (b200_impl::enforce_tick_rate_limits, ad936x_manager::get_auto_tick_rate): 30.72 MHz for two channels.
// UHD applies this limit to a stream of two channels only. Two streams of one channel each, as two buddies use,
// also put both chains in use (b200_impl::update_enables), but UHD checks each as one channel and so lets
// the master clock rate go up to 61.44 MHz, and chooses it automatically up to that when rates are set or streams created.
// Measured on a B210: with two Rx streams of 15.36 MS/s and a 61.44 MHz master clock, one stream had about 1400 samples
// in 2 s that jumped by more than 10 times the rms sample to sample step, none with 15.36 or 30.72 MHz, nor with one
// stream at 61.44 MHz. So the two chain limit is applied here to two streams as well:
// automatic master clock rate selection is turned off while both chains are in use, and the rate is held at a
// multiple of the rates of all streams in use that is within the limit.
double DeviceUSRP::twoChainRateLimit(uhd::usrp::multi_usrp::sptr usrp)
{
    if (!usrp->get_device()->get_tree()->exists("/mboards/0/auto_tick_rate")) {
        return 0.0;
    }

    return usrp->get_master_clock_rate_range().stop() / 2.0;
}

// Whether both Rx or both Tx chains are in use, counting the stream of the given channel as existing
bool DeviceUSRP::bothChainsInUse(const DeviceUSRPParams *params, bool rx, int channel)
{
    if ((channel < 0) || (channel > 1)) {
        return false;
    }

    const std::atomic<bool> *same = rx ? params->m_rxStreamInUse : params->m_txStreamInUse;
    const std::atomic<bool> *other = rx ? params->m_txStreamInUse : params->m_rxStreamInUse;

    return same[1 - channel] || (other[0] && other[1]);
}

// Set a master clock rate within the two chain limit that is a multiple of the sample rates of the streams in use
// and of sampleRate for the given channel, and turn automatic selection off. m_mutex must be held
bool DeviceUSRP::holdTwoChainClock(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error)
{
    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();
    const double limit = twoChainRateLimit(usrp);
    std::vector<std::pair<QString, double>> rates;

    for (int ch = 0; ch < 2; ch++)
    {
        if (params->m_rxStreamInUse[ch] && !(rx && (ch == channel))) {
            rates.push_back({QString("Rx channel %1").arg(ch), getSampleRate(usrp, true, ch)});
        }
        if (params->m_txStreamInUse[ch] && !(!rx && (ch == channel))) {
            rates.push_back({QString("Tx channel %1").arg(ch), getSampleRate(usrp, false, ch)});
        }
    }

    rates.push_back({QString("%1 channel %2").arg(rx ? "Rx" : "Tx").arg(channel), sampleRate});
    uint64_t lcm = 1;

    for (const auto& rate : rates)
    {
        // A rate of 0 (E.g. from the web API) would make the LCM 0 and the clock rate undefined
        if (!std::isfinite(rate.second) || (rate.second < 1.0))
        {
            error = QString("%1 at %2 S/s: not a valid sample rate").arg(rate.first).arg(rate.second);
            return false;
        }

        if (rate.second - limit >= 1.0)
        {
            error = QString("%1 at %2 MS/s: with both channels in use the sample rate can be %3 MS/s at most")
                .arg(rate.first).arg(rate.second / 1e6).arg(limit / 1e6);
            return false;
        }

        // Checked at each step: the LCM of up to four rates can overflow 64 bits before the end
        if (!lcmWithin(lcm, (uint64_t) std::llround(rate.second), (uint64_t) std::floor(limit), lcm))
        {
            error = QString("No master clock rate of %1 MHz or less suits the sample rates of both channels").arg(limit / 1e6);
            return false;
        }
    }

    const double clockRate = clockRateFor((double) lcm, usrp->get_master_clock_rate_range().start(), limit);
    usrp->get_device()->get_tree()->access<bool>("/mboards/0/auto_tick_rate").set(false);
    params->m_twoChainClock = true;

    if (std::abs(usrp->get_master_clock_rate() - clockRate) >= 1.0)
    {
        qDebug("DeviceUSRP::holdTwoChainClock: both chains in use: master clock rate %f", clockRate);
        usrp->set_master_clock_rate(clockRate);
    }

    return true;
}

// Measured on a B2xx with UHD only (no SDRangel): Tx streams of one channel each at 7.68 MS/s (a tone) and 1.92 MS/s
// (zeros): while both ran, the tone was gone (57 dB above the noise floor of a second receiver -> 1 dB) and its
// channel underflowed about 470 times per second, with the master clock at 30.72 MHz and with UHD choosing it (61.44).
// At 7.68 MS/s both, the tone stayed at 56 dB. UHD doesn't refuse this, so it's refused here, with the reason shown.
// A MIMO device set runs both channels at one rate. m_mutex must be held
bool DeviceUSRP::txRatesConflict(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error)
{
    if (rx || (channel < 0) || (channel > 1) || !params->m_txStreamInUse[1 - channel]) {
        return false;
    }

    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();

    if (twoChainRateLimit(usrp) == 0.0) { // Not an AD936x device
        return false;
    }

    const double otherRate = getSampleRate(usrp, false, 1 - channel);

    if (std::abs(otherRate - sampleRate) < 1.0) {
        return false;
    }

    error = QString("Tx channel %1 runs at %2 MS/s: with both Tx channels in use they need the same sample rate")
        .arg(1 - channel).arg(otherRate / 1e6);
    return true;
}

bool DeviceUSRP::txRateFixed(DeviceUSRPParams *params, int channel)
{
    if ((channel < 0) || (channel > 1) || !params->m_txStreamInUse[channel] || !params->m_txStreamInUse[1 - channel]
        || params->m_streamFailed || !params->getDevice()) {
        return false;
    }

    try {
        return twoChainRateLimit(params->getDevice()) > 0.0;
    } catch (const std::exception&) {
        return false;
    }
}

// With a master clock rate set by the user (device arguments) and both chains in use: refuse the clock above the two
// chain limit, and a rate above it or one the clock can't give exactly (each rate is the clock divided by a whole
// number), rather than let UHD coerce the rate without a word. m_mutex must be held
bool DeviceUSRP::manualClockConflict(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error)
{
    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();
    const double limit = twoChainRateLimit(usrp);

    if ((limit == 0.0) || params->m_twoChainClock || !bothChainsInUse(params, rx, channel)
        || usrp->get_device()->get_tree()->access<bool>("/mboards/0/auto_tick_rate").get()) {
        return false;
    }

    const double clockRate = usrp->get_master_clock_rate();
    const QString stream = QString("%1 channel %2").arg(rx ? "Rx" : "Tx").arg(channel);

    if (clockRate - limit >= 1.0)
    {
        error = QString("Master clock rate %1 MHz: with both channels in use it can be %2 MHz at most")
            .arg(clockRate / 1e6).arg(limit / 1e6);
        return true;
    }

    if (!std::isfinite(sampleRate) || (sampleRate < 1.0))
    {
        error = QString("%1 at %2 S/s: not a valid sample rate").arg(stream).arg(sampleRate);
        return true;
    }

    if (sampleRate - limit >= 1.0)
    {
        error = QString("%1 at %2 MS/s: with both channels in use the sample rate can be %3 MS/s at most")
            .arg(stream).arg(sampleRate / 1e6).arg(limit / 1e6);
        return true;
    }

    const double ratio = clockRate / sampleRate;

    if (std::abs(ratio - std::round(ratio)) > 1e-6 * ratio)
    {
        error = QString("%1 at %2 MS/s: the master clock rate set in the device arguments (%3 MHz) is not a multiple of it")
            .arg(stream).arg(sampleRate / 1e6).arg(clockRate / 1e6);
        return true;
    }

    return false;
}

bool DeviceUSRP::prepareStream(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error)
{
    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();
    const double limit = twoChainRateLimit(usrp);
    params->m_clockPrepared = false;

    if ((limit == 0.0) || !bothChainsInUse(params, rx, channel)) {
        return true;
    }

    try
    {
        if (txRatesConflict(params, rx, channel, sampleRate, error)) {
            return false;
        }
    }
    catch (const std::exception& e)
    {
        error = QString("Could not read the sample rate of the other Tx channel: %1").arg(e.what());
        return false;
    }

    try
    {
        // Master clock rate set by the user (device arguments): keep it, if it and the rate suit both channels
        if (!params->m_twoChainClock && !usrp->get_device()->get_tree()->access<bool>("/mboards/0/auto_tick_rate").get()) {
            return !manualClockConflict(params, rx, channel, sampleRate, error);
        }

        // What to go back to if the stream isn't created after all (See streamNotCreated)
        params->m_clockBeforePrepare = usrp->get_master_clock_rate();
        params->m_twoChainClockBeforePrepare = params->m_twoChainClock;
        params->m_clockPrepared = true;

        return holdTwoChainClock(params, rx, channel, sampleRate, error);
    }
    catch (const std::exception& e)
    {
        error = QString("Could not set the master clock rate for both channels: %1").arg(e.what());
        return false;
    }
}

uhd::rx_streamer::sptr DeviceUSRP::getRxStreamWithWideTxFilter(DeviceUSRPParams *params, const uhd::stream_args_t& args)
{
    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();
    std::vector<std::pair<size_t, double>> txBandwidths; // Tx channel, bandwidth to restore

    // Measured on a B210 transmitting zeros with a 2 MHz Tx filter: starting an Rx stream raised the LO leak from
    // 28 to 55 dB above the noise floor of a second receiver, while with a 20 MHz filter it stayed at 30 to 31 dB
    if (twoChainRateLimit(usrp) > 0.0) // AD936x device
    {
        for (size_t channel = 0; channel < 2; channel++)
        {
            if (!params->m_txStreamInUse[channel]) {
                continue;
            }

            try
            {
                const double bandwidth = usrp->get_tx_bandwidth(channel);
                usrp->set_tx_bandwidth(56e6, channel);
                txBandwidths.push_back({channel, bandwidth});
            }
            catch (const std::exception& e)
            {
                qWarning() << "DeviceUSRP::getRxStreamWithWideTxFilter: could not widen Tx channel" << channel << "filter:" << e.what();
            }
        }
    }

    auto restore = [&]() {
        for (const auto& txBandwidth : txBandwidths)
        {
            try {
                restoreTxBandwidth(params, (int) txBandwidth.first, txBandwidth.second);
            } catch (const std::exception& e) {
                qWarning() << "DeviceUSRP::getRxStreamWithWideTxFilter: could not restore Tx channel" << txBandwidth.first << "filter:" << e.what();
            }
        }
    };

    uhd::rx_streamer::sptr stream;

    try
    {
        stream = usrp->get_rx_stream(args);
    }
    catch (...)
    {
        restore();
        throw;
    }

    restore();

    // The calibration ran with these filters open
    for (const auto& txBandwidth : txBandwidths) {
        txCalibrated(params, (int) txBandwidth.first);
    }

    return stream;
}

// Measured on a B210 transmitting zeros with a 2 MHz Tx filter: started at 433.92 MHz and retuned to 315 MHz,
// the LO leak at 315 MHz was 37 dB above the noise floor of a second receiver, started at 315 MHz 12 dB.
// The calibration is re-run when the LO is more than 100 MHz from where it last ran (ad9361_device_t::tune), which
// is not known here: keep the range of frequencies tuned since, and open the filter when moving 90 MHz outside it
void DeviceUSRP::setTxFrequency(DeviceUSRPParams *params, int channel, const uhd::tune_request_t& request, double rfFrequency)
{
    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();
    const double margin = 90e6;
    const bool tracked = (channel >= 0) && (channel < 2);
    bool widen = false;

    if (tracked && (twoChainRateLimit(usrp) > 0.0)) // AD936x device
    {
        widen = !params->m_txCalKnown[channel]
            || (rfFrequency - params->m_txCalLow[channel] > margin)
            || (params->m_txCalHigh[channel] - rfFrequency > margin);
    }

    double bandwidth = 0.0;

    if (widen)
    {
        bandwidth = usrp->get_tx_bandwidth(channel);
        usrp->set_tx_bandwidth(56e6, channel);
    }

    try
    {
        usrp->set_tx_freq(request, channel);
    }
    catch (...)
    {
        if (widen) {
            restoreTxBandwidth(params, channel, bandwidth);
        }
        throw;
    }

    // The calibration ran last somewhere in the range: it surely ran again (here) only when the new frequency is
    // more than 100 MHz outside it. Otherwise it may not have: then the range grows to include the new frequency
    const double recalibration = 100e6;

    if (widen) {
        restoreTxBandwidth(params, channel, bandwidth);
    }

    if (widen && (!params->m_txCalKnown[channel]
        || (rfFrequency - params->m_txCalHigh[channel] > recalibration)
        || (params->m_txCalLow[channel] - rfFrequency > recalibration)))
    {
        params->m_txCalKnown[channel] = true;
        params->m_txCalLow[channel] = rfFrequency;
        params->m_txCalHigh[channel] = rfFrequency;
    }
    else if (tracked && params->m_txCalKnown[channel])
    {
        params->m_txCalLow[channel] = std::min(params->m_txCalLow[channel], rfFrequency);
        params->m_txCalHigh[channel] = std::max(params->m_txCalHigh[channel], rfFrequency);
    }

    if (tracked) {
        copyTxCalToSharedLO(params, channel);
    }
}

// Where the channels share the Tx LO (E.g. B210), tuning one moves the LO of the other: both have the same record
void DeviceUSRP::copyTxCalToSharedLO(DeviceUSRPParams *params, int channel)
{
    const int other = 1 - channel;

    if (channelsShareLO(params->getDevice(), false, channel, other))
    {
        params->m_txCalKnown[other] = params->m_txCalKnown[channel];
        params->m_txCalLow[other] = params->m_txCalLow[channel];
        params->m_txCalHigh[other] = params->m_txCalHigh[channel];
    }
}

void DeviceUSRP::txCalibrated(DeviceUSRPParams *params, int channel)
{
    if ((channel < 0) || (channel > 1)) {
        return;
    }

    try
    {
        // The RF LO, where the calibration ran: get_tx_freq() is the LO less the DSP shift (LO offset), as is the
        // frequency setTxFrequency() is given less its LO offset
        uhd::usrp::multi_usrp::sptr usrp = params->getDevice();
        const uhd::usrp::subdev_spec_t spec = usrp->get_tx_subdev_spec(0);

        if ((size_t) channel >= spec.size()) {
            throw std::runtime_error("no Tx front end");
        }

        const std::string freqPath = "/mboards/0/dboards/" + spec[channel].db_name
            + "/tx_frontends/" + spec[channel].sd_name + "/freq/value";
        const double frequency = usrp->get_device()->get_tree()->access<double>(freqPath).get();
        params->m_txCalKnown[channel] = true;
        params->m_txCalLow[channel] = frequency;
        params->m_txCalHigh[channel] = frequency;
    }
    catch (const std::exception&)
    {
        params->m_txCalKnown[channel] = false; // The next retune opens the filter
    }

    copyTxCalToSharedLO(params, channel);
}

void DeviceUSRP::streamCreated(DeviceUSRPParams *params, bool rx, int channel)
{
    params->m_clockPrepared = false; // The clock prepareStream() chose stays

    if ((channel >= 0) && (channel < 2))
    {
        (rx ? params->m_rxStreamInUse : params->m_txStreamInUse)[channel] = true;

        if (!rx)
        {
            // Not counted against the new stream: messages left from a previous stream of this channel
            QMutexLocker asyncLocker(&params->m_txAsyncMutex);
            params->m_txUnderflows[channel] = 0;
            params->m_txDroppedPackets[channel] = 0;
        }
    }
}

void DeviceUSRP::streamDestroyed(DeviceUSRPParams *params, bool rx, int channel)
{
    if ((channel >= 0) && (channel < 2))
    {
        (rx ? params->m_rxStreamInUse : params->m_txStreamInUse)[channel] = false;
        (rx ? params->m_rxBandwidth : params->m_txBandwidth)[channel] = 0.0;

        // The device is gone (unplugged): only the records change, as any call to the device may abort the process
        // in UHD then. The clock hold is dropped from the records when no two chains are left (the device with it)
        if (params->m_deviceGone)
        {
            const bool bothRx = params->m_rxStreamInUse[0] && params->m_rxStreamInUse[1];
            const bool bothTx = params->m_txStreamInUse[0] && params->m_txStreamInUse[1];

            if (!bothRx && !bothTx) {
                params->m_twoChainClock = false;
            }

            return;
        }

        // The filter one AD936x shares between both chains no longer needs to suit this channel
        const int other = 1 - channel;
        const double otherBandwidth = (rx ? params->m_rxBandwidth : params->m_txBandwidth)[other];

        if ((rx ? params->m_rxStreamInUse : params->m_txStreamInUse)[other] && (otherBandwidth > 0.0))
        {
            try {
                setBandwidth(params, rx, other, otherBandwidth);
            } catch (const std::exception& e) {
                qWarning() << "DeviceUSRP::streamDestroyed: could not set the filter of channel" << other << ":" << e.what();
            }
        }
    }

    if (!params->m_deviceGone) {
        releaseTwoChainClock(params);
    }
}

void DeviceUSRP::streamNotCreated(DeviceUSRPParams *params)
{
    // prepareStream() may have changed and held the master clock for a pair that didn't come into being: set the
    // rate the running streams had back (their rates suited it), and the hold state from before
    if (params->m_clockPrepared)
    {
        params->m_clockPrepared = false;
        uhd::usrp::multi_usrp::sptr usrp = params->getDevice();

        try
        {
            if (usrp && (params->m_clockBeforePrepare > 0.0) && (std::abs(usrp->get_master_clock_rate() - params->m_clockBeforePrepare) >= 1.0)) {
                usrp->set_master_clock_rate(params->m_clockBeforePrepare);
            }
        }
        catch (const std::exception& e)
        {
            qWarning() << "DeviceUSRP::streamNotCreated: could not set the master clock rate back:" << e.what();
        }

        if (!params->m_twoChainClockBeforePrepare && usrp)
        {
            params->m_twoChainClock = false;

            try {
                enableAutoMasterClockRate(usrp);
            } catch (const std::exception& e) {
                qWarning() << "DeviceUSRP::streamNotCreated: could not enable automatic master clock rate:" << e.what();
            }
        }
    }

    releaseTwoChainClock(params);
}

// Back to one chain: UHD may choose the master clock rate again
void DeviceUSRP::releaseTwoChainClock(DeviceUSRPParams *params)
{
    const bool bothRx = params->m_rxStreamInUse[0] && params->m_rxStreamInUse[1];
    const bool bothTx = params->m_txStreamInUse[0] && params->m_txStreamInUse[1];

    if (params->m_twoChainClock && !bothRx && !bothTx)
    {
        params->m_twoChainClock = false;

        try {
            enableAutoMasterClockRate(params->getDevice());
        } catch (const std::exception& e) {
            qWarning() << "DeviceUSRP::releaseTwoChainClock: could not enable automatic master clock rate:" << e.what();
        }
    }
}

// Measured on a B210 with two Tx streams of 7.68 MS/s: setting one channel's Tx filter to 1 MHz lowered the other
// channel's carrier at +3 MHz from 73 to 34 dB above the noise floor of a second receiver, while its own setting
// still showed 20 MHz: the AD936x has one Tx and one Rx filter for both chains (ad9361_device_t::set_bw_filter).
// So with both chains in use, the filter is set to the wider of the two channels' requests.
void DeviceUSRP::setBandwidth(DeviceUSRPParams *params, bool rx, int channel, double bandwidth)
{
    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();
    double filter = bandwidth;

    if ((channel >= 0) && (channel < 2))
    {
        double *requested = rx ? params->m_rxBandwidth : params->m_txBandwidth;
        const std::atomic<bool> *inUse = rx ? params->m_rxStreamInUse : params->m_txStreamInUse;
        const int other = 1 - channel;
        requested[channel] = bandwidth;

        if ((twoChainRateLimit(usrp) > 0.0) && inUse[other] && (requested[other] > filter)) { // AD936x device
            filter = requested[other];
        }
    }

    if (rx) {
        usrp->set_rx_bandwidth(filter, channel);
    } else {
        usrp->set_tx_bandwidth(filter, channel);
    }
}

// Set the Tx filter back after it was opened for the Tx LO leakage calibration: to the channel's request,
// or if there is none, to the bandwidth it had
void DeviceUSRP::restoreTxBandwidth(DeviceUSRPParams *params, int channel, double previous)
{
    const bool requested = (channel >= 0) && (channel < 2) && (params->m_txBandwidth[channel] > 0.0);

    if (requested) {
        setBandwidth(params, false, channel, params->m_txBandwidth[channel]);
    } else {
        params->getDevice()->set_tx_bandwidth(previous, channel);
    }
}

bool DeviceUSRP::otherStreamInUse(const DeviceUSRPParams *params, bool rx, int channel)
{
    for (int ch = 0; ch < 2; ch++)
    {
        if (params->m_rxStreamInUse[ch] && !(rx && (ch == channel))) {
            return true;
        }
        if (params->m_txStreamInUse[ch] && !(!rx && (ch == channel))) {
            return true;
        }
    }

    return false;
}

// Measured on a B210 with two Tx streams: of 175 underflow messages, 91 were read by the stream of the other channel,
// as b200_impl puts the messages of all Tx streams in one queue, which recv_async_msg of any stream reads
void DeviceUSRP::readTxAsyncMessages(DeviceUSRPParams *params, uhd::tx_streamer::sptr stream, int channel,
    quint32& underflows, quint32& droppedPackets)
{
    QMutexLocker asyncLocker(&params->m_txAsyncMutex);
    const bool shared = params->m_txAsyncShared && (channel >= 0) && (channel < 2);
    uhd::async_metadata_t md;

    while (stream->recv_async_msg(md, 0.0))
    {
        const bool underflow = (md.event_code & uhd::async_metadata_t::EVENT_CODE_UNDERFLOW)
            || (md.event_code & uhd::async_metadata_t::EVENT_CODE_UNDERFLOW_IN_PACKET);
        const bool dropped = (md.event_code & uhd::async_metadata_t::EVENT_CODE_SEQ_ERROR)
            || (md.event_code & uhd::async_metadata_t::EVENT_CODE_SEQ_ERROR_IN_BURST);

        if (!shared)
        {
            underflows += underflow ? 1 : 0;
            droppedPackets += dropped ? 1 : 0;
        }
        else if (md.channel < 2)
        {
            params->m_txUnderflows[md.channel] += underflow ? 1 : 0;
            params->m_txDroppedPackets[md.channel] += dropped ? 1 : 0;
        }
    }

    if (shared)
    {
        underflows += params->m_txUnderflows[channel];
        droppedPackets += params->m_txDroppedPackets[channel];
        params->m_txUnderflows[channel] = 0;
        params->m_txDroppedPackets[channel] = 0;
    }
}

// Measured on a B210 unplugged while streaming: recv() and send() failed with
// "EnvironmentError: IOError: usb rx6 transfer status: LIBUSB_TRANSFER_NO_DEVICE" (tx2 for send())
void DeviceUSRP::streamFailed(DeviceUSRPParams *params, const char *error)
{
    if (!params) {
        return;
    }

    if (error && std::strstr(error, "NO_DEVICE")) {
        params->m_deviceGone = true;
    }

    params->m_streamFailed = true;
}

void DeviceUSRP::enableAutoMasterClockRate(const uhd::usrp::multi_usrp::sptr& usrp)
{
    usrp->get_device()->get_tree()->access<bool>("/mboards/0/auto_tick_rate").set(true);
}

void DeviceUSRP::restoreManualRxGains(uhd::usrp::multi_usrp::sptr usrp)
{
    try
    {
        uhd::property_tree::sptr tree = usrp->get_device()->get_tree();
        const uhd::usrp::subdev_spec_t spec = usrp->get_rx_subdev_spec(0);
        const size_t nbChannels = std::min(usrp->get_rx_num_channels(), spec.size());

        for (size_t channel = 0; channel < nbChannels; channel++)
        {
            const std::string agcPath = "/mboards/0/dboards/" + spec[channel].db_name
                + "/rx_frontends/" + spec[channel].sd_name + "/gain/agc/enable";

            // Devices without AGC aren't affected; channels in AGC have no manual gain to restore
            if (tree->exists(agcPath) && !tree->access<bool>(agcPath).get()) {
                usrp->set_rx_gain(usrp->get_rx_gain(channel), channel);
            }
        }
    }
    catch (const std::exception& e)
    {
        qWarning() << "DeviceUSRP::restoreManualRxGains: exception:" << e.what();
    }
}

void DeviceUSRP::setSampleRate(DeviceUSRPParams *params, bool rx, int channel, double sampleRate)
{
    uhd::usrp::multi_usrp::sptr usrp = params->getDevice();

    auto set = [&]() {
        if (rx) {
            usrp->set_rx_rate(sampleRate, channel);
        } else {
            usrp->set_tx_rate(sampleRate, channel);
        }
    };

    // Both chains in use, master clock rate held by holdTwoChainClock (See twoChainRateLimit): keep it within the limit
    {
        QMutexLocker deviceLocker(&params->m_mutex);
        QString conflict;

        if (txRatesConflict(params, rx, channel, sampleRate, conflict)) {
            throw std::runtime_error(conflict.toStdString()); // what() is shown in the GUI as is
        }

        if (manualClockConflict(params, rx, channel, sampleRate, conflict)) {
            throw std::runtime_error(conflict.toStdString());
        }

        if (params->m_twoChainClock && bothChainsInUse(params, rx, channel))
        {
            QString error;

            if (!holdTwoChainClock(params, rx, channel, sampleRate, error)) {
                throw std::runtime_error(error.toStdString());
            }

            set();
            return;
        }
    }

    // Let UHD try first, as it may find a master clock rate that suits both this and other channels' rates
    set();

    double actualRate = rx ? usrp->get_rx_rate(channel) : usrp->get_tx_rate(channel);

    // No master clock rate suits this and the other channels' rates. With another stream running, keep the clock
    // and the rate UHD coerced this one to: a clock set for this rate alone would change the running stream's rate
    // (Measured on a B2xx: Rx at 7 MS/s running, Tx set to 9 MS/s: clock 56 -> 36 MHz, Rx 7 -> 7.2 MS/s).
    // Otherwise set the clock for this rate: the rates of stopped channels are set again when they start.
    // Single channel streams, so 1 channel for clock rate limit, as UHD uses
    if ((std::abs(actualRate - sampleRate) >= 1.0) && !otherStreamInUse(params, rx, channel)
        && setMasterClockRateForSampleRate(usrp, sampleRate, 1))
    {
        qDebug("DeviceUSRP::setSampleRate: %s channel %d: rate coerced to %f - setting master clock rate for %f",
            rx ? "Rx" : "Tx", channel, actualRate, sampleRate);

        try
        {
            set();
        }
        catch (...)
        {
            enableAutoMasterClockRate(usrp);
            throw;
        }

        enableAutoMasterClockRate(usrp);
    }
}

// When the master clock rate changes, UHD (B2xx) reprograms each channel's DSP for its previously set rate,
// which may be coerced to a different rate, but get_rx/tx_rate() still return the previous rate.
// So find the rate the DSP is actually using, which is the nearest rate achievable with the current clock rate.
double DeviceUSRP::getSampleRate(uhd::usrp::multi_usrp::sptr usrp, bool rx, int channel)
{
    if (rx) {
        return usrp->get_rx_rates(channel).clip(usrp->get_rx_rate(channel), true);
    } else {
        return usrp->get_tx_rates(channel).clip(usrp->get_tx_rate(channel), true);
    }
}
