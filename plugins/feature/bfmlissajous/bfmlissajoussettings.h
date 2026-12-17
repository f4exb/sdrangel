///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_BFMLISSAJOUSSETTINGS_H_
#define INCLUDE_FEATURE_BFMLISSAJOUSSETTINGS_H_

#include <QByteArray>
#include <QColor>
#include <QString>
#include <QStringList>

class Serializable;

struct BFMLissajousSettings
{
    enum Mode {
        ModeLR = 0,       //!< X = left audio, Y = right audio (stereo vectorscope)
        ModeQuad = 1      //!< X = mono mid, Y = 90 degree Hilbert-shifted mid
    };

    QString m_title;
    QString m_selectedChannel; //!< Long id of the selected BFM demodulator channel
    int m_mode;
    double m_zoom;
    int m_decayRate;      //!< exponential brightness decay rate in s^-1 (2..98; 50 = 20 ms time constant)
    int m_segmentSamples; //!< trace segment length in audio samples (128..4096)
    int m_granularity;    //!< draw one point every N samples (1..32)
    quint32 m_rgbColor;
    int m_workspaceIndex;
    QByteArray m_geometryBytes;
    Serializable *m_rollupState;

    BFMLissajousSettings();
    ~BFMLissajousSettings() = default;

    void resetToDefaults();
    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);
    void setRollupState(Serializable *rollupState) { m_rollupState = rollupState; }
    void applySettings(const QStringList& settingsKeys, const BFMLissajousSettings& settings);
};

#endif // INCLUDE_FEATURE_BFMLISSAJOUSSETTINGS_H_
