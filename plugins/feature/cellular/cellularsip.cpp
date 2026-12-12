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

#include "cellularsip.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>

CellularSipDialog::CellularSipDialog(const CellularSip& sip, const QList<QPair<int, QString>>& networks, const QString& status,
                                     bool available, QWidget *parent) :
    QDialog(parent)
{
    setWindowTitle("SIP");
    QVBoxLayout *layout = new QVBoxLayout(this);
    m_form = new QFormLayout();
    layout->addLayout(m_form);

    QLabel *now = new QLabel(available ? (status.isEmpty() ? QString("off") : status)
        : QString("this build has no SIP (libre was not found)"), this);
    now->setWordWrap(true);
    m_form->addRow("Now", now);

    m_enabled = new QCheckBox("Calls by SIP", this);
    m_enabled->setToolTip("On: the connection runs while the tester runs; a rule of a network's dialplan with the "
        "target SIP calls out by it, and calls that come in are dialled into a network");
    m_form->addRow("", m_enabled);
    m_mode = new QComboBox(this);
    m_mode->addItems({"An account (provider or PBX)", "A trunk to a PBX"});
    m_mode->setToolTip("An account: a user that registers, with one number; incoming calls dial one number of the "
        "network, calls out show the account. A trunk: a peer that sends and takes calls with any number; calls out "
        "show the phone's number");
    m_form->addRow("Connection", m_mode);
    m_server = new QLineEdit(this);
    m_server->setPlaceholderText("host or address[:port]");
    m_server->setToolTip("An account: the registrar (and proxy). A trunk: the peer. Port 5060 if none");
    m_form->addRow("Server", m_server);
    m_user = new QLineEdit(this);
    m_user->setToolTip("An account: its user, mostly its number. A trunk: the user to register at the peer");
    m_form->addRow("User", m_user);
    m_authUser = new QLineEdit(this);
    m_authUser->setPlaceholderText("the user");
    m_authUser->setToolTip("The user of the authentication, if the provider gives another");
    m_form->addRow("Auth user", m_authUser);
    m_password = new QLineEdit(this);
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setToolTip("The password of the digest authentication (stored in the settings as written)");
    m_form->addRow("Password", m_password);
    m_displayName = new QLineEdit(this);
    m_displayName->setToolTip("The name shown with the account's calls");
    m_form->addRow("Name", m_displayName);
    m_registerTrunk = new QCheckBox("Register at the peer", this);
    m_registerTrunk->setToolTip("The trunk registers with the user and password (a PBX that wants it)");
    m_form->addRow("", m_registerTrunk);
    m_registerSeconds = new QSpinBox(this);
    m_registerSeconds->setRange(60, 86400);
    m_registerSeconds->setSuffix(" s");
    m_registerSeconds->setToolTip("How long a registration lasts before it is renewed");
    m_form->addRow("Registration", m_registerSeconds);
    m_keepAlive = new QSpinBox(this);
    m_keepAlive->setRange(0, 3600);
    m_keepAlive->setSuffix(" s");
    m_keepAlive->setSpecialValueText("off");
    m_keepAlive->setToolTip("A trunk asks the peer every so many seconds whether it is there (SIP OPTIONS, a PBX's "
        "qualify): any answer means it is (the SIP button green), none that it is not (red). Off: the peer's state "
        "is known only from calls and messages (amber until then). Not every peer answers OPTIONS");
    m_form->addRow("Keep-alive", m_keepAlive);
    m_incomingNumber = new QLineEdit(this);
    m_incomingNumber->setPlaceholderText("the user");
    m_incomingNumber->setToolTip("The number an incoming call dials in the network, through its dialplan: a phone, "
        "the console's number");
    m_form->addRow("Incoming calls to", m_incomingNumber);
    m_numberFromTo = new QCheckBox("The called number from To", this);
    m_numberFromTo->setToolTip("A trunk: the number an incoming call dials is the user of its request URI, or of its "
        "To header when ticked");
    m_form->addRow("", m_numberFromTo);
    m_incomingNetwork = new QComboBox(this);
    m_incomingNetwork->addItem("The first whose dialplan takes the number", 0);
    for (const QPair<int, QString>& n : networks) {
        m_incomingNetwork->addItem(n.second, n.first);
    }
    m_incomingNetwork->setToolTip("The network an incoming call is dialled into");
    m_form->addRow("Incoming network", m_incomingNetwork);
    m_allowed = new QLineEdit(this);
    m_allowed->setPlaceholderText("the server's address");
    m_allowed->setToolTip("The addresses calls may come from, separated by spaces; others are refused (403), so "
        "no phone on the air is paged for anyone who reaches the port. Empty: the server's address only (a "
        "provider whose calls come from other addresses: list them)");
    m_form->addRow("Calls from", m_allowed);
    m_codecs = new QLineEdit(this);
    m_codecs->setToolTip("The codecs in the order offered: L16 (linear 16 bit, 8 kHz), PCMU, PCMA");
    m_form->addRow("Codecs", m_codecs);
    m_localAddress = new QLineEdit(this);
    m_localAddress->setPlaceholderText("the one routed to the server");
    m_localAddress->setToolTip("The local address of the connection and of its speech (RTP)");
    m_form->addRow("Local address", m_localAddress);
    m_localPort = new QSpinBox(this);
    m_localPort->setRange(0, 65535);
    m_localPort->setToolTip("The local SIP port (UDP), 0: any");
    m_form->addRow("SIP port", m_localPort);
    QWidget *rtp = new QWidget(this);
    QHBoxLayout *rtpLayout = new QHBoxLayout(rtp);
    rtpLayout->setContentsMargins(0, 0, 0, 0);
    m_rtpMin = new QSpinBox(rtp);
    m_rtpMax = new QSpinBox(rtp);
    for (QSpinBox *s : {m_rtpMin, m_rtpMax}) {
        s->setRange(1024, 65535);
    }
    rtpLayout->addWidget(m_rtpMin);
    rtpLayout->addWidget(new QLabel("to", rtp));
    rtpLayout->addWidget(m_rtpMax);
    rtp->setToolTip("The local ports of the speech (RTP), one pair a call");
    m_form->addRow("RTP ports", rtp);

    m_enabled->setChecked(sip.m_enabled);
    m_mode->setCurrentIndex(sip.m_mode == CellularSip::ModeAccount ? 0 : 1);
    m_server->setText(sip.m_server);
    m_user->setText(sip.m_user);
    m_authUser->setText(sip.m_authUser);
    m_password->setText(sip.m_password);
    m_displayName->setText(sip.m_displayName);
    m_registerTrunk->setChecked(sip.m_registerTrunk);
    m_registerSeconds->setValue(sip.m_registerSeconds);
    m_keepAlive->setValue(sip.m_keepAliveSeconds);
    m_incomingNumber->setText(sip.m_incomingNumber);
    m_numberFromTo->setChecked(sip.m_numberFromTo);
    m_incomingNetwork->setCurrentIndex(std::max(0, m_incomingNetwork->findData(sip.m_incomingNetwork)));
    m_allowed->setText(sip.m_allowed);
    m_codecs->setText(sip.m_codecs);
    m_localAddress->setText(sip.m_localAddress);
    m_localPort->setValue(sip.m_localPort);
    m_rtpMin->setValue(sip.m_rtpPortMin);
    m_rtpMax->setValue(sip.m_rtpPortMax);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { showMode(); });
    showMode();
}

void CellularSipDialog::row(QWidget *field, bool visible)
{
    field->setVisible(visible);
    if (QWidget *label = m_form->labelForField(field)) {
        label->setVisible(visible);
    }
}

void CellularSipDialog::showMode()
{
    const bool account = m_mode->currentIndex() == 0;
    row(m_displayName, account);
    row(m_incomingNumber, account);
    row(m_registerTrunk, !account);
    row(m_keepAlive, !account);
    row(m_numberFromTo, !account);
    adjustSize();
}

CellularSip CellularSipDialog::sip() const
{
    CellularSip s;
    s.m_enabled = m_enabled->isChecked();
    s.m_mode = m_mode->currentIndex() == 0 ? CellularSip::ModeAccount : CellularSip::ModeTrunk;
    s.m_server = m_server->text().trimmed();
    s.m_user = m_user->text().trimmed();
    s.m_authUser = m_authUser->text().trimmed();
    s.m_password = m_password->text();
    s.m_displayName = m_displayName->text();
    s.m_registerTrunk = m_registerTrunk->isChecked();
    s.m_registerSeconds = m_registerSeconds->value();
    s.m_keepAliveSeconds = m_keepAlive->value();
    s.m_incomingNumber = m_incomingNumber->text().trimmed();
    s.m_numberFromTo = m_numberFromTo->isChecked();
    s.m_incomingNetwork = m_incomingNetwork->currentData().toInt();
    s.m_allowed = m_allowed->text().trimmed();
    s.m_codecs = m_codecs->text().trimmed();
    s.m_localAddress = m_localAddress->text().trimmed();
    s.m_localPort = m_localPort->value();
    s.m_rtpPortMin = m_rtpMin->value();
    s.m_rtpPortMax = std::max(m_rtpMin->value(), m_rtpMax->value());
    return s;
}
