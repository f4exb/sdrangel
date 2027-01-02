///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2017, 2019-2020 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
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

#include "deviceplutosdrparams.h"

#include "deviceplutosdr.h"

DevicePlutoSDRParams::DevicePlutoSDRParams() :
    m_box(nullptr)
{
}

DevicePlutoSDRParams::~DevicePlutoSDRParams()
{
    close(); // release the device (and its libiio context) if it was opened
}

bool DevicePlutoSDRParams::open(const std::string& serial)
{
    close(); // release a device opened by a previous call, if any

    m_box = DevicePlutoSDR::instance().getDeviceFromSerial(serial);

    // A box with no libiio context is returned for an unreachable device: it is not usable
    if (m_box && !m_box->isValid())
    {
        delete m_box;
        m_box = nullptr;
    }

    return m_box != nullptr;
}

bool DevicePlutoSDRParams::openURI(const std::string& uri)
{
    close(); // release a device opened by a previous call, if any

    m_box = DevicePlutoSDR::instance().getDeviceFromURI(uri);

    if (m_box && !m_box->isValid())
    {
        delete m_box;
        m_box = nullptr;
    }

    return m_box != nullptr;
}

void DevicePlutoSDRParams::close()
{
    delete m_box;
    m_box = nullptr;
}
