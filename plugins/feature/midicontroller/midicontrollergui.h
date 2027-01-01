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

#ifndef INCLUDE_FEATURE_MIDICONTROLLERGUI_H_
#define INCLUDE_FEATURE_MIDICONTROLLERGUI_H_

#include <QDialog>
#include <QList>

#include "feature/featuregui.h"
#include "util/messagequeue.h"
#include "settings/rollupstate.h"

#include "midicontrollersettings.h"

class PluginAPI;
class FeatureUISet;
class MIDIController;
class Feature;
class ButtonSwitch;
class QLabel;
class QToolButton;
class QTableWidget;
class QComboBox;
class QListWidget;
class QCheckBox;
class QCompleter;
class QDoubleSpinBox;
class QStringListModel;
class QResizeEvent;
class QKeyEvent;
class QEvent;
class QPushButton;

// The options of the MIDI controller: the input to listen to, the channel to drive and how
// an endless knob is encoded. The dialog edits a copy of the settings; OK applies them,
// Cancel discards them.
class MIDIControllerDialog : public QDialog {
	Q_OBJECT
public:
	explicit MIDIControllerDialog(const MIDIControllerSettings& settings, QWidget* parent = nullptr);
	~MIDIControllerDialog() override = default;

	void getSettings(MIDIControllerSettings& settings) const;

private slots:
	void refreshMidiPorts();

private:
	MIDIControllerSettings m_settings;
	QListWidget *m_midiPorts;
	QComboBox *m_ccFormat;

	QStringList checkedPorts() const;
	void fillMidiPorts(const QStringList& selected);
};

// The dialog that adds one mapping: what it drives, the setting key, how a control event
// changes it, the step in the setting's own units and the MIDI control learnt on the spot.
class MIDIControllerMappingDialog : public QDialog {
	Q_OBJECT
public:
	explicit MIDIControllerMappingDialog(const MIDIControllerSettings& settings, MIDIController* controller, QWidget* parent = nullptr, const MIDIControllerMapping* existing = nullptr, int capturedKind = 0, int capturedChannel = 0, int capturedNumber = 0);
	~MIDIControllerMappingDialog() override;

	MIDIControllerMapping getMapping() const;
	void setCapturedControl(int kind, int channel, int number);

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;
	void reject() override;

private slots:
	void targetChanged();
	void modeChanged();
	void refreshSettings();
	void toggleLearn();

private:
	MIDIControllerSettings m_settings;
	MIDIController *m_controller;
	QComboBox *m_target;
	QComboBox *m_deviceTarget;
	QComboBox *m_channelTarget;
	QComboBox *m_setting;
	QToolButton *m_refresh;
	QComboBox *m_mode;
	QComboBox *m_event;
	QDoubleSpinBox *m_step;
	QDoubleSpinBox *m_rangeMin;
	QDoubleSpinBox *m_rangeMax;
	QCheckBox *m_clamp;
	QToolButton *m_learnButton;
	QPushButton *m_okButton;
	QCompleter *m_settingCompleter;
	QStringListModel *m_settingCompleterModel;
	QLabel *m_settingDescription;
	QStringList m_liveKeys;
	QString m_liveSchemaKey;
	int m_capturedKind;
	int m_capturedChannel;
	int m_capturedNumber;
	bool m_waiting;

	QString currentSettingKey() const;
	void fillTargets(int deviceIndex, int channelIndex);
	void resolvedTarget(int& deviceIndex, int& channelIndex) const;
	void fillSettings(const QString& keepKey);
	void updateStepEnabled();
	void updateSettingDescription();
	void updateLearnButton();
	void updateOk();
	void cancelLearn();
};

class MIDIControllerGUI : public FeatureGUI {
	Q_OBJECT
public:
	static MIDIControllerGUI* create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature);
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
	explicit MIDIControllerGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent = nullptr);
	~MIDIControllerGUI() override;

	void buildUI();
	void displaySettings();
	void fitHeight();
	void resizeEvent(QResizeEvent* event) override;
	void blockApplySettings();
	void unblockApplySettings();
	void applySettings(bool force = false);
	bool handleMessage(const Message& message);

	static QString formatNumber(double value);
	QString targetText(const MIDIControllerMapping& mapping) const;
	static QString commandText(const QString& command);
	QString controlText(const MIDIControllerMapping& mapping) const;
	QString settingText(const MIDIControllerMapping& mapping) const;
	QString settingTooltip(const MIDIControllerMapping& mapping) const;
	QString modeText(const MIDIControllerMapping& mapping) const;
	QString stepText(const MIDIControllerMapping& mapping) const;
	QString firedText(const MIDIControllerMapping& mapping, int value) const;
	QString channelText() const;
	void rebuildTable();
	void updateRow(int row);
	void updateSummary();
	void forgetControl(int row);
	void removeMapping(int row);
	void addMapping();
	void addMappingForControl(int kind, int channel, int number);
	void editMapping(int row);
	void addEvent(int kind, int channel, int number, int value, int mapping, int firedMapping, bool pending, int detail, bool applied, const QString& port);
	void openEventSettings(int row);

	PluginAPI* m_pluginAPI;
	FeatureUISet* m_featureUISet;
	MIDIController* m_midiController;
	MIDIControllerSettings m_settings;
	QList<QString> m_settingsKeys;
	RollupState m_rollupState;
	bool m_doApplySettings;
	MessageQueue m_inputMessageQueue;
	MIDIControllerMappingDialog* m_addDialog;

	ButtonSwitch *m_startStop;
	QLabel *m_summary;
	QTableWidget *m_events;
	QToolButton *m_options;
	QTableWidget *m_mappingsTable;
	QToolButton *m_addMapping;

private slots:
	void handleInputMessages();
	void onWidgetRolled(QWidget* widget, bool rollDown);
	void onStartStop(bool checked);
	void openSettings();
	void updateFeatureState();
};


#endif // INCLUDE_FEATURE_MIDICONTROLLERGUI_H_
