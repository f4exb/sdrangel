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

#ifndef INCLUDE_FEATURE_CELLULARSIP_H_
#define INCLUDE_FEATURE_CELLULARSIP_H_

#include <QDialog>
#include <QList>
#include <QPair>
#include <QString>

#include "cellularsettings.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QSpinBox;
class QWidget;

// The SIP connection of the networks in one dialog: on or off, an account or a trunk, the server,
// the credentials, where incoming calls go, the codecs; the rows of the other mode are hidden.
class CellularSipDialog : public QDialog
{
    Q_OBJECT
public:
    // networks: id and name, for the network incoming calls go to; status: the connection now
    CellularSipDialog(const CellularSip& sip, const QList<QPair<int, QString>>& networks, const QString& status,
                      bool available, QWidget *parent = nullptr);
    CellularSip sip() const;

private:
    void showMode();
    void row(QWidget *field, bool visible);

    QFormLayout *m_form;
    QCheckBox *m_enabled;
    QComboBox *m_mode;
    QLineEdit *m_server;
    QLineEdit *m_user;
    QLineEdit *m_authUser;
    QLineEdit *m_password;
    QLineEdit *m_displayName;
    QCheckBox *m_registerTrunk;
    QSpinBox *m_registerSeconds;
    QSpinBox *m_keepAlive;
    QLineEdit *m_incomingNumber;
    QComboBox *m_incomingNetwork;
    QLineEdit *m_allowed;
    QCheckBox *m_numberFromTo;
    QLineEdit *m_codecs;
    QLineEdit *m_localAddress;
    QSpinBox *m_localPort;
    QSpinBox *m_rtpMin;
    QSpinBox *m_rtpMax;
};

#endif // INCLUDE_FEATURE_CELLULARSIP_H_
