///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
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

#ifndef DEVICES_LIMESDR_DEVICELIMESDR_H_
#define DEVICES_LIMESDR_DEVICELIMESDR_H_

#include <QString>

#include "lime/LimeSuite.h"

#include "plugin/plugininterface.h"
#include "export.h"

class DEVICES_API DeviceLimeSDR
{
public:
    enum PathRxRFE
    {
        PATH_RFE_RX_NONE = 0,
        PATH_RFE_LNAH,
        PATH_RFE_LNAL,
        PATH_RFE_LNAW,
        PATH_RFE_LB1,
        PATH_RFE_LB2
    };

    enum PathTxRFE
    {
        PATH_RFE_TX_NONE = 0,
        PATH_RFE_TXRF1,
        PATH_RFE_TXRF2,
    };

    /** Enumeration of LimeSDR hardware devices */
    static void enumOriginDevices(const QString& hardwareId, PluginInterface::OriginDevices& originDevices);
    /** set NCO frequency with positive or negative frequency (deals with up/down convert). Enables or disables NCO */
    static bool setNCOFrequency(lms_device_t *device, bool dir_tx, std::size_t chan, bool enable, float frequency);
    /** set LNA gain Range: [1-30] (dB) **/
    static bool SetRFELNA_dB(lms_device_t *device, std::size_t chan, int value);
    /** set TIA gain Range: [1-3] **/
    static bool SetRFETIA_dB(lms_device_t *device, std::size_t chan, int value);
    /** set PGA gain Range: [0-32] (dB) **/
    static bool SetRBBPGA_dB(lms_device_t *device, std::size_t chan, float value);
    /** Set Rx antenna path **/
    static bool setRxAntennaPath(lms_device_t *device, std::size_t chan, int path);
    /** Set Tx antenna path **/
    static bool setTxAntennaPath(lms_device_t *device, std::size_t chan, int path);
    /** Set clock source and external clock frequency if required */
    static bool setClockSource(lms_device_t *device, bool extClock, uint32_t extClockFrequency);
    /** Whether a hardware decimation or interpolation of 1 is offered at this sample rate: only on the boards whose
     *  driver bypasses the decimation and interpolation filters for it, and only where the driver's own automatic
     *  choice bypasses them too, else the ADC and DAC would run at the stream rate without anti-alias filtering */
    static bool hardFactorOneAllowed(lms_device_t *device, int sampleRate);
    /** Temperatures: each LMS7002M chip (index channel / 2: two on the QPCIe) and the board sensor where the board
     *  has one (custom board parameter 1). NaN where there is no reading. */
    static void readTemperatures(lms_device_t *device, float chipTemperatures[2], float& boardTemperature);
    /** Whether the driver handles the board with its Mini class (LimeSDR Mini, Mini 2.0, LimeNET-Micro) */
    static bool isMiniClass(lms_device_t *device);
    /** Tooltip of the calibration light after a failure: the driver's message and what it means */
    static QString calibrationFailedToolTip(bool tx, const QString& error);

    static const unsigned int blockSize = (1<<15);

private:
    static bool findSerial(const char *lmsInfoStr, std::string& serial);
};

#endif /* DEVICES_LIMESDR_DEVICELIMESDR_H_ */
