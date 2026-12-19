///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include "util/simpleserializer.h"
#include "audioscopesettings.h"

AudioScopeSettings::AudioScopeSettings()
{
    resetToDefaults();
}

void AudioScopeSettings::resetToDefaults()
{
    m_mode = 0;
    m_zoom = 2.0;
    m_decay = 50;
    m_segmentMs = 21;
    m_granularity = 1;
    m_smooth = true;
}

QByteArray AudioScopeSettings::serialize() const
{
    SimpleSerializer s(1);
    s.writeS32(1, m_mode);
    s.writeDouble(2, m_zoom);
    s.writeS32(3, m_decay);
    s.writeS32(4, m_segmentMs);
    s.writeS32(5, m_granularity);
    s.writeBool(6, m_smooth);
    return s.final();
}

bool AudioScopeSettings::deserialize(const QByteArray& data)
{
    SimpleDeserializer d(data);

    if (!d.isValid())
    {
        resetToDefaults();
        return false;
    }

    if (d.getVersion() == 1)
    {
        d.readS32(1, &m_mode, 0);
        if (m_mode < 0 || m_mode > 1) m_mode = 0;
        d.readDouble(2, &m_zoom, 2.0);
        if (m_zoom < 0.25) m_zoom = 0.25;
        if (m_zoom > 8.0) m_zoom = 8.0;
        d.readS32(3, &m_decay, 50);
        if (m_decay < 2 || m_decay > 98) m_decay = 50;
        d.readS32(4, &m_segmentMs, 21);
        if (m_segmentMs < 3 || m_segmentMs > 85) m_segmentMs = 21;
        d.readS32(5, &m_granularity, 1);
        if (m_granularity < 1 || m_granularity > 32) m_granularity = 1;
        d.readBool(6, &m_smooth, true);
        return true;
    }

    resetToDefaults();
    return false;
}

void AudioScopeSettings::formatTo(SWGSDRangel::SWGObject *swgObject) const
{
    // Audio Scope settings are persisted as a workspace/feature-settings blob. There is no
    // dedicated WebAPI object yet; keep the Serializable contract for the GLScopeGUI-style
    // widget/buddy pattern.
    (void) swgObject;
}

void AudioScopeSettings::updateFrom(const QStringList& keys, const SWGSDRangel::SWGObject *swgObject)
{
    (void) keys;
    (void) swgObject;
}
