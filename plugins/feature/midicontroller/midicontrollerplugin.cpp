///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 SDRangel contributors                                    //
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


#include <QtPlugin>
#include "plugin/pluginapi.h"

#ifndef SERVER_MODE
#include "midicontrollergui.h"
#endif
#include "midicontroller.h"
#include "midicontrollerplugin.h"
#include "midicontrollerwebapiadapter.h"

const PluginDescriptor MIDIControllerPlugin::m_pluginDescriptor = {
    MIDIController::m_featureId,
	QStringLiteral("MIDI Controller"),
    QStringLiteral("8.0.0"),
	QStringLiteral("(c) SDRangel contributors"),
	QStringLiteral("https://github.com/f4exb/sdrangel"),
	true,
	QStringLiteral("https://github.com/f4exb/sdrangel")
};

MIDIControllerPlugin::MIDIControllerPlugin(QObject* parent) :
	QObject(parent),
	m_pluginAPI(nullptr)
{
}

const PluginDescriptor& MIDIControllerPlugin::getPluginDescriptor() const
{
	return m_pluginDescriptor;
}

void MIDIControllerPlugin::initPlugin(PluginAPI* pluginAPI)
{
	m_pluginAPI = pluginAPI;

	// register MIDI Controller feature
	m_pluginAPI->registerFeature(MIDIController::m_featureIdURI, MIDIController::m_featureId, this);
}

#ifdef SERVER_MODE
FeatureGUI* MIDIControllerPlugin::createFeatureGUI(FeatureUISet *featureUISet, Feature *feature) const
{
	(void) featureUISet;
	(void) feature;
    return nullptr;
}
#else
FeatureGUI* MIDIControllerPlugin::createFeatureGUI(FeatureUISet *featureUISet, Feature *feature) const
{
	return MIDIControllerGUI::create(m_pluginAPI, featureUISet, feature);
}
#endif

Feature* MIDIControllerPlugin::createFeature(WebAPIAdapterInterface* webAPIAdapterInterface) const
{
    return new MIDIController(webAPIAdapterInterface);
}

FeatureWebAPIAdapter* MIDIControllerPlugin::createFeatureWebAPIAdapter() const
{
	return new MIDIControllerWebAPIAdapter();
}
