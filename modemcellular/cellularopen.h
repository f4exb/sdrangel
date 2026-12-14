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

#ifndef MODEMCELLULAR_CELLULAROPEN_H_
#define MODEMCELLULAR_CELLULAROPEN_H_

// The button of the Cellular Rx and Tx channels that opens the Cellular feature, as the paging
// channels open the Message Center (PagingMessageTable): green while there is one; a click shows
// its window, or adds one when there is none. Header only (Qt Widgets, sdrgui), so the GUIs of the
// channels share it without a library; the module itself does not use it.

#include <QApplication>
#include <QDateTime>
#include <QTimer>
#include <QToolButton>

#include "feature/feature.h"
#include "feature/featuregui.h"
#include "feature/featureset.h"
#include "feature/featurewebapiutils.h"
#include "maincore.h"
#include "plugin/pluginmanager.h"

namespace CellularOpen
{

inline const char *uri() { return "sdrangel.feature.cellular"; }

// the window of the first Cellular feature, nullptr if there is none
inline FeatureGUI *featureGui()
{
    int featureSetIndex = -1;
    int featureIndex = -1;

    if (!FeatureWebAPIUtils::getFeature(featureSetIndex, featureIndex, uri())) {
        return nullptr;
    }
    for (QWidget *widget : QApplication::allWidgets())
    {
        FeatureGUI *gui = qobject_cast<FeatureGUI*>(widget);
        if (gui && (gui->getIndex() == featureIndex)) {
            return gui;
        }
    }
    return nullptr;
}

// shows the feature's window, or adds a Cellular feature to feature set 0 (its window shows when it
// is made; a request of the last seconds is still being made: not again)
inline void open()
{
    static qint64 requestedMs = 0;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    if (FeatureGUI *gui = featureGui())
    {
        gui->show();
        gui->showNormal();
        gui->raise();
        gui->activateWindow();
        return;
    }
    if ((requestedMs != 0) && (now - requestedMs < 10000)) {
        return;
    }
    MainCore *mainCore = MainCore::instance();
    if (mainCore->getFeatureeSets().empty()) {
        return;
    }
    PluginAPI::FeatureRegistrations *registrations = mainCore->getPluginManager()->getFeatureRegistrations();
    for (int index = 0; index < registrations->size(); index++)
    {
        if (registrations->at(index).m_featureId == "Cellular")
        {
            mainCore->getMainMessageQueue()->push(MainCore::MsgAddFeature::create(0, index));
            requestedMs = now;
            return;
        }
    }
}

inline void setupButton(QToolButton *button)
{
    button->setText("Cellular");

    // the Cellular features there are now, counted again when a feature comes or goes (after it is gone)
    auto update = [button]()
    {
        int count = 0;
        for (const FeatureSet *featureSet : MainCore::instance()->getFeatureeSets())
        {
            for (int index = 0; index < featureSet->getNumberOfFeatures(); index++)
            {
                const Feature *feature = featureSet->getFeatureAt(index);
                if (feature && (feature->getURI() == uri())) {
                    count++;
                }
            }
        }
        // on and off as the indicators of the other channels (NFM, BFM)
        button->setStyleSheet(count > 0 ? QString("QToolButton { background-color : green; }")
            : QString("QToolButton { background:rgb(79,79,79); }"));
        button->setToolTip(count == 0
            ? QString("Cellular: there is none. Click to add one and open it.\n"
                "It runs the networks on this channel: their carriers, phones, calls and log")
            : QString("Cellular: it runs the networks on this channel. Click to open it"));
    };

    update();
    QObject::connect(button, &QToolButton::clicked, button, []() { open(); });
    QObject::connect(MainCore::instance(), &MainCore::featureAdded, button, [button, update]() { QTimer::singleShot(0, button, update); });
    QObject::connect(MainCore::instance(), &MainCore::featureRemoved, button, [button, update]() { QTimer::singleShot(0, button, update); });
}

} // namespace CellularOpen

#endif // MODEMCELLULAR_CELLULAROPEN_H_
