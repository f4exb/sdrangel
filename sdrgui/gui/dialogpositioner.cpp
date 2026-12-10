///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2022-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
// Copyright (C) 2023 Mohamed <mohamedadlyi@github.com>                          //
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

#include <QDebug>
#include <QApplication>
#include <QScreen>
#include <QTimer>
#include <QResizeEvent>

#include "dialogpositioner.h"

DialogPositioner::DialogPositioner(QWidget *dialog, bool center) :
    QObject(dialog),
    m_dialog(dialog),
    m_center(center)
{
    connect(dialog->screen(), &QScreen::orientationChanged, this, &DialogPositioner::orientationChanged);
    #if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    dialog->screen()->setOrientationUpdateMask(Qt::PortraitOrientation
                                                | Qt::LandscapeOrientation
                                                | Qt::InvertedPortraitOrientation
                                                | Qt::InvertedLandscapeOrientation);
    #endif
    if (m_center) {
        DialogPositioner::centerDialog(m_dialog);
    } else {
        DialogPositioner::positionDialog(m_dialog);
    }
    dialog->installEventFilter(this);
}

void DialogPositioner::orientationChanged(Qt::ScreenOrientation orientation)
{
    (void) orientation;

    // Need a delay before geometry() reflects new orientation
    // https://bugreports.qt.io/browse/QTBUG-109127
    QTimer::singleShot(200, [this]() {
        if (m_center) {
            DialogPositioner::centerDialog(m_dialog);
        } else {
            DialogPositioner::positionDialog(m_dialog);
        }
    });
}

void DialogPositioner::centerDialog(QWidget *dialog)
{
    // Restrict size of dialog to size of desktop
    DialogPositioner::sizeToDesktop(dialog);

    // Position in center of screen
    const QRect desktop = dialog->screen()->availableGeometry();
    const QSize size = dialog->size();
    // availableGeometry() is in the global desktop; a window position is too, so the
    // screen's origin has to be included or the dialog lands on the primary screen.
    const QPoint pos(desktop.x() + (desktop.width() - size.width()) / 2,
                     desktop.y() + (desktop.height() - size.height()) / 2);
    dialog->move(pos);
}

void DialogPositioner::positionDialog(QWidget *dialog)
{
    // Restrict size of dialog to size of desktop
    DialogPositioner::sizeToDesktop(dialog);

    // Position so fully on screen
    const QRect desktop = dialog->screen()->availableGeometry();
    const QRect geometry = dialog->frameGeometry();
    QPoint pos = dialog->pos();

    // Compare against the screen's global edges, not its size: on a secondary screen
    // the origin is not (0, 0) and the old test always fired.
    bool move = false;
    if (pos.x() + geometry.width() > desktop.x() + desktop.width())
    {
        pos.setX(desktop.x() + desktop.width() - geometry.width());
        move = true;
    }
    if (pos.x() < desktop.x())
    {
        pos.setX(desktop.x());
        move = true;
    }
    if (pos.y() + geometry.height() > desktop.y() + desktop.height())
    {
        pos.setY(desktop.y() + desktop.height() - geometry.height());
        move = true;
    }
    if (pos.y() < desktop.y())
    {
        pos.setY(desktop.y());
        move = true;
    }
    if (move) {
        dialog->move(pos);
    }
}

void DialogPositioner::sizeToDesktop(QWidget *widget)
{
    QRect desktop = widget->screen()->availableGeometry();
    QSize size = widget->size();

    bool resize = false;
    if (size.width() > desktop.width())
    {
        size.setWidth(desktop.width());
        resize = true;
    }
    if (size.height() > desktop.height())
    {
        size.setHeight(desktop.height());
        resize = true;
    }
    if (resize) {
        widget->resize(size);
    }
}

bool DialogPositioner::eventFilter(QObject *obj, QEvent *event)
{
    if (event->type() == QEvent::Show)
    {
        if (m_center) {
            DialogPositioner::centerDialog(m_dialog);
        } else {
            DialogPositioner::positionDialog(m_dialog);
        }
    }
    return QObject::eventFilter(obj, event);
}
