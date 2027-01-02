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

#ifndef INCLUDE_FEATURE_CELLULARGUI_H_
#define INCLUDE_FEATURE_CELLULARGUI_H_

#include <QDialog>
#include <QDateTime>
#include <QMap>
#include <QWidget>

#include <deque>
#include <map>
#include <vector>

#include "feature/featuregui.h"
#include "settings/rollupstate.h"
#include "util/messagequeue.h"

#include "cellular.h"
#include "cellularbandstrip.h"
#include "cellularsettings.h"
#include "cellularspeech.h"
#include "nmtphonebook.h"

class PluginAPI;
class FeatureUISet;
class Feature;
class ButtonSwitch;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableWidget;
class QToolButton;

class CellularChannelGrid;

// The settings of one network, edited as a copy: they are taken once, with OK. `others`: the
// channels of the other networks on the same devices, with their names.
class CellularNetworkDialog : public QDialog
{
    Q_OBJECT
public:
    CellularNetworkDialog(const CellularNetworkSettings& settings, const QMap<int, QString>& others, QWidget *parent = nullptr);

    void getSettings(CellularNetworkSettings& settings) const;
    // "10:cc, 18:tc:1"
    static QString carriersText(const std::vector<modemnmt::NmtCarrierConfig>& carriers);
    // span of a device set in Hz (where carriers go), false if it is not there or not of that direction
    static bool deviceSpan(int index, bool tx, double& low, double& high, double& centre, int& rate);
    // the downlink and uplink frequencies of a network's carriers, and half a channel; false without any
    static bool carrierFrequencies(const CellularNetworkSettings& n, std::vector<double>& downs, std::vector<double>& ups,
        double& half);
    // the device sets with a Cellular Rx (tx: Cellular Tx) channel, and the one chosen even if not
    static void fillDeviceSets(QComboBox *combo, bool tx, int chosen);

private:
    void fillCountries(const QString& selected);
    void onPlanChanged();
    void onGridChanged();
    void onTextChanged();
    void showBandwidth();
    bool ampsFamily() const;        // AMPS, TACS or JTACS
    modemamps::AmpsVariant ampsVariant() const;
    // AMPS shows its own fields, NMT its own (the rows of the other system are hidden)
    void showSystem();
    void showSidPlace();
    void showAmpsBandwidth();
    static QString spanRows(double downMin, double downMax, double upMin, double upMax, double span, int needed);
    QString describeDevice(const char *name, int index, bool tx, const std::vector<double>& frequencies, double half,
        double& suggested) const;
    void centreDevice(bool tx);

    CellularChannelGrid *m_grid;
    QFormLayout *m_form;
    QList<QWidget*> m_nmtRows;              // the fields only NMT has
    QList<QWidget*> m_ampsRows;             // and AMPS
    // A row that is not shown is taken out of the form and put back at its place: a hidden row
    // keeps its spacing in the form, and the rows of the other system left a gap.
    struct FormRow
    {
        QWidget *label = nullptr;
        int index = -1;                     // its row with all rows in the form
        bool in = true;
    };
    QMap<QWidget*, FormRow> m_formRows;     // the rows of one system, by their field
    void setRowShown(QWidget *field, bool shown);
    QSpinBox *m_sid;
    QLabel *m_sidPlace;
    QSpinBox *m_dcc;
    QComboBox *m_scc;
    QComboBox *m_ampsPower;
    QLabel *m_bandwidth;
    QLabel *m_legend;                       // the colours of the grid, of the types of the system
    QPushButton *m_centreRx;
    QPushButton *m_centreTx;
    double m_rxCentre = 0.0;                // the centre the check found for each device, 0: none needed
    double m_txCentre = 0.0;
    QLabel *m_carriersError;

    CellularNetworkSettings m_settings;
    // the channels of the other networks on the same devices: numbers of the system (NMT: and
    // country) the dialog opened with, shown only while that is chosen
    QMap<int, QString> m_others;
    QLineEdit *m_name;
    QCheckBox *m_enabled;
    QComboBox *m_system;
    QComboBox *m_country;
    QSpinBox *m_y1;
    QSpinBox *m_area;
    QSpinBox *m_areaNo;
    QComboBox *m_msPower;
    QLineEdit *m_carriers;
    QCheckBox *m_compandor;
    QCheckBox *m_callerId;
    QCheckBox *m_callWaiting;
    QCheckBox *m_clock;
    QLineEdit *m_smsc;
    QComboBox *m_smsCodepage;               // "vendor/model/codepage" of protocol nmt in the data
    QSpinBox *m_smsRetry;                   // s
    QSpinBox *m_smsKeep;                    // min
    int m_smsKeepS = 0;                     // the stored value, seconds, and the minutes shown for it
    int m_smsKeepShown = 0;
    QComboBox *m_rxDeviceSet;               // item data: the index of the device set
    QComboBox *m_txDeviceSet;
};

// The networks of the tester and what it sees: phones, a test bench for one phone, the log, the
// networks and their carriers, one tab each.
class CellularGUI : public FeatureGUI
{
    Q_OBJECT
public:
    static CellularGUI* create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature);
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
    explicit CellularGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent = nullptr);
    ~CellularGUI() override;

    struct LogLine
    {
        QString time;
        QDateTime when;         // the date and time of the table (as the decoders' tables)
        int network;            // 0: the controller
        QString text;
        int kind;               // Cellular::MsgReportLog::Kind
        int repeat = 1;         // the same line so many times in a row (folded: "... x3")
    };

    void buildUI();
    void fitHeight();
    void resizeEvent(QResizeEvent *event) override;
    QWidget *buildPhones();
    QWidget *buildTest();
    QWidget *buildLog();
    QWidget *buildNumbers();
    QWidget *buildNetworks();
    // Numbers: the dialplan of the network picked there
    CellularNetworkSettings *numbersNetwork();
    void showNumbers();
    void editRule(int row, bool add);   // add: a new rule after row (at the end if none)
    QWidget *buildCarriers();
    void displaySettings();
    void applySettings();
    bool handleMessage(const Message& message);
    void showStatus(const Cellular::MsgReportStatus& report);
    // the Mobiles table: the book and the phones the networks hear, one row per phone
    void showMobiles();
    int mobileRow(modemcellular::Standard system, const QString& number) const;
    void editMobile(modemcellular::Standard system, const QString& number);
    void addMobile();
    void forgetMobile(modemcellular::Standard system, const QString& number);
    // what the phone does now on the networks, and the network that heard it last
    // record: the phone's in the book, for when no network that runs heard it (its last sighting)
    // place: given, the network's name goes there (the Network column), not into line
    QString liveText(const QString& number, int& network, QColor& colour, QString& line,
        const modemnmt::NmtPhoneRecord *record = nullptr, QString *place = nullptr) const;
    modemcellular::Standard systemOf(int network) const;
    void showCarriers();
    void showSummary();
    void showNetworkStates();
    void showDeviceFit();
    void showTestPhone();
    void showSpeech();
    const CellularSpeechSeen *speechOf(const QString& number) const;
    void fillNetworkCombos();
    void addLog(int network, const QString& text, int kind);
    // a table of log lines (the Log tab's, the Call section's): columns, phone link, copy menu
    QTableWidget *makeLogTable(QWidget *parent);
    void appendLogRow(QTableWidget *table, const LogLine& line);
    void foldLogRow(QTableWidget *table, const LogLine& line);
    QString logChannel(int network, int channel, bool toPhone, QString *tip) const;
    void renderCallLog();
    bool logShown(const LogLine& line) const;
    void renderLog();
    QString networkName(int id) const;
    int selectedNetwork() const;
    bool editNetwork(int id);
    void requestAction(int network, const QString& number, int action, const QString& text, int value);
    void phoneMenu(const QPoint& pos);
    void openSettings();
    void openSip();
    void showSip();             // the SIP button: on or off, the connection's state in its tooltip

    Cellular *m_cellular;
    CellularSettings m_settings;
    RollupState m_rollupState;
    MessageQueue m_inputMessageQueue;
    bool m_doApplySettings;
    unsigned int m_tickCount;
    bool m_shownRunning = false;        // the state of the tester the header and the tabs show

    ButtonSwitch *m_startStop;
    QLabel *m_summary;
    QToolButton *m_sipButton;
    QString m_sipStatus;        // the connection's last state ("registered at ..."), from the log
    int m_sipHealth = 0;        // 0 off, 1 not confirmed, 2 working, 3 not working (the button's colour)
    int m_sipCalls = 0;         // the SIP calls up
    QTabWidget *m_tabs;
    // Mobiles
    QTableWidget *m_phones = nullptr;
    static constexpr int kNarrowWidth = 520;    // below it the Mobiles tab is one column
    modemnmt::NmtPhoneBook m_book;              // a copy of the feature's, for presets and the table
    QMap<QString, CellularSpeechSeen> m_speech; // the call meters, by number: the last report of its call
    // the Call section: the followed call drawn large, its phone's radio line and log
    CellularCallPanel *m_callPanel;
    QTableWidget *m_callLog;                // the Log tab's lines of the followed phone and its channel
    bool m_callLastIsLast = false;          // its last row is the last line of the log (folds with it)
    QToolButton *m_callListen;              // listening in on the followed call
    QString m_callNumber;                   // the phone of the followed call
    int m_callChannel = 0;
    int m_callNetwork = 0;
    bool callLine(int network, const QString& text) const;
    QString radioOf(const QString& number) const;     // its Mobiles state, two lines
    // Console
    QWidget *m_consolePage;
    QLabel *m_consoleRadio;
    void showConsoleRadio();
    QWidget *buildConsole();
    void showConsole();
    void consoleKey(QChar key);
    QString consoleTarget() const;
    int networkOfPhone(const QString& number) const;
    QToolButton *codepageTableButton(QWidget *parent, QLineEdit *field, const std::function<int()>& network);
    struct ConsoleView                      // the console's last report
    {
        int m_state = 0;                    // Cellular::MsgReportConsole::State
        int m_network = 0;
        QString m_peer;
        QDateTime m_since;
        QString m_keys;
    };
    ConsoleView m_consoleReport;
    QLabel *m_consoleBell;
    QLabel *m_consoleState;
    QLabel *m_consoleKeys;
    QLineEdit *m_consoleNumber;
    QToolButton *m_consoleCall;             // call, or answer the call that rings
    QToolButton *m_consoleHangUp;
    QToolButton *m_consoleFlash;
    QToolButton *m_consoleSpeakerMute;      // right click: the output device
    ButtonSwitch *m_consoleMicOn;           // right click: the input device
    void consoleDevice(const QPoint& p, bool input);
    QLineEdit *m_consoleSms;
    QWidget *m_consoleInCall;
    QComboBox *m_consoleChannel;
    QComboBox *m_consolePower;
    QWidget *m_consoleSmsRow;               // SMS: NMT only (greyed for an AMPS phone)
    QWidget *m_consoleMwiNmt;               // messages waiting: the NMT indicators, or
    QWidget *m_consoleMwiAmps;              // the AMPS count, in the same place
    QSpinBox *m_consoleMwiCount;
    QLineEdit *m_consoleOwn;
    QSpinBox *m_consoleVolume;
    QSpinBox *m_consoleGain;
    ButtonSwitch *m_consoleAuto;
    // Test
    QComboBox *m_testNetwork;
    QComboBox *m_testPhone;
    QLabel *m_testState;
    QLineEdit *m_smsText;
    QLineEdit *m_flashInfoText = nullptr;   // AMPS: the call waiting info
    QComboBox *m_powerLevel;
    QComboBox *m_moveChannel;               // "any free" (0) and the network's voice channels
    QPushButton *m_testRelease;
    QPushButton *m_testPower;
    QPushButton *m_testMove;
    // the rows of one system (fields of m_testForm; their labels go with them), and the AMPS
    // message waiting
    QFormLayout *m_testForm = nullptr;
    QList<QWidget*> m_testNmtRows;
    QList<QWidget*> m_testAmpsRows;
    QSpinBox *m_ampsMwiCount = nullptr;
    bool isAmpsNetwork(int network) const;
    // the power levels of a system in a call (AMPS 0..7, NMT high/medium/low), and a box filled with them
    static QList<QPair<QString, int>> powerLevelList(bool amps);
    static void powerLevels(QComboBox *box, bool amps);
    void showTestSystem();
    // the voice channels of a network in a list: "any free" (0), then each by its number
    void voiceChannels(QComboBox *box, int network) const;
    // Log
    QComboBox *m_logNetwork;
    QComboBox *m_consoleNetwork;            // the network the console calls on, 0: by the number
    QToolButton *m_logKinds;                // a menu with a tick per kind
    unsigned m_logKindMask = 0x3ff;         // bit k: kind k shown (all)
    QLineEdit *m_logText;
    QTableWidget *m_log;
    ButtonSwitch *m_logEnable;
    QToolButton *m_logFilename;
    std::deque<LogLine> m_logLines;
    // Numbers
    QComboBox *m_numbersNetwork;            // item data: the network id
    QSpinBox *m_callLimit;
    QTableWidget *m_rules;
    QLineEdit *m_testCaller;
    QLineEdit *m_testDialled;
    QPlainTextEdit *m_testResult;
    // Networks
    QLabel *m_deviceFit = nullptr;          // whether each device takes the carriers of all networks on it
    QPushButton *m_centreAll = nullptr;
    std::map<int, double> m_fitCentres;     // device set index: the centre that takes them all
    QTableWidget *m_networks;
    // Carriers
    CellularBandStrip *m_strip;
    QTableWidget *m_carriers;

    // the last report of each network
    struct NetworkStatus
    {
        bool onAir = false;
        int registered = 0;
        int calls = 0;
        QString summary;
        QList<Cellular::MsgReportStatus::Carrier> carriers;
        QList<Cellular::MsgReportStatus::Phone> phones;
    };
    QMap<int, NetworkStatus> m_status;

    static const int m_maxLogLines = 5000;

private Q_SLOTS:
    void handleInputMessages();
    void onWidgetRolled(QWidget* widget, bool rollDown);
    void onStartStop(bool checked);
    void tick();
};

#endif // INCLUDE_FEATURE_CELLULARGUI_H_
