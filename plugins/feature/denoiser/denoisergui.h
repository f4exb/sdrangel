///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#ifndef INCLUDE_FEATURE_DENOISERGUI_H_
#define INCLUDE_FEATURE_DENOISERGUI_H_

#include <QList>

#include "feature/featuregui.h"
#include "util/movingaverage.h"
#include "util/messagequeue.h"
#include "availablechannelorfeaturehandler.h"
#include "settings/rollupstate.h"

#include "denoisersettings.h"
#include "vst3effect.h"

class PluginAPI;
class FeatureUISet;
class Denoiser;
class Feature;
class QProcess;

namespace Ui {
	class DenoiserGUI;
}

class DenoiserGUI : public FeatureGUI {
	Q_OBJECT
public:
	static DenoiserGUI* create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature);
	virtual void destroy();

	void resetToDefaults();
	QByteArray serialize() const;
	bool deserialize(const QByteArray& data);
	virtual MessageQueue *getInputMessageQueue() { return &m_inputMessageQueue; }
    virtual void setWorkspaceIndex(int index);
    virtual int getWorkspaceIndex() const { return m_settings.m_workspaceIndex; }
    virtual void setGeometryBytes(const QByteArray& blob) { m_settings.m_geometryBytes = blob; }
    virtual QByteArray getGeometryBytes() const { return m_settings.m_geometryBytes; }

private:
	Ui::DenoiserGUI* ui;
	PluginAPI* m_pluginAPI;
	FeatureUISet* m_featureUISet;
	DenoiserSettings m_settings;
    QList<QString> m_settingsKeys;
	RollupState m_rollupState;
	int m_sampleRate;
	bool m_doApplySettings;

	Denoiser* m_denoiser;
	MessageQueue m_inputMessageQueue;
	AvailableChannelOrFeatureList m_availableChannels;
	QObject *m_selectedChannel;
	MovingAverageUtil<double, double, 40> m_channelPowerAvg;
    QVector<Vst3PluginInfo> m_vst3Plugins;
    QProcess *m_vst3ScanProcess = nullptr;
    bool m_vst3ScanAttempted = false;

	explicit DenoiserGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent = nullptr);
	virtual ~DenoiserGUI();

    void blockApplySettings(bool block);
	void applySettings(bool force = false);
	void displaySettings();
	void displaySampleRate(int sampleRate);
	void displayNRenabled();
	void updateControls();
	void displayVst3Selection();
	void saveVst3State(Vst3Effect& effect);
	void scanVst3Plugins(const QStringList& paths = {}, bool automatic = false);
	void updateChannelList(bool autoSelect);
	bool handleMessage(const Message& message);
    void makeUIConnections();

private Q_SLOTS:
	void onMenuDialogCalled(const QPoint &p);
	void onWidgetRolled(QWidget* widget, bool rollDown);
    void handleInputMessages();
	void on_startStop_toggled(bool checked);
	void on_channels_currentIndexChanged(int index);
	void on_channelApply_clicked();
	void on_record_toggled(bool checked);
    void on_showFileDialog_clicked(bool checked);
	void on_denoiserType_currentIndexChanged(int index);
	void on_nvidiaIntensity_valueChanged(int value);
	void on_nvidiaVad_toggled(bool checked);
	void on_vst3Plugin_currentIndexChanged(int index);
	void on_vst3Refresh_clicked();
	void on_vst3Browse_clicked();
	void on_vst3Parameters_clicked();
	void on_enable_toggled(bool checked);
	void on_audioMute_toggled(bool checked);
	void on_volume_valueChanged(int value);
	void audioSelect(const QPoint& p);
	void updateFeatureState();
	void tick();
};


#endif // INCLUDE_FEATURE_DENOISERGUI_H_
