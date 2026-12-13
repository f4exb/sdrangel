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

#include "deviceusrpshared.h"

MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgReportBuddyChange, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgReportClockSourceChange, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgReportDeviceSettings, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgReportSampleRateStatus, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgReportDeviceOpened, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgReadDeviceSampleRate, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgReportDeviceInfo, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgResizeSampleFifo, Message)
MESSAGE_CLASS_DEFINITION(DeviceUSRPShared::MsgStreamFailed, Message)

const unsigned int DeviceUSRPShared::m_sampleFifoMinRate = 48000;
