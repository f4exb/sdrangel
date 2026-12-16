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

#ifndef INCLUDE_BFMDEMODSCADIALOG_H
#define INCLUDE_BFMDEMODSCADIALOG_H

#include <QDialog>
#include <QStringList>

#include "bfmdemodsettings.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;

//! Subcarrier options of one SCA receiver: frequency, deviation, audio bandwidth, de-emphasis and audio channel.
//! Every change is applied at once; Cancel restores the values the dialog opened with, or the values last set
//! from outside the dialog while it was open.
class BFMDemodSCADialog : public QDialog
{
    Q_OBJECT
public:
    BFMDemodSCADialog(BFMDemodSettings& settings, int index, QWidget *parent = nullptr);
    //! Shows the measurements of the receiver
    void setStatus(bool running, bool decoding, double injection, double offsetHz, double deviationRmsHz);
    //! Shows the settings again after they were changed from outside the dialog
    void reload();
    void reject() override;

signals:
    void settingsChanged(const QStringList& settingsKeys);

private:
    BFMDemodSettings& m_settings;
    int m_index;
    BFMDemodSCASettings m_initial;
    QLabel *m_status;
    QDoubleSpinBox *m_frequency;
    QDoubleSpinBox *m_deviation;
    QDoubleSpinBox *m_audioBandwidth;
    QDoubleSpinBox *m_emphasis;
    QComboBox *m_channel;

    BFMDemodSCASettings& sca() { return m_settings.m_sca[m_index]; }
    void display();
    void changed();
    void defaults();
};

#endif // INCLUDE_BFMDEMODSCADIALOG_H
