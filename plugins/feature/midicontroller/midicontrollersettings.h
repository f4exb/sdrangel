///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 SDRangel contributors                                    //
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

#ifndef INCLUDE_FEATURE_MIDICONTROLLERSETTINGS_H_
#define INCLUDE_FEATURE_MIDICONTROLLERSETTINGS_H_

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

class Serializable;

// Mapping targets
enum MIDIControllerTarget { TargetDevice = 0, TargetChannel = 1, TargetCommand = 2 };
// Mapping modes
enum MIDIControllerMode { ModeToggle = 0, ModeStepUp = 1, ModeStepDown = 2, ModeRelative = 3, ModeAbsolute = 4 };
// Which edge of the control fires the mapping
enum MIDIControllerEvent { EventPress = 0, EventRelease = 1 };

struct MIDIControllerMapping
{
    int m_kind = 0;      // MIDI event kind: 0 none, 1 note, 2 cc, 3 poly key pressure, 4 program change, 5 channel pressure, 6 pitch bend
    int m_channel = 0;   // MIDI channel 1..16
    int m_number = 0;    // note / controller / key / program number; 0 for channel pressure and pitch bend
    int m_target = 0;    // MIDIControllerTarget: 0 device (m_deviceIndex), 1 channel (m_deviceIndex/m_channelIndex), 2 command
    int m_deviceIndex = -1;  // -1 = follow the current device selection (settings.m_deviceIndex); >= 0 = fixed device set
    int m_channelIndex = -1; // -1 = follow the current channel selection (settings.m_channelIndex); >= 0 = fixed channel in the mapping's device set
    QString m_setting;   // settings key for device/channel targets; command id for command target ("DeviceRunStop", "TargetNext", "TargetPrev")
    int m_mode = 0;      // MIDIControllerMode (ignored for commands)
    int m_event = 0;     // MIDIControllerEvent: press (0) or release (1), ignored for relative
    double m_step = 0.0; // step in the setting's own JSON units (ignored for toggle/commands)
    bool m_clamp = true; // keep the written value inside the setting's schema range
    double m_rangeMin = 0.0; // absolute mode: setting value at the control minimum
    double m_rangeMax = 1.0; // absolute mode: setting value at the control maximum
};

struct MIDIControllerSettings
{
    QString m_title;
    quint32 m_rgbColor;
    bool m_useReverseAPI;
    QString m_reverseAPIAddress;
    uint16_t m_reverseAPIPort;
    uint16_t m_reverseAPIFeatureSetIndex;
    uint16_t m_reverseAPIFeatureIndex;
    Serializable *m_rollupState;
    int m_workspaceIndex;
    QByteArray m_geometryBytes;

    QStringList m_midiPorts;
    int m_deviceIndex = 0;
    int m_channelIndex = 0;
    int m_relativeFormat = 0; // 0 = 1/127, 1 = two's complement
    QList<MIDIControllerMapping> m_mappings;

    MIDIControllerSettings();
    void resetToDefaults();
    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);
    void setRollupState(Serializable *rollupState) { m_rollupState = rollupState; }
    void applySettings(const QStringList& settingsKeys, const MIDIControllerSettings& settings);
    QString getDebugString(const QStringList& settingsKeys, bool force=false) const;
};

#endif // INCLUDE_FEATURE_MIDICONTROLLERSETTINGS_H_
