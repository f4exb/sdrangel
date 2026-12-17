///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_BFMLISSAJOUSWEBAPIADAPTER_H_
#define INCLUDE_FEATURE_BFMLISSAJOUSWEBAPIADAPTER_H_

#include "feature/featurewebapiadapter.h"
#include "bfmlissajoussettings.h"

class BFMLissajousWebAPIAdapter : public FeatureWebAPIAdapter
{
public:
    BFMLissajousWebAPIAdapter();
    virtual ~BFMLissajousWebAPIAdapter();

    virtual QByteArray serialize() const override { return m_settings.serialize(); }
    virtual bool deserialize(const QByteArray& data) override { return m_settings.deserialize(data); }

private:
    BFMLissajousSettings m_settings;
};

#endif // INCLUDE_FEATURE_BFMLISSAJOUSWEBAPIADAPTER_H_
