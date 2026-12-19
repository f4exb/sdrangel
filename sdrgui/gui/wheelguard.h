///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Antonio Eugenio Burriel <aeburriel@gmail.com>                //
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

#ifndef SDRGUI_GUI_WHEELGUARD_H
#define SDRGUI_GUI_WHEELGUARD_H

#include <QObject>

#include "export.h"

// Stops wheel events over value-editing controls from scrolling their parent
// scroll area or MDI workspace when the control itself ignores the event.
class SDRGUI_API WheelGuard : public QObject {
    Q_OBJECT

public:
    // Install a single application-wide guard; does nothing if already installed.
    static void installForApplication();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    explicit WheelGuard(QObject *parent = nullptr);
};

#endif // SDRGUI_GUI_WHEELGUARD_H
