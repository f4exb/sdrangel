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
#include "bfmlissajousgui.h"
#endif
#include "bfmlissajous.h"
#include "bfmlissajousplugin.h"
#include "bfmlissajouswebapiadapter.h"

const PluginDescriptor BFMLissajousPlugin::m_pluginDescriptor = {
    BFMLissajous::m_featureId,
    QStringLiteral("BFM Lissajous"),
    QStringLiteral("8.3.0"),
    QStringLiteral("(c) Donald Chitester"),
    QStringLiteral("https://github.com/f4exb/sdrangel"),
    true,
    QStringLiteral("https://github.com/f4exb/sdrangel")
};

BFMLissajousPlugin::BFMLissajousPlugin(QObject* parent) :
    QObject(parent),
    m_pluginAPI(nullptr)
{
}

const PluginDescriptor& BFMLissajousPlugin::getPluginDescriptor() const
{
    return m_pluginDescriptor;
}

void BFMLissajousPlugin::initPlugin(PluginAPI* pluginAPI)
{
    m_pluginAPI = pluginAPI;
    m_pluginAPI->registerFeature(BFMLissajous::m_featureIdURI, BFMLissajous::m_featureId, this);
}

#ifdef SERVER_MODE
FeatureGUI* BFMLissajousPlugin::createFeatureGUI(FeatureUISet *featureUISet, Feature *feature) const
{
    (void) featureUISet;
    (void) feature;
    return nullptr;
}
#else
FeatureGUI* BFMLissajousPlugin::createFeatureGUI(FeatureUISet *featureUISet, Feature *feature) const
{
    return BFMLissajousGUI::create(m_pluginAPI, featureUISet, feature);
}
#endif

Feature* BFMLissajousPlugin::createFeature(WebAPIAdapterInterface* webAPIAdapterInterface) const
{
    return new BFMLissajous(webAPIAdapterInterface);
}

FeatureWebAPIAdapter* BFMLissajousPlugin::createFeatureWebAPIAdapter() const
{
    return new BFMLissajousWebAPIAdapter();
}
