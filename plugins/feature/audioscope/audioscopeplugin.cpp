///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QtPlugin>
#include "plugin/pluginapi.h"

#ifndef SERVER_MODE
#include "audioscopegui.h"
#endif
#include "audioscope.h"
#include "audioscopeplugin.h"
#include "audioscopewebapiadapter.h"

const PluginDescriptor AudioScopePlugin::m_pluginDescriptor = {
    AudioScope::m_featureId,
    QStringLiteral("Audio Scope"),
    QStringLiteral("8.3.0"),
    QStringLiteral("(c) Donald Chitester"),
    QStringLiteral("https://github.com/f4exb/sdrangel"),
    true,
    QStringLiteral("https://github.com/f4exb/sdrangel")
};

AudioScopePlugin::AudioScopePlugin(QObject* parent) :
    QObject(parent),
    m_pluginAPI(nullptr)
{
}

const PluginDescriptor& AudioScopePlugin::getPluginDescriptor() const
{
    return m_pluginDescriptor;
}

void AudioScopePlugin::initPlugin(PluginAPI* pluginAPI)
{
    m_pluginAPI = pluginAPI;
    m_pluginAPI->registerFeature(AudioScope::m_featureIdURI, AudioScope::m_featureId, this);
}

#ifdef SERVER_MODE
FeatureGUI* AudioScopePlugin::createFeatureGUI(FeatureUISet *featureUISet, Feature *feature) const
{
    (void) featureUISet;
    (void) feature;
    return nullptr;
}
#else
FeatureGUI* AudioScopePlugin::createFeatureGUI(FeatureUISet *featureUISet, Feature *feature) const
{
    return AudioScopeGUI::create(m_pluginAPI, featureUISet, feature);
}
#endif

Feature* AudioScopePlugin::createFeature(WebAPIAdapterInterface* webAPIAdapterInterface) const
{
    return new AudioScope(webAPIAdapterInterface);
}

FeatureWebAPIAdapter* AudioScopePlugin::createFeatureWebAPIAdapter() const
{
    return new AudioScopeWebAPIAdapter();
}
