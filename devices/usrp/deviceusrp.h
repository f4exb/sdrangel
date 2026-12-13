///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2020 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2020 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#ifndef DEVICES_USRP_DEVICEUSRP_H_
#define DEVICES_USRP_DEVICEUSRP_H_

#include <QString>

#include <cstdint>
#include <numeric>

#include <uhd/usrp/multi_usrp.hpp>

#include "plugin/plugininterface.h"
#include "export.h"

struct DeviceUSRPParams;

class DEVICES_API DeviceUSRP
{
public:

    /** Enumeration of USRP hardware devices */
    static void enumOriginDevices(const QString& hardwareId, PluginInterface::OriginDevices& originDevices);

    /** Wait for ref clock and LO to lock */
    static void waitForLock(uhd::usrp::multi_usrp::sptr usrp, const QString& clockSource, int channel, bool rx);

    /** Determine whether two Rx or two Tx channels share the same LO (and sample rate) */
    static bool channelsShareLO(uhd::usrp::multi_usrp::sptr usrp, bool rx, int channelA, int channelB);

    /** Get board temperature in degrees C. Returns false if the device doesn't have a temperature sensor */
    static bool getTemperature(uhd::usrp::multi_usrp::sptr usrp, bool rx, int channel, double& temperature);

    /** Get number of samples to read per recv() call, which is a power of two, as required by decimators */
    static size_t getRecvBufferSamples(size_t maxNumSamps, int sampleRate);

    /** Set priority of calling thread, so it can stream samples without overflowing / underflowing */
    static void setStreamingThreadPriority();

    /**
     * Call before setting all channels to the same sample rate, on devices where UHD chooses the master clock rate automatically (B2xx).
     * Sets a master clock rate suitable for the new sample rate and disables automatic selection.
     * Returns true if automatic selection should be re-enabled with enableAutoMasterClockRate() once the sample rates have been set.
     */
    static bool setMasterClockRateForSampleRate(uhd::usrp::multi_usrp::sptr usrp, double sampleRate, size_t nbChannels);
    static void enableAutoMasterClockRate(const uhd::usrp::multi_usrp::sptr& usrp);
    /** Record a stream error: no more polling, and when the error says the device is gone, no more device calls */
    static void streamFailed(DeviceUSRPParams *params, const char *error);

    /**
     * Call after disabling AGC on an Rx channel. On AD936x devices (B2xx, E3xx), UHD reloads the manual gain
     * configuration when the last channel leaves AGC, which sets the gain of every channel to the same value,
     * while it keeps reporting the gains set before. This sets the reported gain again on every channel not in AGC.
     */
    static void restoreManualRxGains(uhd::usrp::multi_usrp::sptr usrp);

    /**
     * Highest sample rate when both Rx or both Tx chains of an AD936x device (B2xx) are in use: half the highest
     * master clock rate (See prepareStream). 0 for devices where UHD doesn't choose the master clock rate automatically.
     */
    static double twoChainRateLimit(uhd::usrp::multi_usrp::sptr usrp);

    /**
     * Call before creating the stream of a single channel, with the device mutex held. When the stream will put both
     * Rx or both Tx chains in use, checks that this and the other streams' sample rates are within the two chain limit
     * and holds a master clock rate within it. Both Tx streams need the same sample rate (See txRatesConflict).
     * Returns false with the reason in error when the stream can't be created.
     */
    static bool prepareStream(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error);

    /**
     * Create an Rx stream, with the analog filters of the Tx streams in use set wide while it is created, then restored.
     * On AD936x devices (B2xx), creating a stream re-runs the Tx LO leakage calibration, which done with a narrow Tx
     * filter leaves a strong LO leak (see USRPOutput::acquireChannel). Call with the device mutex held.
     */
    static uhd::rx_streamer::sptr getRxStreamWithWideTxFilter(DeviceUSRPParams *params, const uhd::stream_args_t& args);

    /**
     * Set the Tx frequency of a channel. On AD936x devices (B2xx), UHD re-runs the Tx LO leakage calibration when the
     * LO moves more than 100 MHz from where it last ran: then the Tx filter is opened while tuning and set back.
     * rfFrequency is the LO frequency the request gives. Call with the device mutex held.
     */
    static void setTxFrequency(DeviceUSRPParams *params, int channel, const uhd::tune_request_t& request, double rfFrequency);

    /** Call after the Tx LO leakage calibration ran with the Tx filter open (a stream was created), with the device mutex held */
    static void txCalibrated(DeviceUSRPParams *params, int channel);

    /** Call when the stream of a single channel has been created or destroyed, with the device mutex held */
    static void streamCreated(DeviceUSRPParams *params, bool rx, int channel);
    static void streamDestroyed(DeviceUSRPParams *params, bool rx, int channel);
    /** Call when a stream couldn't be created after prepareStream() succeeded, with the device mutex held */
    static void streamNotCreated(DeviceUSRPParams *params);

    /**
     * Set the analog filter bandwidth of a single channel. On AD936x devices (B2xx), one filter serves both chains: with
     * a stream of the other channel in use, the filter is set to the wider of the two requests. Call with the device mutex held.
     */
    static void setBandwidth(DeviceUSRPParams *params, bool rx, int channel, double bandwidth);

    /** Whether a Tx channel's sample rate can't change, as the Tx streams of both channels run (See txRatesConflict) */
    static bool txRateFixed(DeviceUSRPParams *params, int channel);

    /** Whether a stream of another channel or direction than the given one exists. Call with the device mutex held */
    static bool otherStreamInUse(const DeviceUSRPParams *params, bool rx, int channel);

    /**
     * Read the pending async messages of a Tx stream (without waiting), adding the underflows and dropped packets of
     * the given channel to underflows and droppedPackets. On B2xx the messages of all Tx streams are in one queue:
     * those for other channels are kept for their streams.
     */
    static void readTxAsyncMessages(DeviceUSRPParams *params, uhd::tx_streamer::sptr stream, int channel,
        quint32& underflows, quint32& droppedPackets);

    /**
     * Set sample rate of a single channel. If it can't be achieved with a master clock rate UHD chooses automatically
     * to also suit other channels' rates (E.g. a buddy's): with another stream in use, the rate is left as UHD coerced
     * it, so a running stream's rate never changes; otherwise the master clock rate is set for the requested rate,
     * and other (stopped) channels' rates are coerced. Either way the actual rates need to be read back. With both chains in use, the master clock rate
     * is kept within the two chain limit, and a rate above it throws, leaving the rate unchanged. So does a Tx rate other
     * than that of the other Tx channel's stream in use.
     */
    static void setSampleRate(DeviceUSRPParams *params, bool rx, int channel, double sampleRate);

    /** Get actual sample rate of a channel, which may have been changed by the master clock rate being changed for another channel */
    static double getSampleRate(uhd::usrp::multi_usrp::sptr usrp, bool rx, int channel);

    /**
     * lcm = LCM of a and b (both at least 1) if it is at most limit, without overflowing 64 bits: a / gcd(a, b)
     * is compared with limit / b before multiplying. Returns false, leaving lcm unchanged, if it is above limit.
     */
    static bool lcmWithin(std::uint64_t a, std::uint64_t b, std::uint64_t limit, std::uint64_t& lcm)
    {
        if ((a == 0) || (b == 0)) {
            return false;
        }

        const std::uint64_t aOverGcd = a / std::gcd(a, b);

        if (aOverGcd > limit / b) {
            return false;
        }

        lcm = aOverGcd * b;
        return true;
    }

private:
    static bool bothChainsInUse(const DeviceUSRPParams *params, bool rx, int channel);
    static bool holdTwoChainClock(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error);
    static double clockRateFor(double sampleRate, double minClockRate, double maxClockRate);
    static void restoreTxBandwidth(DeviceUSRPParams *params, int channel, double previous);
    static void releaseTwoChainClock(DeviceUSRPParams *params);
    static void copyTxCalToSharedLO(DeviceUSRPParams *params, int channel);
    static bool txRatesConflict(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error);
    static bool manualClockConflict(DeviceUSRPParams *params, bool rx, int channel, double sampleRate, QString& error);

public:
    /** Timeout for recv() and send(), in seconds */
    static constexpr double m_streamTimeout = 0.5;
};

#endif /* DEVICES_USRP_DEVICEUSRP_H_ */
