///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_BFMLISSAJOUSGUI_H_
#define INCLUDE_FEATURE_BFMLISSAJOUSGUI_H_

#include <QPointF>
#include <QTimer>
#include <QVector>

#include "availablechannelorfeaturehandler.h"
#include "feature/featuregui.h"
#include "util/messagequeue.h"
#include "settings/rollupstate.h"

#include "bfmlissajoussettings.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSlider;
class QWidget;
class PluginAPI;
class FeatureUISet;
class BFMLissajous;
class Feature;

class LissajousCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit LissajousCanvas(QWidget *parent = nullptr);
    void setTrace(const QVector<QPointF>& points, double zoom, int mode);
signals:
    void zoomRequested(double zoom);
protected:
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    bool event(QEvent *event) override;
private:
    QVector<QPointF> m_points;
    double m_zoom;
    int m_mode;
};

class BFMLissajousGUI : public FeatureGUI
{
    Q_OBJECT
public:
    static BFMLissajousGUI* create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature);
    void destroy() override;

    void resetToDefaults() override;
    QByteArray serialize() const override;
    bool deserialize(const QByteArray& data) override;
    MessageQueue *getInputMessageQueue() override { return &m_inputMessageQueue; }
    void setWorkspaceIndex(int index) override;
    int getWorkspaceIndex() const override { return m_settings.m_workspaceIndex; }
    void setGeometryBytes(const QByteArray& blob) override { m_settings.m_geometryBytes = blob; }
    QByteArray getGeometryBytes() const override { return m_settings.m_geometryBytes; }

private:
    PluginAPI *m_pluginAPI;
    FeatureUISet *m_featureUISet;
    BFMLissajous *m_bfmLissajous;
    BFMLissajousSettings m_settings;
    QList<QString> m_settingsKeys;
    RollupState m_rollupState;
    MessageQueue m_inputMessageQueue;
    bool m_doApplySettings;
    AvailableChannelOrFeatureList m_availableChannels;
    QObject *m_selectedChannel;
    QComboBox *m_channels;
    QComboBox *m_mode;
    QDoubleSpinBox *m_zoom;
    QSlider *m_persistence;
    QLabel *m_persistLabel;
    QLabel *m_status;
    LissajousCanvas *m_canvas;
    QTimer m_timer;
    int m_sampleRate;

    explicit BFMLissajousGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent = nullptr);
    ~BFMLissajousGUI() override;

    void blockApplySettings(bool block);
    void applySettings(bool force = false);
    void displaySettings();
    void updateChannelList();
    void updateStatus();
    bool handleMessage(const Message& message);

private slots:
    void handleInputMessages();
    void onWidgetRolled(QWidget* widget, bool rollDown);
    void onChannelChanged(int index);
    void onModeChanged(int index);
    void onZoomChanged(double value);
    void onPersistenceChanged(int value);
    void updatePlot();
};

#endif // INCLUDE_FEATURE_BFMLISSAJOUSGUI_H_
