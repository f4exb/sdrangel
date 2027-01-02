///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2019, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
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

#ifndef INCLUDE_STARTRACKERSETTINGSDIALOG_H
#define INCLUDE_STARTRACKERSETTINGSDIALOG_H

#include "ui_startrackersettingsdialog.h"
#include "startrackersettings.h"
#include "spiceephemerides.h"

class StarTrackerSettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit StarTrackerSettingsDialog(StarTrackerSettings* settings, QList<QString>& settingsKeys, QWidget* parent = 0);
    ~StarTrackerSettingsDialog();

   StarTrackerSettings *m_settings;
   QList<QString>& m_settingsKeys;

private Q_SLOTS:
    void on_addEphemeris_clicked();
    void on_removeEphemeris_clicked();
    void on_useDefaultEphemeridies_clicked();
    void on_addSolarSystemBody_clicked();
    void on_removeSolarSystemBody_clicked();
    void accept();
    void allDownloadsComplete();

private:
    Ui::StarTrackerSettingsDialog* ui;
    SpiceEphemerides m_spiceEphemerides;

    QStringList getEphemerides() const;
    bool downloadEphemerides();
    void selectSolarSystemBody();
};

#endif // INCLUDE_STARTRACKERSETTINGSDIALOG_H
