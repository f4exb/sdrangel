///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2022 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#ifndef INCLUDE_RTLSDRGUI_H
#define INCLUDE_RTLSDRGUI_H

#include <device/devicegui.h>
#include <QTimer>
#include <QElapsedTimer>
#include <QWidget>
#include <QVector>
#include <QSlider>
#include <QCheckBox>
#include <QLabel>
class QComboBox;
class QDial;
class QDoubleSpinBox;
class QSpinBox;
class QPushButton;
class QDialog;
class QListWidget;
class QStackedWidget;
class QTabWidget;
class QToolButton;
class QContextMenuEvent;
class ButtonSwitch;
class LevelMeterSignalDB;

#include "util/messagequeue.h"

#include "rtlsdrsettings.h"
#include "rtlsdrinput.h"

class DeviceUISet;

namespace Ui {
	class RTLSDRGui;
	class RTLSDRSampleRates;
}

class RTLSDRGui : public DeviceGUI {
	Q_OBJECT

public:
	explicit RTLSDRGui(DeviceUISet *deviceUISet, QWidget* parent = nullptr);
	~RTLSDRGui() final;

	void resetToDefaults() final;
	QByteArray serialize() const final;
	bool deserialize(const QByteArray& data) final;
	MessageQueue *getInputMessageQueue() final { return &m_inputMessageQueue; }
    void setReplayTime(float time) override;

private:
    void setupRegisterPanel();
    void setupAdvancedDialog();
    void refreshDeviceCapabilities();
    void setSwAgcProfileIndex(int idx);
    void applyShowControls();  // Normal (stock) / Wide visibility of the added controls
    void fitWindowHeight();
    void autoGainStart();      // starts the one-shot gain sweep
    void applyGainStaircase(int pos);
    void updateRegisterReadback();
    void updateFreqErrorReadback();
    void positionFreqError();
    bool eventFilter(QObject *obj, QEvent *event) override;
    void updateLevelTable(bool valid, float winRms, float winPeak, float winClip,
                          float latRms, float latPeak, float latClip);
    void updateSwAgcReadback();
    void clearManualIfNcoOverride();
    float currentTotalGainDb(bool *approx = nullptr) const;
    QDial *m_dLnaGain = nullptr;
    QDial *m_dMixGain = nullptr;
    QDial *m_dVgaCode = nullptr;
    QSlider *m_sLnaVthHigh = nullptr;
    QSlider *m_sLnaVthLow = nullptr;
    QSlider *m_sMixVthHigh = nullptr;
    QSlider *m_sMixVthLow = nullptr;
    QSlider *m_sPdet3Gain = nullptr;
    QSlider *m_sPdet1Gain = nullptr;
    QSlider *m_sPdet2Gain = nullptr;
    QSlider *m_sPdetClock = nullptr;
    ButtonSwitch *m_cLnaMode = nullptr;
    ButtonSwitch *m_cMixMode = nullptr;
    ButtonSwitch *m_cRfFilt = nullptr;
    ButtonSwitch *m_cPdet1 = nullptr;
    ButtonSwitch *m_cPdet3 = nullptr;
    ButtonSwitch *m_cAgcClkEnb = nullptr;
    ButtonSwitch *m_cFilterExt = nullptr;
    QLabel *m_rbLnaVal = nullptr;
    QLabel *m_rbLnaDb = nullptr;
    QLabel *m_rbLnaPct = nullptr;
    QLabel *m_rbMixVal = nullptr;
    QLabel *m_rbMixDb = nullptr;
    QLabel *m_rbMixPct = nullptr;
    QLabel *m_rbVgaVal = nullptr;
    QLabel *m_rbVgaDb = nullptr;
    QLabel *m_rbVgaPct = nullptr;
    QLabel *m_rbLnaVth = nullptr;
    QLabel *m_rbLnaVthLow = nullptr;
    QLabel *m_rbMixVth = nullptr;
    QLabel *m_rbMixVthLow = nullptr;
    QLabel *m_rbPdet3Gain = nullptr;
    QLabel *m_rbPdet1Gain = nullptr;
    QLabel *m_rbPdet2Gain = nullptr;
    QLabel *m_rbPdetClock = nullptr;
    QLabel *m_rbPdetBits = nullptr;
    QLabel *m_rbAgcReadback = nullptr;
    QComboBox *m_comboAgcClock = nullptr;
    QLabel *m_rbAgcClock = nullptr;
    QLabel *m_rbIfBw = nullptr;
    QComboBox *m_firCombo = nullptr;
    QPushButton *m_firEditButton = nullptr;
    QLabel *m_rbFir = nullptr;
    QLabel *m_rbTotal = nullptr;
    QLabel *m_rbTotalPct = nullptr;
    ButtonSwitch *m_cSwAgc = nullptr;
    QLabel *m_rbSwAgc = nullptr;
    QSlider *m_sSwAgcTarget = nullptr;
    QDoubleSpinBox *m_sSwAgcTargetBox = nullptr;
    QComboBox *m_comboSwAgcProfile = nullptr;
    QPushButton *m_swAgcEditButton = nullptr;
    QToolButton *m_swAgcProfileButton = nullptr;
    QComboBox *m_comboGainDistribution = nullptr;
    QPushButton *m_autoButton = nullptr;
    QToolButton *m_advancedButton = nullptr;
    QLabel *m_rbFreqError = nullptr;
    QLabel *m_rbIfNcoWord = nullptr;
    QPushButton *m_fixFreqButton = nullptr;
    QPushButton *m_resetNcoButton = nullptr;
    // Controls added to the stock UI: hidden in Normal, shown in Wide (see applyShowControls)
    LevelMeterSignalDB *m_levelMeter = nullptr;
    QWidget *m_levelTable = nullptr;
    QLabel *m_levelTableValue[2][3] = {};
    QElapsedTimer m_levelTableClock;
    QLabel *m_rawNotice = nullptr;
    QDialog *m_advancedDialog = nullptr;
    QWidget *m_compactPanel = nullptr;
    QTabWidget *m_advancedTabs = nullptr;
    bool m_rawAccess = true;
    bool m_agcGainLadder = false;   // R820T/R828D: stage-ordered AGC-like gain ladder
    ButtonSwitch *m_cAgcExt = nullptr;
    QVector<QWidget*> m_wideWidgets;
    ButtonSwitch *m_wideToggle = nullptr;
    int m_appliedShowLevel = -1;
    // set when the user moves a register control; the chip readback stops adopting chip values
    // into the controls for a short time so a lagging or intermediate chip value cannot drag a
    // slider or flip an AGC checkbox back under the user's hand
    QElapsedTimer m_regEditHold;
    bool m_regPanelSeeded = false;
    // Auto-gain sweep runs in the device thread; this timer only polls its progress
    QTimer m_autoTimer;
    QTimer m_swAgcTimer;
    QElapsedTimer m_softAgcClock;
    QElapsedTimer m_softAgcStepClock;
    bool m_softAgcFilterInit = false;
    float m_softAgcLevelDb = -120.0f;
    QElapsedTimer m_autoClock;
    bool m_deRequested = false;    // a run was asked for; sync the panel when it ends
    // last register values seen, so a change made by something other than a slider can be
    // told apart from a value still travelling back from the user's own change
    int m_lastR05 = -1;
    int m_lastR06 = -1;
    int m_lastR07 = -1;
    int m_lastR0c = -1;
    int m_lastR0d = -1;
    int m_lastR0e = -1;
    int m_lastR0f = -1;

	Ui::RTLSDRGui* ui;

    bool m_doApplySettings;
	bool m_forceSettings;
	RTLSDRSettings m_settings;
    QList<QString> m_settingsKeys;
    bool m_sampleRateMode; //!< true: device, false: base band sample rate update mode
	QTimer m_updateTimer;
	QTimer m_levelTimer;
	QElapsedTimer m_regReadbackClock;
	std::vector<int> m_gains;
	RTLSDRInput* m_sampleSource;
    int m_sampleRate;
    quint64 m_deviceCenterFrequency; //!< Center frequency in device
	MessageQueue m_inputMessageQueue;

	void displayGains();
    void displaySampleRate();
    void displayFcTooltip();
	void displaySettings();
	void displayReplayLength();
	void displayReplayOffset();
	void displayReplayStep();
	void sendSettings(int intervalMs = 100);
	void updateSampleRateAndFrequency();
	void updateFrequencyLimits();
    void blockApplySettings(bool block);
	bool handleMessage(const Message& message);
    void makeUIConnections() const;

private slots:
    void handleInputMessages();
	void on_centerFrequency_changed(quint64 value);
	void on_sampleRate_changed(quint64 value);
	void on_offsetTuning_toggled(bool checked);
    void on_rfBW_changed(quint64 value);
	void on_lowSampleRate_toggled(bool checked);
	void on_dcOffset_toggled(bool checked);
	void on_iqImbalance_toggled(bool checked);
	void on_decim_currentIndexChanged(int index);
	void on_fcPos_currentIndexChanged(int index);
	void on_ppm_valueChanged(int value);
	void on_gain_valueChanged(int value);
	void on_checkBox_stateChanged(int state);
    void on_agc_stateChanged(int state);
	void on_startStop_toggled(bool checked);
    void on_transverter_clicked();
    void on_sampleRateMode_toggled(bool checked);
    void on_biasT_stateChanged(int state);
	void on_replayOffset_valueChanged(int value);
	void on_replayNow_clicked();
	void on_replayPlus_clicked();
	void on_replayMinus_clicked();
	void on_replaySave_clicked();
	void on_replayLoop_toggled(bool checked);
    void openDeviceSettingsDialog(const QPoint& p);
	void updateHardware();
	void updateStatus();
	void updateLevel();
};

#endif // INCLUDE_RTLSDRGUI_H
