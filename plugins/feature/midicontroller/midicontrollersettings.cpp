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

#include <QColor>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <sstream>

#include "util/simpleserializer.h"
#include "settings/serializable.h"

#include "midicontrollersettings.h"

MIDIControllerSettings::MIDIControllerSettings() :
    m_rollupState(nullptr)
{
    resetToDefaults();
}

void MIDIControllerSettings::resetToDefaults()
{
    m_title = "MIDI Controller";
    m_rgbColor = QColor(255, 158, 30).rgb();
    m_useReverseAPI = false;
    m_reverseAPIAddress = "127.0.0.1";
    m_reverseAPIPort = 8888;
    m_reverseAPIFeatureSetIndex = 0;
    m_reverseAPIFeatureIndex = 0;
    m_workspaceIndex = 0;
    m_midiPorts.clear();
    m_deviceIndex = 0;
    m_channelIndex = 0;
    m_relativeFormat = 0;
    m_mappings.clear();
}

QByteArray MIDIControllerSettings::serialize() const
{
    SimpleSerializer s(1);

    s.writeString(1, m_title);
    s.writeU32(2, m_rgbColor);

    if (m_rollupState) {
        s.writeBlob(3, m_rollupState->serialize());
    }

    s.writeS32(4, m_workspaceIndex);
    s.writeBlob(5, m_geometryBytes);

    s.writeString(6, m_midiPorts.value(0)); // legacy single port for older readers
    s.writeList(44, m_midiPorts);
    s.writeS32(7, m_deviceIndex);
    s.writeS32(8, m_channelIndex);
    s.writeS32(9, m_relativeFormat);

    s.writeBool(38, m_useReverseAPI);
    s.writeString(39, m_reverseAPIAddress);
    s.writeU32(40, m_reverseAPIPort);
    s.writeU32(41, m_reverseAPIFeatureSetIndex);
    s.writeU32(42, m_reverseAPIFeatureIndex);

    QJsonArray mappingsArray;

    for (const MIDIControllerMapping& mapping : m_mappings)
    {
        QJsonObject obj;
        obj.insert("kind", mapping.m_kind);
        obj.insert("channel", mapping.m_channel);
        obj.insert("number", mapping.m_number);
        obj.insert("target", mapping.m_target);
        obj.insert("deviceIndex", mapping.m_deviceIndex);
        obj.insert("channelIndex", mapping.m_channelIndex);
        obj.insert("setting", mapping.m_setting);
        obj.insert("mode", mapping.m_mode);
        obj.insert("event", mapping.m_event);
        obj.insert("step", mapping.m_step);
        obj.insert("clamp", mapping.m_clamp);
        obj.insert("rangeMin", mapping.m_rangeMin);
        obj.insert("rangeMax", mapping.m_rangeMax);
        mappingsArray.append(obj);
    }

    const QByteArray mappingsBlob = QJsonDocument(mappingsArray).toJson(QJsonDocument::Compact);
    s.writeBlob(43, mappingsBlob);

    return s.final();
}

bool MIDIControllerSettings::deserialize(const QByteArray& data)
{
    SimpleDeserializer d(data);

    if (!d.isValid())
    {
        resetToDefaults();
        return false;
    }

    if (d.getVersion() == 1)
    {
        QByteArray bytetmp;
        uint32_t utmp;

        d.readString(1, &m_title, "MIDI Controller");
        d.readU32(2, &m_rgbColor, QColor(255, 158, 30).rgb());

        if (m_rollupState)
        {
            d.readBlob(3, &bytetmp);
            m_rollupState->deserialize(bytetmp);
        }

        d.readS32(4, &m_workspaceIndex, 0);
        d.readBlob(5, &m_geometryBytes);

        QString legacyPort;
        d.readString(6, &legacyPort, "");
        m_midiPorts.clear();
        d.readList(44, &m_midiPorts);
        if (m_midiPorts.isEmpty() && !legacyPort.isEmpty()) {
            m_midiPorts.append(legacyPort); // migrate a settings blob from the single-port layout
        }
        d.readS32(7, &m_deviceIndex, 0);
        d.readS32(8, &m_channelIndex, 0);
        d.readS32(9, &m_relativeFormat, 0);

        d.readBool(38, &m_useReverseAPI, false);
        d.readString(39, &m_reverseAPIAddress, "127.0.0.1");
        d.readU32(40, &utmp, 0);

        if ((utmp > 1023) && (utmp < 65535)) {
            m_reverseAPIPort = utmp;
        } else {
            m_reverseAPIPort = 8888;
        }

        d.readU32(41, &utmp, 0);
        m_reverseAPIFeatureSetIndex = utmp > 99 ? 99 : utmp;
        d.readU32(42, &utmp, 0);
        m_reverseAPIFeatureIndex = utmp > 99 ? 99 : utmp;

        m_mappings.clear();
        bytetmp.clear();
        d.readBlob(43, &bytetmp);

        if (!bytetmp.isEmpty())
        {
            const QJsonDocument doc = QJsonDocument::fromJson(bytetmp);

            if (doc.isArray())
            {
                const QJsonArray mappingsArray = doc.array();

                for (const QJsonValue& value : mappingsArray)
                {
                    const QJsonObject obj = value.toObject();
                    MIDIControllerMapping mapping;
                    mapping.m_kind = obj.value("kind").toInt(0);
                    mapping.m_channel = obj.value("channel").toInt(0);
                    mapping.m_number = obj.value("number").toInt(0);
                    mapping.m_target = obj.value("target").toInt(0);
                    mapping.m_deviceIndex = obj.value("deviceIndex").toInt(-1);
                    mapping.m_channelIndex = obj.value("channelIndex").toInt(-1);
                    mapping.m_setting = obj.value("setting").toString();
                    mapping.m_mode = obj.value("mode").toInt(0);
                    mapping.m_event = obj.value("event").toInt(0);
                    mapping.m_step = obj.value("step").toDouble(0.0);
                    mapping.m_clamp = obj.value("clamp").toBool(true);
                    mapping.m_rangeMin = obj.value("rangeMin").toDouble(0.0);
                    mapping.m_rangeMax = obj.value("rangeMax").toDouble(1.0);
                    m_mappings.append(mapping);
                }
            }
        }

        return true;
    }
    else
    {
        resetToDefaults();
        return false;
    }
}

void MIDIControllerSettings::applySettings(const QStringList& settingsKeys, const MIDIControllerSettings& settings)
{
    if (settingsKeys.contains("title")) {
        m_title = settings.m_title;
    }
    if (settingsKeys.contains("rgbColor")) {
        m_rgbColor = settings.m_rgbColor;
    }
    if (settingsKeys.contains("midiPorts")) {
        m_midiPorts = settings.m_midiPorts;
    }
    if (settingsKeys.contains("deviceIndex")) {
        m_deviceIndex = settings.m_deviceIndex;
    }
    if (settingsKeys.contains("channelIndex")) {
        m_channelIndex = settings.m_channelIndex;
    }
    if (settingsKeys.contains("relativeFormat")) {
        m_relativeFormat = settings.m_relativeFormat;
    }
    if (settingsKeys.contains("mappings")) {
        m_mappings = settings.m_mappings;
    }
    if (settingsKeys.contains("useReverseAPI")) {
        m_useReverseAPI = settings.m_useReverseAPI;
    }
    if (settingsKeys.contains("reverseAPIAddress")) {
        m_reverseAPIAddress = settings.m_reverseAPIAddress;
    }
    if (settingsKeys.contains("reverseAPIPort")) {
        m_reverseAPIPort = settings.m_reverseAPIPort;
    }
    if (settingsKeys.contains("reverseAPIFeatureSetIndex")) {
        m_reverseAPIFeatureSetIndex = settings.m_reverseAPIFeatureSetIndex;
    }
    if (settingsKeys.contains("reverseAPIFeatureIndex")) {
        m_reverseAPIFeatureIndex = settings.m_reverseAPIFeatureIndex;
    }
    if (settingsKeys.contains("workspaceIndex")) {
        m_workspaceIndex = settings.m_workspaceIndex;
    }
}

QString MIDIControllerSettings::getDebugString(const QStringList& settingsKeys, bool force) const
{
    std::ostringstream ostr;

    if (settingsKeys.contains("title") || force) {
        ostr << " m_title: " << m_title.toStdString();
    }
    if (settingsKeys.contains("rgbColor") || force) {
        ostr << " m_rgbColor: " << m_rgbColor;
    }
    if (settingsKeys.contains("useReverseAPI") || force) {
        ostr << " m_useReverseAPI: " << m_useReverseAPI;
    }
    if (settingsKeys.contains("reverseAPIAddress") || force) {
        ostr << " m_reverseAPIAddress: " << m_reverseAPIAddress.toStdString();
    }
    if (settingsKeys.contains("reverseAPIPort") || force) {
        ostr << " m_reverseAPIPort: " << m_reverseAPIPort;
    }
    if (settingsKeys.contains("reverseAPIFeatureSetIndex") || force) {
        ostr << " m_reverseAPIFeatureSetIndex: " << m_reverseAPIFeatureSetIndex;
    }
    if (settingsKeys.contains("reverseAPIFeatureIndex") || force) {
        ostr << " m_reverseAPIFeatureIndex: " << m_reverseAPIFeatureIndex;
    }
    if (settingsKeys.contains("midiPorts") || force) {
        ostr << " m_midiPorts:";
        for (const QString& port : m_midiPorts) {
            ostr << " " << port.toStdString();
        }
    }
    if (settingsKeys.contains("deviceIndex") || force) {
        ostr << " m_deviceIndex: " << m_deviceIndex;
    }
    if (settingsKeys.contains("channelIndex") || force) {
        ostr << " m_channelIndex: " << m_channelIndex;
    }
    if (settingsKeys.contains("relativeFormat") || force) {
        ostr << " m_relativeFormat: " << m_relativeFormat;
    }
    if (settingsKeys.contains("mappings") || force) {
        ostr << " m_mappings: [" << m_mappings.size() << "] {";
        for (int i = 0; i < m_mappings.size(); i++) {
            if (i > 0) {
                ostr << ", ";
            }
            const MIDIControllerMapping& mapping = m_mappings[i];
            ostr << "{" << mapping.m_kind << ", " << mapping.m_channel
                 << ", " << mapping.m_number << ", " << mapping.m_target
                 << ", " << mapping.m_setting.toStdString() << ", " << mapping.m_mode
                 << ", " << mapping.m_event << ", " << mapping.m_step
                 << ", " << mapping.m_rangeMin << ".." << mapping.m_rangeMax << "}";
        }
        ostr << "}";
    }
    if (settingsKeys.contains("workspaceIndex") || force) {
        ostr << " m_workspaceIndex: " << m_workspaceIndex;
    }

    return QString(ostr.str().c_str());
}
