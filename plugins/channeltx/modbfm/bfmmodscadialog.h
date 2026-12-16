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

#ifndef INCLUDE_BFMMODSCADIALOG_H
#define INCLUDE_BFMMODSCADIALOG_H

#include <QDialog>
#include <QStringList>

#include "bfmmodsettings.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;

//! Options of one SCA transmitter: frequency, deviation, injection, audio bandwidth, pre-emphasis, audio
//! channel and test tone, with warnings about the rules. Every change is applied at once; Cancel restores the values
//! the dialog opened with, or the values last set from outside the dialog while it was open.
class BFMModSCADialog : public QDialog
{
    Q_OBJECT
public:
    BFMModSCADialog(BFMModSettings& settings, int index, QWidget *parent = nullptr);
    //! Shows whether the subcarrier is sent and its audio peak
    void setStatus(bool running, bool transmitting, double peak);
    //! Shows the settings again after they were changed from outside the dialog
    void reload();
    void reject() override;

signals:
    void settingsChanged(const QStringList& settingsKeys);

private:
    BFMModSettings& m_settings;
    int m_index;
    BFMModSCASettings m_initial;
    QLabel *m_status;
    QLabel *m_warning;
    QDoubleSpinBox *m_frequency;
    QDoubleSpinBox *m_deviation;
    QDoubleSpinBox *m_injection;
    QDoubleSpinBox *m_audioBandwidth;
    QDoubleSpinBox *m_emphasis;
    QComboBox *m_channel;
    QDoubleSpinBox *m_toneFrequency;
    QDoubleSpinBox *m_toneLevel;

    BFMModSCASettings& sca() { return m_settings.m_sca[m_index]; }
    void display();
    void changed();
    void defaults();
    void showWarnings();
};

#endif // INCLUDE_BFMMODSCADIALOG_H
