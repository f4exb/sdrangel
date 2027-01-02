///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Vasyl Samoilov                                             //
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

#ifndef INCLUDE_BFMDEMODBLENDDIALOG_H
#define INCLUDE_BFMDEMODBLENDDIALOG_H

#include <QDialog>
#include <QStringList>

#include "bfmdemodsettings.h"

class QCheckBox;
class QGridLayout;
class QLabel;
class QSlider;

/**
 * Stereo blend options: the CNR levels and times, high blend, soft mute. Every change
 * applies at once (settingsChanged); Cancel restores the settings it opened with.
 */
class BFMDemodBlendDialog : public QDialog
{
    Q_OBJECT
public:
    explicit BFMDemodBlendDialog(BFMDemodSettings& settings, QWidget *parent = nullptr);
    //! the measured state, shown while the dialog is open
    void setStatus(double cnrDB, double stereo, bool valid);
    //! Cancel, Escape or closing the window: the settings it opened with
    void reject() override;

Q_SIGNALS:
    void settingsChanged(const QStringList& settingsKeys);

private:
    struct Level
    {
        QSlider *slider;
        QLabel *value;
        Real BFMDemodSettings::*member;
        double scale; //!< slider steps per unit
        const char *unit;
        const char *key;
    };

    BFMDemodSettings& m_settings;
    BFMDemodSettings m_initial;
    QLabel *m_status;
    QGridLayout *m_grid;
    QCheckBox *m_highBlend;
    QCheckBox *m_softMute;
    Level m_levels[6];

    enum { StereoLevel, MonoLevel, HighBlendLevel, SoftMuteLevel, AttackLevel, ReleaseLevel };
    static const QStringList m_keys;

    void addLevel(int index, const QString& label, const QString& toolTip, double min, double max,
        double scale, Real BFMDemodSettings::*member, const char *unit, const char *key);
    void display();
    void levelChanged(int index);
    void enableLevels();
    void defaults();
};

#endif // INCLUDE_BFMDEMODBLENDDIALOG_H
