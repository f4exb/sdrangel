///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QColor>

#include "util/simpleserializer.h"
#include "settings/serializable.h"

#include "bfmlissajoussettings.h"

BFMLissajousSettings::BFMLissajousSettings() :
    m_rollupState(nullptr)
{
    resetToDefaults();
}

void BFMLissajousSettings::resetToDefaults()
{
    m_title = "BFM Lissajous";
    m_selectedChannel.clear();
    m_mode = ModeLR;
    m_zoom = 2.0;
    m_persistence = 1024;
    m_rgbColor = QColor(120, 200, 255).rgb();
    m_workspaceIndex = 0;
    m_geometryBytes.clear();
}

QByteArray BFMLissajousSettings::serialize() const
{
    SimpleSerializer s(1);
    s.writeString(1, m_title);
    s.writeString(2, m_selectedChannel);
    s.writeS32(3, m_mode);
    s.writeDouble(4, m_zoom);
    s.writeS32(9, m_persistence);
    s.writeU32(5, m_rgbColor);
    if (m_rollupState) {
        s.writeBlob(6, m_rollupState->serialize());
    }
    s.writeS32(7, m_workspaceIndex);
    s.writeBlob(8, m_geometryBytes);
    return s.final();
}

bool BFMLissajousSettings::deserialize(const QByteArray& data)
{
    SimpleDeserializer d(data);
    if (!d.isValid()) {
        resetToDefaults();
        return false;
    }
    if (d.getVersion() == 1) {
        QByteArray blob;
        d.readString(1, &m_title, "BFM Lissajous");
        d.readString(2, &m_selectedChannel, "");
        d.readS32(3, &m_mode, ModeLR);
        if (m_mode < ModeLR || m_mode > ModeQuad) m_mode = ModeLR;
        d.readDouble(4, &m_zoom, 2.0);
        if (m_zoom < 0.25) m_zoom = 0.25;
        if (m_zoom > 8.0) m_zoom = 8.0;
        d.readS32(9, &m_persistence, 1024);
        if (m_persistence < 64) m_persistence = 64;
        if (m_persistence > 8192) m_persistence = 8192;
        d.readU32(5, &m_rgbColor, QColor(120, 200, 255).rgb());
        if (m_rollupState) {
            d.readBlob(6, &blob);
            m_rollupState->deserialize(blob);
        }
        d.readS32(7, &m_workspaceIndex, 0);
        d.readBlob(8, &m_geometryBytes);
        return true;
    }
    resetToDefaults();
    return false;
}

void BFMLissajousSettings::applySettings(const QStringList& settingsKeys, const BFMLissajousSettings& settings)
{
    if (settingsKeys.contains("title") || settingsKeys.isEmpty()) {
        m_title = settings.m_title;
    }
    if (settingsKeys.contains("selectedChannel") || settingsKeys.isEmpty()) {
        m_selectedChannel = settings.m_selectedChannel;
    }
    if (settingsKeys.contains("mode") || settingsKeys.isEmpty()) {
        m_mode = settings.m_mode;
        if (m_mode < ModeLR || m_mode > ModeQuad) m_mode = ModeLR;
    }
    if (settingsKeys.contains("zoom") || settingsKeys.isEmpty()) {
        m_zoom = settings.m_zoom;
        if (m_zoom < 0.25) m_zoom = 0.25;
        if (m_zoom > 8.0) m_zoom = 8.0;
    }
    if (settingsKeys.contains("persistence") || settingsKeys.isEmpty()) {
        m_persistence = settings.m_persistence;
        if (m_persistence < 64) m_persistence = 64;
        if (m_persistence > 8192) m_persistence = 8192;
    }
    if (settingsKeys.contains("rgbColor") || settingsKeys.isEmpty()) {
        m_rgbColor = settings.m_rgbColor;
    }
    if (settingsKeys.contains("workspaceIndex") || settingsKeys.isEmpty()) {
        m_workspaceIndex = settings.m_workspaceIndex;
    }
    if (settingsKeys.contains("geometryBytes") || settingsKeys.isEmpty()) {
        m_geometryBytes = settings.m_geometryBytes;
    }
}
