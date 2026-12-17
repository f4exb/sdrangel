///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_BFMLISSAJOUSPLUGIN_H_
#define INCLUDE_FEATURE_BFMLISSAJOUSPLUGIN_H_

#include <QObject>
#include "plugin/plugininterface.h"

class FeatureGUI;
class WebAPIAdapterInterface;

class BFMLissajousPlugin : public QObject, PluginInterface {
    Q_OBJECT
    Q_INTERFACES(PluginInterface)
    Q_PLUGIN_METADATA(IID "sdrangel.feature.bfmlissajous")

public:
    explicit BFMLissajousPlugin(QObject* parent = nullptr);

    const PluginDescriptor& getPluginDescriptor() const override;
    void initPlugin(PluginAPI* pluginAPI) override;

    virtual FeatureGUI* createFeatureGUI(FeatureUISet *featureUISet, Feature *feature) const override;
    virtual Feature* createFeature(WebAPIAdapterInterface *webAPIAdapterInterface) const override;
    virtual FeatureWebAPIAdapter* createFeatureWebAPIAdapter() const override;

private:
    static const PluginDescriptor m_pluginDescriptor;
    PluginAPI* m_pluginAPI;
};

#endif // INCLUDE_FEATURE_BFMLISSAJOUSPLUGIN_H_
