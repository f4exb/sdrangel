
///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2021 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#ifndef PLUGINS_CHANNELRX_DEMODMESHTASTIC_MESHTASTICDEMODSETTINGS_H_
#define PLUGINS_CHANNELRX_DEMODMESHTASTIC_MESHTASTICDEMODSETTINGS_H_

#include <QByteArray>
#include <QString>

#include <stdint.h>

#include "dsp/fftwindow.h"

class Serializable;

struct MeshtasticDemodSettings
{
    enum CodingScheme
    {
        CodingLoRa,  //!< Standard LoRa
    };

    enum ParityStatus
    {
        ParityUndefined,
        ParityError,
        ParityCorrected,
        ParityOK
    };

    int m_inputFrequencyOffset;
    int m_bandwidthIndex;
    int m_spreadFactor;
    int m_deBits;            //!< Low data rate optimize (DE) bits
    static const CodingScheme m_codingScheme;
    bool m_decodeActive;
    int m_eomSquelchTenths;        //!< Squelch factor to trigger end of message (/10)
    unsigned int m_nbSymbolsMax;   //!< Maximum number of symbols in a payload
    static const bool m_autoNbSymbolsMax;       //!< Set maximum number of symbols in a payload automatically using last message value
    unsigned int m_preambleChirps; //!< Number of expected preamble chirps
    int m_nbParityBits;            //!< Hamming parity bits (LoRa)
    int m_packetLength;            //!< Payload packet length in bytes or characters (LoRa)
    static const bool m_hasCRC;                 //!< Payload has CRC (LoRa)
    static const bool m_hasHeader;              //!< Header present before actual payload (LoRa)
    bool m_sendViaUDP;             //!< Send decoded message via UDP
    bool m_sendJsonViaUDP;         //!< Send decoded message as JSON via UDP
    bool m_invertRamps;            //!< Invert chirp ramps vs standard LoRa (up/down/up is standard)
    QString m_udpAddress;          //!< UDP address where to send message
    uint16_t m_udpPort;            //!< UDP port where to send message
    QString m_meshtasticKeySpecList; //!< Optional per-channel Meshtastic decode key list
    bool m_meshtasticAutoSampleRate; //!< Auto-tune source sample rate/decimation for selected Meshtastic profile
    QString m_meshtasticRegionCode;  //!< UI-selected Meshtastic region code (US, EU_868, ...)
    QString m_meshtasticPresetName;  //!< UI-selected Meshtastic preset (LONG_FAST, ...)
    int m_meshtasticChannelIndex;    //!< UI-selected Meshtastic channel index (zero-based)
    uint32_t m_rgbColor;
    QString m_title;
    int m_streamIndex;
    bool m_useReverseAPI;
    QString m_reverseAPIAddress;
    uint16_t m_reverseAPIPort;
    uint16_t m_reverseAPIDeviceIndex;
    uint16_t m_reverseAPIChannelIndex;
    int m_workspaceIndex;
    QByteArray m_geometryBytes;
    bool m_hidden;

    Serializable *m_channelMarker;
    Serializable *m_spectrumGUI;
    Serializable *m_rollupState;

    static const int bandwidths[];
    static const int nbBandwidths;
    static const int oversampling;

    MeshtasticDemodSettings();
    void resetToDefaults();
    //! Clamp values the Web API and saved presets may set out of range
    void validate();
    void setChannelMarker(Serializable *channelMarker) { m_channelMarker = channelMarker; }
    void setRollupState(Serializable *rollupState) { m_rollupState = rollupState; }
    void setSpectrumGUI(Serializable *spectrumGUI) { m_spectrumGUI = spectrumGUI; }
    unsigned int getNbSFDFourths() const; //!< Get the number of SFD period fourths (depends on coding scheme)
    bool hasSyncWord() const;             //!< Only LoRa has a syncword (for the moment)
    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);
    void applySettings(const QStringList& settingsKeys, const MeshtasticDemodSettings& settings);
    QString getDebugString(const QStringList& settingsKeys, bool force=false) const;
};



#endif /* PLUGINS_CHANNELRX_DEMODMESHTASTIC_MESHTASTICDEMODSETTINGS_H_ */
