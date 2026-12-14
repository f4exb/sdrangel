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

#ifndef INCLUDE_FEATURE_CELLULARDIALPLAN_H_
#define INCLUDE_FEATURE_CELLULARDIALPLAN_H_

#include <QDialog>
#include <QString>

#include "cellularsettings.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QWidget;

// The words of a dialplan rule, as the Numbers tab shows them.
namespace CellularDialplanText
{
    QString match(const CellularDialRule& rule);        // "prefix 0", "a phone", "any"
    QString length(const CellularDialRule& rule);       // "11", "7-10", "" (any)
    QString dialled(const CellularDialRule& rule);      // "strip 1, add 9", ""
    QString caller(const CellularDialRule& rule);       // "add 0", "set 1000001", ""
    QString target(const CellularDialRule& rule);       // "the phone", "echo, 1.0 s, 0 dB", "refused (busy)"
    // an example dialled number the rule takes, and one calling number, for the system
    QString exampleDialled(const CellularDialRule& rule, bool amps);
    QString exampleCaller(bool amps);
    // the rewrite of a number: strip, then add in front (or set)
    QString rewrite(const QString& number, int strip, const QString& add, const QString& set = QString());
    // A number through the rules of a network without a call: each rule tried, the one that takes it,
    // the numbers as rewritten, where it goes. A phone is a number of the phones' form (NMT 7
    // digits, AMPS 10), as the network pages it; the caller's SMS centre is the network's or callerCentre.
    QStringList test(const CellularNetworkSettings& network, const QString& consoleNumber, const QString& callerCentre,
                     const QString& caller, const QString& dialled);
}

// Edits one rule of a network's dialplan: the match, the rewrites (with an example), where the call
// goes and, for echo and music, how they play.
class CellularRuleDialog : public QDialog
{
    Q_OBJECT
public:
    // amps: a network of the AMPS family (no SMS centre)
    CellularRuleDialog(const CellularDialRule& rule, bool amps, const QString& title, QWidget *parent = nullptr);
    CellularDialRule rule() const;

private:
    void shown();           // the rows the match and the target need, and the examples

    bool m_amps;
    QComboBox *m_match;
    QLineEdit *m_pattern;
    QSpinBox *m_minLength;
    QSpinBox *m_maxLength;
    QSpinBox *m_dialStrip;
    QLineEdit *m_dialAdd;
    QLabel *m_dialExample;
    QSpinBox *m_callerStrip;
    QLineEdit *m_callerAdd;
    QLineEdit *m_callerSet;
    QLabel *m_callerExample;
    QComboBox *m_target;
    QWidget *m_causeRow;
    QComboBox *m_cause;
    QWidget *m_echoBox;
    QDoubleSpinBox *m_echoDelay;
    QSpinBox *m_echoLevel;
    QCheckBox *m_echoAnnounce;
    QWidget *m_musicBox;
    QComboBox *m_musicSource;
    QWidget *m_musicFileRow;
    QLineEdit *m_musicFile;
    QComboBox *m_musicInput;                // item data: the device name, empty for the default
    QSpinBox *m_musicLevel;
    QComboBox *m_musicLoop;
};

#endif // INCLUDE_FEATURE_CELLULARDIALPLAN_H_
