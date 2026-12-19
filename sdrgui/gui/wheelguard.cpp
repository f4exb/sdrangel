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

#include <QAbstractScrollArea>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QWheelEvent>
#include <QWidget>

#include "valuedial.h"
#include "valuedialz.h"
#include "wheelguard.h"

WheelGuard::WheelGuard(QObject *parent) :
    QObject(parent)
{
}

void WheelGuard::installForApplication()
{
    QCoreApplication *app = QCoreApplication::instance();

    if (!app) {
        return;
    }

    if (app->findChild<WheelGuard *>(QString(), Qt::FindDirectChildrenOnly) != nullptr) {
        return;
    }

    WheelGuard *guard = new WheelGuard(app);
    app->installEventFilter(guard);
}

bool WheelGuard::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::Wheel) {
        return QObject::eventFilter(watched, event);
    }

    QWidget *viewport = qobject_cast<QWidget *>(watched);

    if (!viewport) {
        return QObject::eventFilter(watched, event);
    }

    QAbstractScrollArea *scrollArea = qobject_cast<QAbstractScrollArea *>(viewport->parentWidget());

    if (!scrollArea || (scrollArea->viewport() != viewport)) {
        return QObject::eventFilter(watched, event);
    }

    QWheelEvent *wheelEvent = static_cast<QWheelEvent *>(event);

    // Only guard vertical wheel events. Horizontal wheel events keep their
    // existing behaviour and can still scroll a parent scroll area.
    if ((wheelEvent->angleDelta().y() == 0) && (wheelEvent->pixelDelta().y() == 0)) {
        return QObject::eventFilter(watched, event);
    }

    QWidget *widget = viewport->childAt(wheelEvent->position().toPoint());

    // A value-editing control has already had the chance to handle the wheel
    // event before it propagated to the scroll area viewport. Consume it here
    // instead of letting the scroll area scroll, while leaving the rest of the
    // viewport scrollable.
    while (widget && (widget != viewport))
    {
        if (qobject_cast<QAbstractSpinBox *>(widget)
            || qobject_cast<QAbstractSlider *>(widget)
            || qobject_cast<QComboBox *>(widget)
            || qobject_cast<ValueDial *>(widget)
            || qobject_cast<ValueDialZ *>(widget))
        {
            event->accept();
            return true;
        }

        widget = widget->parentWidget();
    }

    return QObject::eventFilter(watched, event);
}
