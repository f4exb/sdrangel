///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2017-2019 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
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

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <limits>
#include <regex>

#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QPair>

#include "devicelimesdrparam.h"
#include "devicelimesdr.h"


void DeviceLimeSDR::enumOriginDevices(const QString& hardwareId, PluginInterface::OriginDevices& originDevices)
{
    lms_info_str_t* deviceList;
    int nbDevices;

    if ((nbDevices = LMS_GetDeviceList(0)) <= 0)
    {
        qDebug("DeviceLimeSDR::enumOriginDevices: Could not find any LimeSDR device");
        return; // do nothing
    }

    // The driver scans again and writes every device it finds, without a size limit (lms7_api.cpp LMS_GetDeviceList):
    // room for devices plugged in between the two calls
    int listSize = nbDevices + 8;
    deviceList = new lms_info_str_t[listSize];

    if ((nbDevices = LMS_GetDeviceList(deviceList)) < 0)
    {
        qDebug("DeviceLimeSDR::enumOriginDevices: Could not obtain LimeSDR devices information");
        delete[] deviceList;
        return; // do nothing
    }
    else
    {
        nbDevices = std::min(nbDevices, listSize);

        // Channel counts of each board from the last scan that could open it: a board in use by a device set cannot
        // be opened again, it kept no channel and its other direction was no longer offered after a rescan
        static QMap<QString, QPair<uint32_t, uint32_t>> channelCounts;
        static QMutex channelCountsMutex;
        QMutexLocker channelCountsLocker(&channelCountsMutex);

        for (int i = 0; i < nbDevices; i++)
        {
            std::string serial("N/D");
            findSerial((const char *) deviceList[i], serial);
            QString serialKey(serial.c_str());

            DeviceLimeSDRParams limeSDRParams;

            if (limeSDRParams.open(deviceList[i], false)) {
                channelCounts[serialKey] = qMakePair(limeSDRParams.m_nbRxChannels, limeSDRParams.m_nbTxChannels);
            } else if (channelCounts.contains(serialKey)) { // in use
                limeSDRParams.m_nbRxChannels = channelCounts[serialKey].first;
                limeSDRParams.m_nbTxChannels = channelCounts[serialKey].second;
            }

            limeSDRParams.close();

            QString displayedName(QString("LimeSDR[%1:$1] %2").arg(i).arg(serial.c_str()));

            originDevices.append(PluginInterface::OriginDevice(
                displayedName,
                hardwareId,
                QString(deviceList[i]),
                i,
                limeSDRParams.m_nbRxChannels,
                limeSDRParams.m_nbTxChannels
            ));
        }
    }

    delete[] deviceList;
}

bool DeviceLimeSDR::findSerial(const char *lmsInfoStr, std::string& serial)
{
    std::regex serial_reg("serial=([0-9,A-F]+)");
    std::string input(lmsInfoStr);
    std::smatch result;
    std::regex_search(input, result, serial_reg);

    if (result[1].str().length()>0)
    {
        serial = result[1].str();
        return true;
    }
    else
    {
        return false;
    }
}

bool DeviceLimeSDR::setNCOFrequency(lms_device_t *device, bool dir_tx, std::size_t chan, bool enable, float frequency)
{
    if (enable)
    {
        bool positive;
        float_type freqs[LMS_NCO_VAL_COUNT];
        float_type phos[LMS_NCO_VAL_COUNT];

        if (LMS_GetNCOFrequency(device, dir_tx, chan, freqs, phos) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setNCOFrequency: cannot get NCO frequencies and phases\n");
        }

        if (frequency < 0)
        {
            positive = false;
            frequency = -frequency;
        }
        else
        {
            positive = true;
        }

        freqs[0] = frequency;

        if (LMS_SetNCOFrequency(device, dir_tx, chan, freqs, 0.0f) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setNCOFrequency: cannot set frequency to %f\n", frequency);
            return false;
        }

        if (LMS_SetNCOIndex(device, dir_tx, chan, 0, dir_tx^positive) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setNCOFrequency: cannot set conversion direction %sfreq\n", positive ? "+" : "-");
            return false;
        }

        if (dir_tx)
        {
            if (LMS_WriteParam(device,LMS7param(CMIX_BYP_TXTSP),0) < 0) {
                fprintf(stderr, "DeviceLimeSDR::setNCOFrequency: cannot enable Tx NCO\n");
                return false;
            }
        }
        else
        {
            if (LMS_WriteParam(device,LMS7param(CMIX_BYP_RXTSP),0) < 0) {
                fprintf(stderr, "DeviceLimeSDR::setNCOFrequency: cannot enable Rx NCO\n");
                return false;
            }
        }

        return true;
    }
    else
    {
        if (dir_tx)
        {
            if (LMS_WriteParam(device,LMS7param(CMIX_BYP_TXTSP),1) < 0) {
                fprintf(stderr, "DeviceLimeSDR::setNCOFrequency: cannot disable Tx NCO\n");
                return false;
            }
        }
        else
        {
            if (LMS_WriteParam(device,LMS7param(CMIX_BYP_RXTSP),1) < 0) {
                fprintf(stderr, "DeviceLimeSDR::setNCOFrequency: cannot disable Rx NCO\n");
                return false;
            }
        }

        return true;
    }
}

bool DeviceLimeSDR::SetRFELNA_dB(lms_device_t *device, std::size_t chan, int value)
{
    if (LMS_WriteParam(device, LMS7param(MAC), chan+1) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRFELNA_dB: cannot set channel to #%zu\n", chan);
        return false;
    }

    if (value > 30) {
        value = 30;
    }

    int val = value - 30;

    int g_lna_rfe = 0;
    if (val >= 0) g_lna_rfe = 15;
    else if (val >= -1) g_lna_rfe = 14;
    else if (val >= -2) g_lna_rfe = 13;
    else if (val >= -3) g_lna_rfe = 12;
    else if (val >= -4) g_lna_rfe = 11;
    else if (val >= -5) g_lna_rfe = 10;
    else if (val >= -6) g_lna_rfe = 9;
    else if (val >= -9) g_lna_rfe = 8;
    else if (val >= -12) g_lna_rfe = 7;
    else if (val >= -15) g_lna_rfe = 6;
    else if (val >= -18) g_lna_rfe = 5;
    else if (val >= -21) g_lna_rfe = 4;
    else if (val >= -24) g_lna_rfe = 3;
    else if (val >= -27) g_lna_rfe = 2;
    else g_lna_rfe = 1;

    if (LMS_WriteParam(device, LMS7param(G_LNA_RFE), g_lna_rfe) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRFELNA_dB: cannot set LNA gain to %d (%d)\n", value, g_lna_rfe);
        return false;
    }

    return true;
}

bool DeviceLimeSDR::SetRFETIA_dB(lms_device_t *device, std::size_t chan, int value)
{
    if (LMS_WriteParam(device, LMS7param(MAC), chan+1) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRFETIA_dB: cannot set channel to #%zu\n", chan);
        return false;
    }

    if (value > 3) {
        value = 3;
    } else if (value < 1) {
        value = 1;
    }

    int g_tia_rfe = value;

    if (LMS_WriteParam(device, LMS7param(G_TIA_RFE), g_tia_rfe) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRFELNA_dB: cannot set TIA gain to %d (%d)\n", value, g_tia_rfe);
        return false;
    }

    return true;
}

bool DeviceLimeSDR::SetRBBPGA_dB(lms_device_t *device, std::size_t chan, float value)
{
    if (LMS_WriteParam(device, LMS7param(MAC), chan+1) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRBBPGA_dB: cannot set channel to #%zu\n", chan);
        return false;
    }

    int g_pga_rbb = (int)(value + 12.5);
    if (g_pga_rbb > 0x1f) g_pga_rbb = 0x1f;
    if (g_pga_rbb < 0) g_pga_rbb = 0;

    if (LMS_WriteParam(device, LMS7param(G_PGA_RBB), g_pga_rbb) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRBBPGA_dB: cannot set G_PGA_RBB to %d\n", g_pga_rbb);
        return false;
    }

    int rcc_ctl_pga_rbb = (430.0*pow(0.65, (g_pga_rbb/10.0))-110.35)/20.4516 + 16;

    int c_ctl_pga_rbb = 0;
    if (g_pga_rbb < 8) { c_ctl_pga_rbb = 3; }
    if (8 <= g_pga_rbb && g_pga_rbb < 13) { c_ctl_pga_rbb = 2; }
    if (13 <= g_pga_rbb && g_pga_rbb < 21) { c_ctl_pga_rbb = 1; }
    if (21 <= g_pga_rbb) { c_ctl_pga_rbb = 0; }

    if (LMS_WriteParam(device, LMS7param(RCC_CTL_PGA_RBB), rcc_ctl_pga_rbb) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRBBPGA_dB: cannot set RCC_CTL_PGA_RBB to %d\n", rcc_ctl_pga_rbb);
        return false;
    }

    if (LMS_WriteParam(device, LMS7param(C_CTL_PGA_RBB), c_ctl_pga_rbb) < 0)
    {
        fprintf(stderr, "DeviceLimeSDR::SetRBBPGA_dB: cannot set C_CTL_PGA_RBB to %d\n", c_ctl_pga_rbb);
        return false;
    }

    return true;
}

bool DeviceLimeSDR::setRxAntennaPath(lms_device_t *device, std::size_t chan, int path)
{
//    if (LMS_WriteParam(device, LMS7param(MAC), chan+1) < 0)
//    {
//        fprintf(stderr, "DeviceLimeSDR::setAntennaPath: cannot set channel to #%lu\n", chan);
//        return false;
//    }
//
//    int sel_path_rfe = 0;
//    switch ((PathRFE) path)
//    {
//    case PATH_RFE_NONE: sel_path_rfe = 0; break;
//    case PATH_RFE_LNAH: sel_path_rfe = 1; break;
//    case PATH_RFE_LNAL: sel_path_rfe = 2; break;
//    case PATH_RFE_LNAW: sel_path_rfe = 3; break;
//    case PATH_RFE_LB1: sel_path_rfe = 3; break;
//    case PATH_RFE_LB2: sel_path_rfe = 2; break;
//    }
//
//    int pd_lna_rfe = 1;
//    switch ((PathRFE) path)
//    {
//    case PATH_RFE_LNAH:
//    case PATH_RFE_LNAL:
//    case PATH_RFE_LNAW: pd_lna_rfe = 0; break;
//    default: break;
//    }
//
//    int pd_rloopb_1_rfe = (path == (int) PATH_RFE_LB1) ? 0 : 1;
//    int pd_rloopb_2_rfe = (path == (int) PATH_RFE_LB2) ? 0 : 1;
//    int en_inshsw_l_rfe = (path == (int) PATH_RFE_LNAL ) ? 0 : 1;
//    int en_inshsw_w_rfe = (path == (int) PATH_RFE_LNAW) ? 0 : 1;
//    int en_inshsw_lb1_rfe = (path == (int) PATH_RFE_LB1) ? 0 : 1;
//    int en_inshsw_lb2_rfe = (path == (int) PATH_RFE_LB2) ? 0 : 1;
//
//    int ret = 0;
//
//    ret += LMS_WriteParam(device, LMS7param(PD_LNA_RFE), pd_lna_rfe);
//    ret += LMS_WriteParam(device, LMS7param(PD_RLOOPB_1_RFE), pd_rloopb_1_rfe);
//    ret += LMS_WriteParam(device, LMS7param(PD_RLOOPB_2_RFE), pd_rloopb_2_rfe);
//    ret += LMS_WriteParam(device, LMS7param(EN_INSHSW_LB1_RFE), en_inshsw_lb1_rfe);
//    ret += LMS_WriteParam(device, LMS7param(EN_INSHSW_LB2_RFE), en_inshsw_lb2_rfe);
//    ret += LMS_WriteParam(device, LMS7param(EN_INSHSW_L_RFE), en_inshsw_l_rfe);
//    ret += LMS_WriteParam(device, LMS7param(EN_INSHSW_W_RFE), en_inshsw_w_rfe);
//    ret += LMS_WriteParam(device, LMS7param(SEL_PATH_RFE), sel_path_rfe);
//
//    if (ret < 0)
//    {
//        fprintf(stderr, "DeviceLimeSDR::setAntennaPath: cannot set channel #%lu to %d\n", chan, path);
//        return false;
//    }
//
//    //enable/disable the loopback path
//    const bool loopback = (path == (int) PATH_RFE_LB1) or (path == (int) PATH_RFE_LB2);
//
//    if (LMS_WriteParam(device, LMS7param(EN_LOOPB_TXPAD_TRF), loopback ? 1 : 0) < 0)
//    {
//        fprintf(stderr, "DeviceLimeSDR::setAntennaPath: cannot %sset loopback on channel #%lu\n", loopback ? "" : "re", chan);
//        return false;
//    }
//
//    //update external band-selection to match
//    //this->UpdateExternalBandSelect();
//
//    return true;

    switch ((PathRxRFE) path)
    {
    case PATH_RFE_LNAH:
        if (LMS_SetAntenna(device, LMS_CH_RX, chan, 1) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setRxAntennaPath: cannot set to LNAH\n");
            return false;
        }
        break;
    case PATH_RFE_LNAL:
        if (LMS_SetAntenna(device, LMS_CH_RX, chan, 2) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setRxAntennaPath: cannot set to LNAL\n");
            return false;
        }
        break;
    case PATH_RFE_LNAW:
        if (LMS_SetAntenna(device, LMS_CH_RX, chan, 3) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setRxAntennaPath: cannot set to LNAW\n");
            return false;
        }
        break;
    case PATH_RFE_LB1:
        if (LMS_SetAntenna(device, LMS_CH_TX, chan, 1) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setRxAntennaPath: cannot set to Loopback TX1\n");
            return false;
        }
        break;
    case PATH_RFE_LB2:
        if (LMS_SetAntenna(device, LMS_CH_TX, chan, 2) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setRxAntennaPath: cannot set to Loopback TX2\n");
            return false;
        }
        break;
    case PATH_RFE_RX_NONE:
    default:
        if (LMS_SetAntenna(device, LMS_CH_RX, chan, 0) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setRxAntennaPath: cannot set to none\n");
            return false;
        }
    }

    return true;
}

bool DeviceLimeSDR::setTxAntennaPath(lms_device_t *device, std::size_t chan, int path)
{
    switch ((PathTxRFE) path)
    {
    case PATH_RFE_TXRF1:
        if (LMS_SetAntenna(device, LMS_CH_TX, chan, 1) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setTxAntennaPath: cannot set to TXRF1\n");
            return false;
        }
        break;
    case PATH_RFE_TXRF2:
        if (LMS_SetAntenna(device, LMS_CH_TX, chan, 2) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setTxAntennaPath: cannot set to TXRF2\n");
            return false;
        }
        break;
    case PATH_RFE_TX_NONE:
    default:
        if (LMS_SetAntenna(device, LMS_CH_TX, chan, 0) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setTxAntennaPath: cannot set to none\n");
            return false;
        }
    }

    return true;
}

bool DeviceLimeSDR::setClockSource(lms_device_t *device, bool extClock, uint32_t extClockFrequency)
{
    if (extClock)
    {
        if (LMS_SetClockFreq(device, LMS_CLOCK_EXTREF, (float) extClockFrequency) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setClockSource: cannot set to external\n");
            return false;
        }
    }
    else
    {
        // Back to the internal reference the driver's way: its VCTCXO DAC value is written to the DAC again
        // (lms7_device.cpp SetClockFreq, LMS_CLOCK_EXTREF with 0), nothing is stored on the board. The VCTCXO
        // write call would also store the value in the board's EEPROM or flash at every apply.
        // On the Mini class the reference is switched in hardware only (LimeSDR_mini.cpp SetClockFreq).
        if (isMiniClass(device)) {
            return true;
        }

        if (LMS_SetClockFreq(device, LMS_CLOCK_EXTREF, 0.0) < 0)
        {
            fprintf(stderr, "DeviceLimeSDR::setClockSource: cannot set to internal\n");
            return false;
        }
    }

    return true;
}

void DeviceLimeSDR::readTemperatures(lms_device_t *device, float chipTemperatures[2], float& boardTemperature)
{
    chipTemperatures[0] = std::numeric_limits<float>::quiet_NaN();
    chipTemperatures[1] = std::numeric_limits<float>::quiet_NaN();
    boardTemperature = std::numeric_limits<float>::quiet_NaN();
    const lms_dev_info_t *info = device ? LMS_GetDeviceInfo(device) : nullptr;

    if (!info) {
        return;
    }

    // One LMS7002M per two channels: the driver indexes its chip list with at(), a chip it does not have throws
    // (lms7_device.cpp GetChipTemperature). It gives 0 when the chip's internal ADC cannot be calibrated for the
    // reading (LMS7002M.cpp GetTemperature): that is no reading.
    int nbRxChannels = LMS_GetNumChannels(device, LMS_CH_RX);
    unsigned int nbChips = nbRxChannels > 2 ? 2 : 1;

    for (unsigned int chipIndex = 0; chipIndex < nbChips; chipIndex++)
    {
        float_type temperature;

        if ((LMS_GetChipTemperature(device, chipIndex, &temperature) == 0) && (temperature != 0.0)) {
            chipTemperatures[chipIndex] = temperature;
        }
    }

    // Board sensor (custom board parameter 1) on the boards the driver lists it for, all but the Mini v1, which
    // answers the read without a sensor (pnlBoardControls.cpp getBoardParams)
    QString name(info->deviceName);
    bool hasBoardSensor = (name == "LimeSDR-USB") || (name == "LimeSDR-USB SP") || (name == "LimeSDR-PCIe")
        || (name == "LimeSDR-QPCIe") || (name == "LimeSDR-Mini_v2") || (name == "LimeSDR-Core")
        || (name == "LimeNET-Micro") || (name == "LMS7002M Ultimate EVB");

    if (hasBoardSensor)
    {
        float_type temperature;
        lms_name_t units = "";

        if ((LMS_ReadCustomBoardParam(device, 1, &temperature, units) == 0) && (std::strchr(units, 'C') != nullptr)) {
            boardTemperature = temperature;
        }
    }
}

bool DeviceLimeSDR::isMiniClass(lms_device_t *device)
{
    // The boards the driver handles with its Mini class (lms7_device.cpp CreateDevice, LimeNET_micro.h)
    const lms_dev_info_t *info = device ? LMS_GetDeviceInfo(device) : nullptr;

    if (!info) {
        return false;
    }

    QString name(info->deviceName);
    return (name == "LimeSDR-Mini") || (name == "LimeSDR-Mini_v2") || (name == "LimeNET-Micro");
}

bool DeviceLimeSDR::hardFactorOneAllowed(lms_device_t *device, int sampleRate)
{
    // The per direction rate setting (LMS_SetSampleRateDir) bypasses the filters for a factor of 1 only on the
    // boards of the driver's Mini class (LimeSDR_mini.cpp SetRate). On the others it gives a factor of 2
    // (lms7_device.cpp SetRate). The Mini class's automatic choice bypasses them above 20 MS/s
    // (oversampling cgenMax / (16 * rate) below 2).
    return isMiniClass(device) && (sampleRate > 20000000);
}

QString DeviceLimeSDR::calibrationFailedToolTip(bool tx, const QString& error)
{
    QString toolTip = QString("Calibration failed: %1").arg(error);

    // The calibrations use the chip's internal loopback only (not the antenna ports): with too little signal
    // back the calibration firmware stops instead of computing an unreliable correction (MCU error 5)
    if (error.contains("MCU error 5")) {
        toolTip += QString("\nThe %1 still works, without DC offset and IQ imbalance correction"
            "\n(%2 may be stronger)."
            "\nThe internal loopback signal was too weak at this setting:"
            "\nanother frequency or more gain may pass.")
            .arg(tx ? "Tx" : "Rx")
            .arg(tx ? "carrier leak and image" : "DC spike and image");
    }
    // On the LimeSDR-USB the Rx calibration fails with the Rx and Tx LO on the same frequency (measured with the
    // driver alone: LMS_SetClockFreq or LMS_SetLOFrequency, then the Rx calibration; the Mini calibrates in the same case)
    else if (!tx && error.contains("MCU error 3"))
    {
        toolTip += QString("\nThe Rx still works, without DC offset and IQ imbalance correction"
            "\n(DC spike and image may be stronger)."
            "\nThe calibration fails for example with the Rx and the Tx on the same"
            "\nfrequency: another Tx frequency may pass.");
    }

    return toolTip;
}
