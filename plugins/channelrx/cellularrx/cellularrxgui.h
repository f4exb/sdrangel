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

#ifndef INCLUDE_CELLULARRXGUI_H
#define INCLUDE_CELLULARRXGUI_H

#include <vector>

#include "channel/channelgui.h"
#include "dsp/channelmarker.h"
#include "settings/rollupstate.h"
#include "util/messagequeue.h"

#include "cellularrxbaseband.h"
#include "cellularrxsettings.h"

class PluginAPI;
class DeviceUISet;
class BasebandSampleSink;
class CellularRx;
class QComboBox;
class QLabel;
class CellularCarrierTable;
class GLScope;
class GLScopeGUI;

// The span of the stream and a table row per carrier: its type, a call on it, the call's speech
// from the phone, the level it receives; in its tooltip where it is in the stream and the numbers.
class CellularRxGUI : public ChannelGUI
{
    Q_OBJECT

public:
    static CellularRxGUI* create(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSink *rxChannel);
    void destroy();

    void resetToDefaults() override;
    QByteArray serialize() const override;
    bool deserialize(const QByteArray& data) override;
    MessageQueue *getInputMessageQueue() override { return &m_inputMessageQueue; }
    void setWorkspaceIndex(int index) override { m_settings.m_workspaceIndex = index; }
    int getWorkspaceIndex() const override { return m_settings.m_workspaceIndex; }
    void setGeometryBytes(const QByteArray& blob) override { m_settings.m_geometryBytes = blob; }
    QByteArray getGeometryBytes() const override { return m_settings.m_geometryBytes; }
    QString getTitle() const override { return m_settings.m_title; }
    QColor getTitleColor() const override { return m_settings.m_rgbColor; }
    void zetHidden(bool hidden) override { m_settings.m_hidden = hidden; }
    bool getHidden() const override { return m_settings.m_hidden; }
    ChannelMarker& getChannelMarker() override { return m_channelMarker; }
    int getStreamIndex() const override { return m_settings.m_streamIndex; }
    void setStreamIndex(int streamIndex) override { m_settings.m_streamIndex = streamIndex; }
    void setDeviceUISet(DeviceUISet *deviceUISet) override { m_deviceUISet = deviceUISet; }

private:
    explicit CellularRxGUI(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSink *rxChannel, QWidget* parent = nullptr);
    ~CellularRxGUI() override;

    void displaySettings();
    void fitHeight();
    void resizeEvent(QResizeEvent *event) override;

    PluginAPI* m_pluginAPI;
    DeviceUISet* m_deviceUISet;
    ChannelMarker m_channelMarker;
    RollupState m_rollupState;
    CellularRxSettings m_settings;
    CellularRx* m_cellularRx;
    MessageQueue m_inputMessageQueue;
    QLabel *m_span;
    CellularCarrierTable *m_carriers;
    // the scope: one carrier's signals; the receiver taps it only while the rollup is open
    QWidget *m_scopeWidget;
    QComboBox *m_scopeCarrier;              // item data: the carrier id
    QComboBox *m_scopeSignal1;
    QComboBox *m_scopeSignal2;
    GLScope *m_glScope;
    GLScopeGUI *m_scopeGUI;
    void fillScopeCarriers(const CellularRxBaseband::Status& status);
    void applyScope();
    unsigned int m_tickCount;

private Q_SLOTS:
    void handleInputMessages();
    void onWidgetRolled(QWidget* widget, bool rollDown);
    void onMenuDialogCalled(const QPoint& p);
    void tick();
};

#endif // INCLUDE_CELLULARRXGUI_H
