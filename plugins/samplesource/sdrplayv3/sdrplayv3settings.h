///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2021 Jon Beniston, M7RCE <jon@beniston.com>                     //
// Copyright (C) 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#ifndef _SDRPLAYV3_SDRPLAYV3SETTINGS_H_
#define _SDRPLAYV3_SDRPLAYV3SETTINGS_H_

#include <stdint.h>
#include <QByteArray>
#include <QList>
#include <QString>
#include <QDebug>

struct SDRPlayV3Settings {
    typedef enum {
        FC_POS_INFRA = 0,
        FC_POS_SUPRA,
        FC_POS_CENTER
    } fcPos_t;

    QString m_title;
    uint64_t m_centerFrequency;
    int32_t  m_LOppmTenths;
    uint32_t m_ifFrequencyIndex;
    uint32_t m_bandwidthIndex;
    uint32_t m_devSampleRate;
    uint32_t m_log2Decim;
    fcPos_t m_fcPos;
    bool m_dcBlock;
    bool m_iqCorrection;
    int  m_lnaIndex;
    bool m_ifAGC;
    int  m_ifGain;
    bool m_amNotch;
    bool m_fmNotch;
    bool m_dabNotch;
    bool m_biasTee;
    int m_tuner;
    int m_antenna;
    bool m_extRef;
    bool m_transverterMode;
    bool m_iqOrder;
	qint64 m_transverterDeltaFrequency;
	float    m_replayOffset; //!< Replay offset in seconds
	float    m_replayLength; //!< Replay buffer size in seconds
	float    m_replayStep;   //!< Replay forward/back step size in seconds
	bool     m_replayLoop;    //!< Replay buffer repeatedly without recording new data
    bool     m_useReverseAPI;
    QString  m_reverseAPIAddress;
    uint16_t m_reverseAPIPort;
    uint16_t m_reverseAPIDeviceIndex;

    SDRPlayV3Settings();
    void resetToDefaults();

    // Correct values the device cannot use, and return the keys that were changed, so callers
    // can pass on exactly what was corrected.
    QList<QString> normalise();
    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);
    void applySettings(const QStringList& settingsKeys, const SDRPlayV3Settings& settings);
    QString getDebugString(const QStringList& settingsKeys, bool force=false) const;
};

#endif /* _SDRPLAYV3_SDRPLAYV3SETTINGS_H_ */
