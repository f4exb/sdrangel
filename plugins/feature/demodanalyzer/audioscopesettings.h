///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPESETTINGS_H_
#define INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPESETTINGS_H_

#include <QByteArray>
#include <QStringList>

#include "settings/serializable.h"

class AudioScopeSettings : public Serializable
{
public:
    int m_mode;          //!< 0 = L/R, 1 = 90 degree Hilbert
    double m_zoom;       //!< 0.25 .. 8.0
    int m_decay;         //!< exponential brightness decay rate in s^-1 (2..98)
    int m_segmentMs;     //!< trace segment length in ms (3..85)
    int m_granularity;   //!< draw one point every N samples (1..32)
    bool m_smooth;       //!< interpolate with centripetal Catmull-Rom spline

    AudioScopeSettings();
    void resetToDefaults();

    QByteArray serialize() const override;
    bool deserialize(const QByteArray& data) override;
    void formatTo(SWGSDRangel::SWGObject *swgObject) const override;
    void updateFrom(const QStringList& keys, const SWGSDRangel::SWGObject *swgObject) override;
};

#endif // INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPESETTINGS_H_
