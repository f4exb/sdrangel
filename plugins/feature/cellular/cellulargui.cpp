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

#include <algorithm>
#include <bitset>
#include <cmath>

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <functional>

#include <QFormLayout>
#include <QGridLayout>
#include <QGuiApplication>
#include <QScreen>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include "audio/audiodeviceinfo.h"
#include "channel/channelwebapiutils.h"
#include "device/deviceapi.h"
#include "device/deviceset.h"
#include "dsp/devicesamplesink.h"
#include "dsp/devicesamplesource.h"
#include "feature/featureuiset.h"
#include "audio/audiodevicemanager.h"
#include "dsp/dspengine.h"
#include "gui/audioselectdialog.h"
#include "gui/buttonswitch.h"
#include "gui/crightclickenabler.h"
#include "gui/dialogpositioner.h"
#include "gui/flowlayout.h"
#include "gui/pagingcodepagetable.h"
#include "gui/rollupcontents.h"
#include "maincore.h"

#include "ampsesn.h"
#include "ampsstations.h"
#include "nmtplan.h"

#include "cellularbook.h"
#include "cellularchannelgrid.h"
#include "cellularcolumns.h"
#include "cellulardialplan.h"
#include "cellulargui.h"
#include "cellularsmstext.h"
#include "cellularmobiles.h"
#include "cellularsip.h"

const int CellularGUI::m_maxLogLines;

namespace
{

enum MobileColumn
{
    MobileName,         // two lines: the state dot, name and number; the chips
    MobileNetwork,      // the network that hears it now (and the others that know it), else the one that heard it last
    MobileState,      // two lines: what it does now; where and how it was heard
    MobileSpeech,       // two lines: the call meters, from the phone and to the phone
    MobileColCount
};

// the tabs in their order
enum Tab
{
    TabMobiles,
    TabConsole,
    TabNumbers,
    TabTest,
    TabLog,
    TabNetworks,
    TabCarriers
};

enum NetworkColumn
{
    NetOn,
    NetName,
    NetSystem,
    NetCountry,
    NetY1,
    NetArea,
    NetCarriers,
    NetDevices,         // R0 / T1: the device sets of the receiver and the transmitter
    NetColCount
};

// the columns of the log
enum LogColumn
{
    LogDate,
    LogTime,
    LogNetwork,
    LogKind,
    LogPhone,           // the phone the line is about
    LogChannel,         // of a frame: its channel by the standard's name and direction ("FOCC 353", "10 MS→MTX")
    LogMessage,         // of a frame: the name of the message, order or frame
    LogText,            // what happened; of a frame its fields
    LogColumns
};

enum CarrierColumn
{
    CarNetwork,
    CarChannel,
    CarType,
    CarDownlink,
    CarUplink,
    CarState,
    CarRxLevel,
    CarTxFill,
    CarUnderruns,
    CarPhone,
    CarColCount
};

// Tables that fit a small screen: they shrink, scroll and do not need much height.
QTableWidget *makeTable(QWidget *parent, const QStringList& headers)
{
    QTableWidget *table = new QTableWidget(0, headers.size(), parent);

    table->setHorizontalHeaderLabels(headers);
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->setMinimumHeight(60);
    table->setMinimumWidth(0);
    return table;
}

// right click on a cell: Copy its text, as SDRangel's tables do
void copyMenu(QTableWidget *table)
{
    table->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(table, &QTableWidget::customContextMenuRequested, table, [table](const QPoint& pos) {
        const QTableWidgetItem *item = table->itemAt(pos);
        if (!item || item->text().isEmpty()) {
            return;
        }
        QMenu *menu = new QMenu(table);
        QObject::connect(menu, &QMenu::aboutToHide, menu, &QMenu::deleteLater);
        const QString text = item->text();
        menu->addAction("Copy", menu, [text]() { QGuiApplication::clipboard()->setText(text); });
        menu->popup(table->viewport()->mapToGlobal(pos));
    });
}

QString logFileTip(const QString& filename)
{
    return QString("Set the .csv file to log into (appended to): %1").arg(filename);
}

QToolButton *iconButton(QWidget *parent, const QString& icon, const QString& tip)
{
    QToolButton *button = new QToolButton(parent);

    button->setIcon(QIcon(icon));
    button->setToolTip(tip);
    return button;
}

// The indicators of frame 5c "Message(s) waiting" (NMT Doc 450-1 4.3.3.11: F1F2F3 bits i1..i5), as the
// standard names them; sent in "Clearing sequences with message indicators" (4.4.1.16).
struct Indicator { const char *name; int flag; };
const Indicator kIndicators[] = {{"SMS message", 0x01}, {"Voice mail", 0x02}, {"Fax", 0x04}, {"E-mail", 0x08}, {"Data", 0x10},
                                 {"Spare", 0x20}};    // i6 "(spare)": what a phone does with it is for a test
const char *const kIndicatorTip = "Messages waiting (frame 5c, NMT Doc 450-1 4.3.3.11), sent as one message with "
    "the indicators ticked, in the clearing of a call (4.4.1.16). Grey, not ticked: \"carries no information on the "
    "corresponding indicator setting (does not reset the indicator)\". The network only switches indicators on; "
    "the phone switches them off. An idle phone gets it in a short call without ringing, a phone in a "
    "conversation at once, a busy phone when it is free";

// The indicators as a line of boxes and the send button; send gets the bits ticked (none: nothing sent).
QWidget *indicatorRow(QWidget *parent, const std::function<void(int)>& send)
{
    // three boxes a line: the row fits a narrow window (360 px)
    QWidget *row = new QWidget(parent);
    QGridLayout *layout = new QGridLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setHorizontalSpacing(6);
    layout->setVerticalSpacing(1);
    QList<QCheckBox*> boxes;
    for (const Indicator& i : kIndicators)
    {
        // grey: not changed; ticked: switched on (never "switched off": the network cannot)
        QCheckBox *box = new QCheckBox(i.name, row);
        box->setProperty("flag", i.flag);
        box->setToolTip(kIndicatorTip);
        box->setStyleSheet("QCheckBox:!checked { color: gray; } QCheckBox:disabled { color: rgb(90,90,90); }");
        layout->addWidget(box, boxes.size() / 3, boxes.size() % 3);
        boxes.append(box);
    }
    QToolButton *button = new QToolButton(row);
    button->setIcon(QIcon(":/bell_gradient.png"));
    button->setToolTip(QString("Send the indicators ticked. ") + kIndicatorTip);
    layout->addWidget(button, 0, 3, 2, 1, Qt::AlignVCenter);
    layout->setColumnStretch(4, 1);
    QObject::connect(button, &QToolButton::clicked, row, [boxes, send]() {
        int flags = 0;
        for (const QCheckBox *box : boxes) {
            flags |= box->isChecked() ? box->property("flag").toInt() : 0;
        }
        if (flags) {
            send(flags);
        }
    });
    return row;
}

// A row of controls that wraps when the window is narrow.
QWidget *flowRow(QWidget *parent, const QList<QWidget*>& widgets)
{
    QWidget *row = new QWidget(parent);
    FlowLayout *flow = new FlowLayout(row, 0, 3, 3);

    for (QWidget *w : widgets)
    {
        w->setParent(row);
        flow->addWidget(w);
    }
    return row;
}

// A device set of a network as the lists of the dialog show it: "R0 TestSource 835.725 MHz",
// or why it cannot serve
QString deviceSetText(int index, bool tx)
{
    QString error;
    const std::vector<DeviceSet*>& sets = MainCore::instance()->getDeviceSets();

    if (index < 0 || index >= static_cast<int>(sets.size()) || !sets[index] || !sets[index]->m_deviceAPI
        || !Cellular::findRadio(index, tx, error))
    {
        return QString("%1%2: %3").arg(tx ? "T" : "R").arg(index).arg(error.isEmpty() ? QString("no such device set") : error);
    }
    DeviceAPI *api = sets[index]->m_deviceAPI;
    const double centre = tx ? (api->getSampleSink() ? api->getSampleSink()->getCenterFrequency() : 0.0)
        : (api->getSampleSource() ? api->getSampleSource()->getCenterFrequency() : 0.0);
    return QString("%1%2 %3 %4 MHz").arg(tx ? "T" : "R").arg(index).arg(api->getHardwareId()).arg(centre / 1e6, 0, 'f', 3);
}

void setCell(QTableWidget *table, int row, int col, const QString& text)
{
    QTableWidgetItem *item = table->item(row, col);

    if (!item)
    {
        item = new QTableWidgetItem();
        table->setItem(row, col, item);
    }
    if (item->text() != text) {
        item->setText(text);
    }
}

} // namespace

// ---- the settings of one network ----

CellularNetworkDialog::CellularNetworkDialog(const CellularNetworkSettings& settings, const QMap<int, QString>& others, QWidget *parent) :
    QDialog(parent),
    m_settings(settings)
{
    setWindowTitle(QString("Network %1").arg(settings.m_name));
    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(3, 3, 3, 3);
    // the form scrolls on a small screen
    QScrollArea *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    QWidget *page = new QWidget(scroll);
    QFormLayout *form = new QFormLayout(page);
    m_form = form;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setContentsMargins(0, 0, 0, 0);
    scroll->setWidget(page);
    layout->addWidget(scroll);

    m_name = new QLineEdit(page);
    m_name->setToolTip("Name of the network, in the lists of the tester");
    form->addRow("Name", m_name);
    m_enabled = new QCheckBox("On the air while the tester runs", page);
    form->addRow(m_enabled);
    m_system = new QComboBox(page);
    for (int system = CellularNetworkSettings::SystemNmt450; system <= CellularNetworkSettings::SystemJtacs; system++) {
        m_system->addItem(CellularNetworkSettings::systemName(system));
    }
    form->addRow("System", m_system);
    // AMPS: the system identification, the colour codes, the power of the phones
    m_sid = new QSpinBox(page);
    m_sid->setRange(0, 32767);
    m_sid->setToolTip("The system identification SID (TACS, JTACS: area identification AID) of the network; the phone "
        "shows home or roaming by it. TACS and JTACS 0: the default (TACS band A 2051, band B 3600 by the control channel, JTACS 1)");
    form->addRow("SID", m_sid);
    // AMPS: the system of the SID and the places it was assigned to
    m_sidPlace = new QLabel(page);
    m_sidPlace->setWordWrap(true);
    // two lines always: the dialog does not change its size while the SID is stepped
    m_sidPlace->setFixedHeight(2 * m_sidPlace->fontMetrics().lineSpacing() + 2);
    m_sidPlace->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_sidPlace->setToolTip("AMPS: an odd SID is of system A, an even one of system B (TIA/EIA-553-A); the places "
        "this SID was assigned to. A phone whose home SID this is shows no roaming");
    form->addRow("", m_sidPlace);
    connect(m_sid, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() { showSidPlace(); });
    m_dcc = new QSpinBox(page);
    m_dcc->setRange(0, 3);
    m_dcc->setToolTip("Digital colour code 0..3 of the control channel: every phone sends it back when it registers or calls, "
        "and only accesses with this code are taken (a phone of another network, or its image in the receiver, is ignored). "
        "Any value works with any phone; networks that hear each other (on one receiver, or neighbours) need different codes. "
        "Independent of SAT: any combination. The A presets have 0, the B presets 1");
    form->addRow("DCC", m_dcc);
    m_scc = new QComboBox(page);
    m_scc->addItem("0 (5970 Hz)", 0);
    m_scc->addItem("1 (6000 Hz)", 1);
    m_scc->addItem("2 (6030 Hz)", 2);
    m_scc->setToolTip("Supervisory audio tone of the voice channels, 5970, 6000 or 6030 Hz: the phone sends it back for the "
        "whole call; only this tone confirms that the phone is on this network's channel, and its loss for 5 s ends the call. "
        "Normally the same on all voice channels of a network (a carrier may give its own: 356:vc:1). Any value works with any "
        "phone; networks that hear each other need different tones. Independent of DCC. The A presets have 0, the B presets 1");
    form->addRow("SAT", m_scc);
    m_ampsPower = new QComboBox(page);
    for (int level = 0; level <= 7; level++) {
        m_ampsPower->addItem(level == 0 ? QString("0 (highest)") : level == 7 ? QString("7 (lowest)") : QString::number(level), level);
    }
    m_ampsPower->setToolTip("The power level the phones send with 0..7, 4 dB apart, 0 the strongest");
    form->addRow("Phone power", m_ampsPower);
    m_ampsRows = {m_sid, m_sidPlace, m_dcc, m_scc, m_ampsPower};
    m_country = new QComboBox(page);
    m_country->setToolTip("The frequency plan of the country (the channel numbers, the country digit of the traffic area)");
    form->addRow("Country", m_country);
    m_y1 = new QSpinBox(page);
    m_y1->setRange(-1, 15);
    m_y1->setSpecialValueText("country");
    m_y1->setToolTip("Country digit Y1 of the traffic area. country: the one of the country (DK 5, SE 6, NO 7, FI 8 ...). "
        "0..15 (NMT-900 0..7) makes a test network: a phone only takes calling channels with the Y1 of its country selector, "
        "so networks with different Y1 show which one the phone is set to");
    form->addRow("Country digit Y1", m_y1);
    m_area = new QSpinBox(page);
    m_area->setRange(0, 15);
    m_area->setToolTip("Traffic area within the country (the second digit Y2): phones of a network with another area see a new "
        "network and register again. The phones send the traffic area back in their seizures, and one of another area is not "
        "taken: a different area keeps two networks apart");
    form->addRow("Traffic area", m_area);
    m_areaNo = new QSpinBox(page);
    m_areaNo->setRange(0, 4);
    m_areaNo->setSpecialValueText("none");
    m_areaNo->setToolTip("Area number 1..4 (the phones stay in their area), none: every phone is taken");
    form->addRow("Area number", m_areaNo);
    m_msPower = new QComboBox(page);
    m_msPower->addItem("3 high (15 W, handheld 7 W)", 3);
    m_msPower->addItem("2 medium (10 dB less)", 2);
    m_msPower->addItem("1 low (20 dB less)", 1);
    m_msPower->addItem("0 low (20 dB less)", 0);
    m_msPower->setToolTip("The highest power level the phones may send with, in the power bits of every frame "
        "(NMT Doc 450-3 5.7.1). A phone that receives the network strongly in a "
        "call goes lower by itself; the Test tab can order another level in a call");
    form->addRow("Phone power (max)", m_msPower);
    // the channels: the plan of the country as a grid, the same as text below it
    m_grid = new CellularChannelGrid(page);
    m_grid->setMinimumHeight(170);
    m_others = others;
    form->addRow(new QLabel("Carriers", page));
    form->addRow(m_grid);
    m_legend = new QLabel(page);
    m_legend->setTextFormat(Qt::RichText);
    m_legend->setWordWrap(true);
    form->addRow(m_legend);
    m_bandwidth = new QLabel(page);
    m_bandwidth->setWordWrap(true);
    m_bandwidth->setTextFormat(Qt::RichText);
    form->addRow(m_bandwidth);
    m_carriers = new QLineEdit(page);
    m_carriers->setToolTip("The same channels as text: channel:type[:supervisory], comma separated. Types: cc (calling), "
        "tc (traffic), cctc (both), actc, cca, ccb (NMT-900), test. Supervisory tone 1..4 (3955, 3985, 4015, 4045 Hz; 0 none) "
        "on every traffic channel, or on none for 1..4 in turn: the phone loops it back in a call, and only that tone keeps the "
        "call. A nearby network on the same channel numbers needs another tone (NMT Doc 450-1). Example: 1:cctc:1, 5:tc:2, 6:tc:3");
    form->addRow(m_carriers);
    m_carriersError = new QLabel(page);
    m_carriersError->setWordWrap(true);
    m_carriersError->setStyleSheet("color: #ff6060;");
    m_carriersError->hide();
    form->addRow(m_carriersError);
    m_compandor = new QCheckBox("Compandor on speech", page);
    form->addRow(m_compandor);
    m_callerId = new QCheckBox("Send the number of the caller", page);
    form->addRow(m_callerId);
    m_callWaiting = new QCheckBox("Call waiting", page);
    m_callWaiting->setToolTip("A call to a phone in a call waits instead of busy: the caller hears ringback, the phone "
        "the call waiting tone (AMPS also shows the caller), for 30 s. AMPS: a flash takes it and holds the current call, "
        "again swaps. NMT: in the call a digit and Send: 2 (or Send alone) holds and takes it, again swaps; 1 ends the "
        "current call and takes it; 0 refuses it. Hanging up with a call held or waiting, the phone is called again for it");
    form->addRow(m_callWaiting);
    m_clock = new QCheckBox("Send the time of day", page);
    form->addRow(m_clock);
    m_nmtRows = {m_country, m_y1, m_area, m_areaNo, m_msPower, m_compandor, m_clock};
    m_smsc = new QLineEdit(page);
    m_smsc->setToolTip("The number the phones send short messages to; empty: no short messages from the phones");
    form->addRow("SMS centre", m_smsc);
    m_smsCodepage = new QComboBox(page);
    for (const RadioPagingCharset::Codepage *c : RadioPagingCharset::codepages("nmt")) {
        m_smsCodepage->addItem(QString::fromUtf8(c->m_label), CellularSmsText::keyText(c->key()));
    }
    m_smsCodepage->setToolTip("The character set of the short messages to the phones (NMT Doc 450-3 Annex 24 4.3): the GSM "
        "default alphabet, or an NMT Character Set for the letters it has (8-bit, its DCS). A character without a code "
        "refuses the message. Received messages are shown with the set their DCS names");
    form->addRow("SMS codepage", m_smsCodepage);
    m_smsRetry = new QSpinBox(page);
    m_smsRetry->setRange(5, 3600);
    m_smsRetry->setSuffix(" s");
    m_smsRetry->setToolTip("A short message the phone did not take (no answer to the page, no channel, not acknowledged, "
        "its memory full) is tried again after so long; a busy phone in 5 s, a phone heard again or saying it has room at once");
    form->addRow("SMS retry every", m_smsRetry);
    m_smsKeep = new QSpinBox(page);
    m_smsKeep->setRange(1, 7 * 24 * 60);
    m_smsKeep->setSuffix(" min");
    m_smsKeep->setToolTip("How long a short message stays in the queue (its time to live), then it is dropped");
    form->addRow("SMS kept for", m_smsKeep);
    m_nmtRows.append({m_smsc, m_smsCodepage, m_smsRetry, m_smsKeep});
    m_rxDeviceSet = new QComboBox(page);
    m_rxDeviceSet->setToolTip("The receiving device set with the Cellular Rx channel that receives the phones; networks may share it");
    m_centreRx = new QPushButton("Centre", page);
    m_centreRx->setToolTip("Tune the receiving device so that it takes all the carriers (the dialog stays open)");
    form->addRow("Receiver device set", flowRow(page, {m_rxDeviceSet, m_centreRx}));
    m_txDeviceSet = new QComboBox(page);
    m_txDeviceSet->setToolTip("The transmitting device set with the Cellular Tx channel that transmits the base station; networks may share it");
    m_centreTx = new QPushButton("Centre", page);
    m_centreTx->setToolTip("Tune the transmitting device so that it takes all the carriers (the dialog stays open)");
    form->addRow("Transmitter device set", flowRow(page, {m_txDeviceSet, m_centreTx}));
    connect(m_centreRx, &QPushButton::clicked, this, [this]() { centreDevice(false); });
    connect(m_centreTx, &QPushButton::clicked, this, [this]() { centreDevice(true); });

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_name->setText(settings.m_name);
    m_enabled->setChecked(settings.m_enabled);
    m_system->setCurrentIndex(std::max(0, std::min(static_cast<int>(CellularNetworkSettings::SystemJtacs), settings.m_system)));
    fillCountries(settings.m_country);
    m_sid->setValue(settings.m_sid);
    m_dcc->setValue(settings.m_dcc);
    m_scc->setCurrentIndex(std::max(0, std::min(2, settings.m_scc)));
    m_ampsPower->setCurrentIndex(std::max(0, std::min(7, settings.m_ampsPower)));
    m_y1->setValue(settings.m_y1);
    m_area->setValue(settings.m_area);
    m_areaNo->setValue(settings.m_areaNo);
    m_msPower->setCurrentIndex(std::max(0, m_msPower->findData(settings.m_msPower)));
    m_carriers->setText(settings.m_carriers);
    m_compandor->setChecked(settings.m_compandor);
    m_callerId->setChecked(settings.m_sendCallerId);
    m_callWaiting->setChecked(settings.m_callWaiting);
    m_clock->setChecked(settings.m_sendClock);
    m_smsc->setText(settings.m_smscNumber);
    {
        const QString key = CellularSmsText::keyText(CellularSmsText::codepage(CellularSmsText::keyOf(settings.m_smsCodepage)).key());
        m_smsCodepage->setCurrentIndex(std::max(0, m_smsCodepage->findData(key)));
    }
    m_smsRetry->setValue(settings.m_smsRetryS);
    m_smsKeep->setValue(std::max(1, (settings.m_smsKeepS + 59) / 60));
    // what was shown goes back as it was (seconds) unless it is changed
    m_smsKeepS = settings.m_smsKeepS;
    m_smsKeepShown = m_smsKeep->value();
    fillDeviceSets(m_rxDeviceSet, false, settings.m_rxDeviceSetIndex);
    fillDeviceSets(m_txDeviceSet, true, settings.m_txDeviceSetIndex);
    showSystem();
    onPlanChanged();
    onTextChanged();

    // room for the grid, but not more than the screen
    QSize size(400, 700);
    if (const QScreen *screen = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
        size = size.boundedTo(screen->availableGeometry().size());
    }
    resize(size);

    connect(m_system, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        if (ampsFamily())
        {
            // carriers of NMT, or of another plan, do not fit: the default AMPS or TACS layout
            const modemamps::AmpsVariant variant = ampsVariant();
            std::vector<modemamps::AmpsCarrierConfig> c;
            QString error;
            bool fits = CellularNetworkSettings::parseAmpsCarriers(m_carriers->text(), 0, c, error);
            for (const modemamps::AmpsCarrierConfig& carrier : c)
            {
                for (const modemamps::AmpsPlanIssue& issue : modemamps::ampsCheckCarrier(variant, carrier.channel, carrier.type)) {
                    fits = fits && !issue.error;
                }
            }
            if (!fits) {
                m_carriers->setText(CellularNetworkSettings::defaultCarriers(m_system->currentIndex()));
            }
        }
        else
        {
            std::vector<modemnmt::NmtCarrierConfig> c;
            QString error;
            if (!CellularNetworkSettings::parseCarriers(m_carriers->text(), c, error)) {
                m_carriers->setText("1:cctc, 5:tc");
            }
            fillCountries(m_country->currentData().toString());
        }
        showSystem();
        onPlanChanged();
        onTextChanged();
    });
    // another country: Y1 follows it (a test value was for the country before)
    connect(m_country, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { m_y1->setValue(-1); });
    connect(m_country, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CellularNetworkDialog::onPlanChanged);
    connect(m_rxDeviceSet, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CellularNetworkDialog::onPlanChanged);
    connect(m_txDeviceSet, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CellularNetworkDialog::onPlanChanged);
    connect(m_grid, &CellularChannelGrid::changed, this, &CellularNetworkDialog::onGridChanged);
    connect(m_carriers, &QLineEdit::editingFinished, this, &CellularNetworkDialog::onTextChanged);
}

QString CellularNetworkDialog::carriersText(const std::vector<modemnmt::NmtCarrierConfig>& carriers)
{
    using T = modemnmt::ChannelType;
    QStringList items;

    for (const modemnmt::NmtCarrierConfig& c : carriers)
    {
        QString type;
        switch (c.type)
        {
        case T::Cc: type = "cc"; break;
        case T::Cca: type = "cca"; break;
        case T::Ccb: type = "ccb"; break;
        case T::Tc: type = "tc"; break;
        case T::AcTc: type = "actc"; break;
        case T::CcTc: type = "cctc"; break;
        case T::Test: type = "test"; break;
        }
        // tone: 1..4 given, -1 none (written 0), 0 auto (not written)
        items.append(c.supervisory != 0 ? QString("%1:%2:%3").arg(c.channel).arg(type).arg(std::max(c.supervisory, 0))
            : QString("%1:%2").arg(c.channel).arg(type));
    }
    return items.join(", ");
}

bool CellularNetworkDialog::ampsFamily() const
{
    CellularNetworkSettings n;
    n.m_system = m_system->currentIndex();
    return n.isAmpsFamily();
}

modemamps::AmpsVariant CellularNetworkDialog::ampsVariant() const
{
    CellularNetworkSettings n;
    n.m_system = m_system->currentIndex();
    return n.ampsVariant();
}

void CellularNetworkDialog::showSidPlace()
{
    QString text;

    if (ampsFamily() && ampsVariant() == modemamps::AmpsVariant::Amps)
    {
        const int sid = m_sid->value();
        const char system = modemamps::ampsSidSystem(sid);

        if (system)
        {
            text = QString("System %1").arg(system);
            const QString places = QString::fromStdString(modemamps::ampsSidPlaces(sid));
            if (!places.isEmpty()) {
                text += QString(": %1").arg(places);
            }
        }
    }
    m_sidPlace->setText(text);
    // the whole text also where two lines cut it (a narrow window)
    m_sidPlace->setToolTip(QString("%1%2AMPS: an odd SID is of system A, an even one of system B (TIA/EIA-553-A); the "
        "places this SID was assigned to. A phone whose home SID this is shows no roaming")
        .arg(text).arg(text.isEmpty() ? "" : "\n\n"));
    // the row stays for AMPS, also for a SID without places: the dialog keeps its size
    setRowShown(m_sidPlace, ampsFamily() && ampsVariant() == modemamps::AmpsVariant::Amps);
}

void CellularNetworkDialog::setRowShown(QWidget *field, bool shown)
{
    const auto it = m_formRows.find(field);

    if (it == m_formRows.end() || it->index < 0)    // not a row of its own
    {
        field->setVisible(shown);
        return;
    }
    if (it->in == shown) {
        return;
    }
    if (shown)
    {
        int at = it->index;
        for (const FormRow& other : m_formRows) {
            at -= (!other.in && other.index >= 0 && other.index < it->index) ? 1 : 0;
        }
        if (it->label) {
            m_form->insertRow(at, it->label, field);
        } else {
            m_form->insertRow(at, field);
        }
    }
    else
    {
        const QFormLayout::TakeRowResult taken = m_form->takeRow(field);
        delete taken.labelItem;
        delete taken.fieldItem;
    }
    it->in = shown;
    field->setVisible(shown);
    if (it->label) {
        it->label->setVisible(shown);
    }
}

void CellularNetworkDialog::showSystem()
{
    const bool isAmps = ampsFamily();
    const modemamps::AmpsVariant variant = ampsVariant();

    // AMPS sends SID 0 as it is; TACS and JTACS take a default for 0
    m_sid->setSpecialValueText(variant == modemamps::AmpsVariant::Tacs ? "default (band A 2051, band B 3600)"
        : variant == modemamps::AmpsVariant::Jtacs ? "default (1)" : "");
    m_ampsPower->setToolTip(variant == modemamps::AmpsVariant::Amps
        ? "The power level the phones send with 0..7, 4 dB apart, 0 the strongest"
        : "The power level the phones send with 0..7, 0 the strongest (the steps of TACS not checked against its standard)");

    if (m_formRows.isEmpty())
    {
        // the first time all rows are in the form: their places
        for (QWidget *w : m_nmtRows + m_ampsRows)
        {
            FormRow row;
            QFormLayout::ItemRole role;
            m_form->getWidgetPosition(w, &row.index, &role);
            row.label = m_form->labelForField(w);
            m_formRows.insert(w, row);
        }
    }
    for (QWidget *w : m_nmtRows) {
        setRowShown(w, !isAmps);
    }
    for (QWidget *w : m_ampsRows) {
        setRowShown(w, isAmps);
    }
    if (QLabel *label = qobject_cast<QLabel*>(m_formRows.value(m_sid).label)) {
        label->setText(variant == modemamps::AmpsVariant::Amps ? "SID" : "AID");
    }
    showSidPlace();
    // the grid and its legend: the types of the system
    static const QString others = "<span style=\"background-color:#4a4a4a;\">&nbsp;other network&nbsp;</span> "
        "<span style=\"background-color:#1c1c1c; color:#777777;\">&nbsp;outside the devices&nbsp;</span>";
    m_legend->setText(isAmps
        ? QString("<span style=\"background-color:#c07a1a;\">&nbsp;CC/PC&nbsp;</span> "
            "<span style=\"background-color:#2f6db3;\">&nbsp;VC&nbsp;</span> "
            "<span style=\"background-color:#7a4fb3;\">&nbsp;CC/PC/VC&nbsp;</span> ") + others
        : QString("<span style=\"background-color:#c07a1a;\">&nbsp;CC&nbsp;</span> "
            "<span style=\"background-color:#2f6db3;\">&nbsp;TC&nbsp;</span> "
            "<span style=\"background-color:#7a4fb3;\">&nbsp;CC/TC&nbsp;</span> ") + others);
    m_grid->setToolTip(isAmps
        ? QString("The channels of the system by band and its dedicated control channels %1, by frequency (each row starts "
            "at the downlink frequency on its left). Click: free, CC/PC, VC, CC/PC/VC; right click: any type and the SAT "
            "colour code of a voice channel. Grey: used by another network on the same devices; dark: outside the span "
            "of the devices").arg(QString::fromStdString(modemamps::ampsControlChannels(variant)))
        : QString("The channels of the country plan by frequency (each row starts at the downlink frequency on its left). "
            "Click: free, CC, TC, CC/TC; right click: any type and the supervisory tone of a traffic channel. "
            "Grey: used by another network on the same devices; dark: outside the span of the devices"));
    const QString example = variant == modemamps::AmpsVariant::Tacs ? "43:cc, 46:vc, 49:vc; one carrier: 43:ccvc"
        : variant == modemamps::AmpsVariant::Jtacs ? "456:cc, 458:vc, 460:vc; one carrier: 456:ccvc"
        : "353:cc, 356:vc, 359:vc; one carrier: 353:ccvc";
    m_carriers->setToolTip(isAmps
        ? QString("The channels as text: channel:type[:sat], comma separated. Types: cc (control and paging, %1), vc (voice), "
          "ccvc (control and paging, and the voice channel of a call when no vc is free: one transceiver; some phones may "
          "reject it). The SAT colour code 0..2 of a voice channel, if not the network's. Example: %2")
          .arg(QString::fromStdString(modemamps::ampsControlChannels(variant))).arg(example)
        : "The same channels as text: channel:type[:supervisory], comma separated. Types: cc (calling), "
          "tc (traffic), cctc (both), actc, cca, ccb (NMT-900), test. Supervisory tone 1..4 (0 none) on every traffic channel, "
          "or on none for 1..4 in turn. Example: 1:cctc:1, 5:tc:2, 6:tc:3");
}

// the plan of the country, the spans of the devices
void CellularNetworkDialog::onPlanChanged()
{
    double downLow = 0.0, downHigh = 0.0, upLow = 0.0, upHigh = 0.0, centre = 0.0;
    int rate = 0;

    if (!deviceSpan(m_txDeviceSet->currentData().toInt(), true, downLow, downHigh, centre, rate)) {
        downLow = downHigh = 0.0;
    }
    if (!deviceSpan(m_rxDeviceSet->currentData().toInt(), false, upLow, upHigh, centre, rate)) {
        upLow = upHigh = 0.0;
    }
    const bool samePlan = m_system->currentIndex() == m_settings.m_system
        && (ampsFamily() || m_country->currentData().toString() == m_settings.m_country);
    m_grid->setOthers(samePlan ? m_others : QMap<int, QString>());
    if (ampsFamily())
    {
        m_grid->setAmpsPlan(ampsVariant());
        m_grid->setSpans(downLow, downHigh, upLow, upHigh);
        onTextChanged();            // the carriers of the text into the grid of this plan
        return;
    }

    m_grid->setPlan(m_system->currentIndex() == 1 ? modemnmt::System::Nmt900 : modemnmt::System::Nmt450,
        m_country->currentData().toString());
    // the lowest value of Y1 is the digit of the country: shown as that digit
    const modemnmt::NmtCountry *country = m_grid->country();
    m_y1->setSpecialValueText(country ? QString("%1 (%2)").arg(country->y).arg(QString::fromLatin1(country->shortName)) : QString("country"));
    m_grid->setSpans(downLow, downHigh, upLow, upHigh);
    showBandwidth();
}

void CellularNetworkDialog::onGridChanged()
{
    if (m_grid->isAmps())
    {
        // channel:type, and :sat where a voice channel has its own SAT colour code
        QStringList items;
        for (const CellularChannelGrid::AmpsCarrier& c : m_grid->ampsCarriers())
        {
            const char *type = c.type == modemamps::AmpsChannelType::ControlPaging ? "cc"
                : c.type == modemamps::AmpsChannelType::Voice ? "vc" : "ccvc";
            items.append(c.scc >= 0 && c.type != modemamps::AmpsChannelType::ControlPaging
                ? QString("%1:%2:%3").arg(c.channel).arg(type).arg(c.scc) : QString("%1:%2").arg(c.channel).arg(type));
        }
        m_carriers->setText(items.join(", "));
    }
    else
    {
        m_carriers->setText(carriersText(m_grid->carriers()));
    }
    onTextChanged();
}

// the text is checked as the network will take it; when it can be read the grid follows it
void CellularNetworkDialog::onTextChanged()
{
    std::vector<modemnmt::NmtCarrierConfig> carriers;
    QString error;

    if (ampsFamily())
    {
        // the SAT colour code of an item that gives none is -1 here: the network's (the grid keeps it so)
        const auto toGrid = [](const std::vector<modemamps::AmpsCarrierConfig>& list) {
            std::vector<CellularChannelGrid::AmpsCarrier> out;
            for (const modemamps::AmpsCarrierConfig& c : list)
            {
                CellularChannelGrid::AmpsCarrier g;
                g.channel = c.channel;
                g.type = c.type;
                g.scc = c.scc;
                out.push_back(g);
            }
            return out;
        };
        std::vector<modemamps::AmpsCarrierConfig> ampsCarriers;
        if (CellularNetworkSettings::parseAmpsCarriers(m_carriers->text(), -1, ampsCarriers, error))
        {
            m_carriersError->hide();
            m_grid->setAmpsCarriers(toGrid(ampsCarriers));
        }
        else
        {
            m_carriersError->setText(error);
            m_carriersError->show();
            // the items that can be read are still shown
            std::vector<modemamps::AmpsCarrierConfig> partial;
            for (const QString& item : m_carriers->text().split(',', Qt::SkipEmptyParts))
            {
                std::vector<modemamps::AmpsCarrierConfig> one;
                QString itemError;
                if (CellularNetworkSettings::parseAmpsCarriers(item, -1, one, itemError)) {
                    partial.insert(partial.end(), one.begin(), one.end());
                }
            }
            m_grid->setAmpsCarriers(toGrid(partial));
        }
        showAmpsBandwidth();
        return;
    }
    // the tones written in the text; the parser gives the others 1..4 in turn, which the grid
    // does not take as given (they stay "auto" when the grid writes the text again)
    QMap<int, int> givenTones;
    for (const QString& item : m_carriers->text().split(',', Qt::SkipEmptyParts))
    {
        const QStringList parts = item.trimmed().split(':');
        if (parts.size() == 3)
        {
            const int tone = parts[2].trimmed().toInt();
            givenTones[parts[0].trimmed().toInt()] = tone > 0 ? tone : -1;     // 0 in the text: none
        }
    }
    const auto keepGiven = [&givenTones](std::vector<modemnmt::NmtCarrierConfig>& list) {
        for (modemnmt::NmtCarrierConfig& c : list) {
            c.supervisory = givenTones.value(c.channel, 0);
        }
    };

    if (CellularNetworkSettings::parseCarriers(m_carriers->text(), carriers, error))
    {
        m_carriersError->hide();
        keepGiven(carriers);
        m_grid->setCarriers(carriers);
    }
    else
    {
        m_carriersError->setText(error);
        m_carriersError->show();
        // the items that can be read are still shown
        std::vector<modemnmt::NmtCarrierConfig> partial;
        for (const QString& item : m_carriers->text().split(',', Qt::SkipEmptyParts))
        {
            std::vector<modemnmt::NmtCarrierConfig> one;
            QString itemError;
            if (CellularNetworkSettings::parseCarriers(item, one, itemError)) {
                partial.insert(partial.end(), one.begin(), one.end());
            }
        }
        keepGiven(partial);
        m_grid->setCarriers(partial);
    }
    showBandwidth();
}

void CellularNetworkDialog::fillDeviceSets(QComboBox *combo, bool tx, int chosen)
{
    const std::vector<DeviceSet*>& sets = MainCore::instance()->getDeviceSets();
    bool found = false;

    combo->clear();
    for (int i = 0; i < static_cast<int>(sets.size()); i++)
    {
        QString error;
        if (!sets[i] || !sets[i]->m_deviceAPI || !Cellular::findRadio(i, tx, error)) {
            continue;
        }
        DeviceAPI *api = sets[i]->m_deviceAPI;
        const double centre = tx ? (api->getSampleSink() ? api->getSampleSink()->getCenterFrequency() : 0.0)
            : (api->getSampleSource() ? api->getSampleSource()->getCenterFrequency() : 0.0);
        combo->addItem(QString("%1%2  %3  %4 MHz").arg(tx ? "T" : "R").arg(i).arg(api->getHardwareId())
            .arg(centre / 1e6, 0, 'f', 3), i);
        found = found || i == chosen;
    }
    // a device set that is gone or has no channel stays as it is: the network says why it cannot start
    if (!found)
    {
        QString error;
        Cellular::findRadio(chosen, tx, error);
        combo->addItem(QString("%1: %2").arg(chosen).arg(error), chosen);
    }
    combo->setCurrentIndex(combo->findData(chosen));
}

bool CellularNetworkDialog::deviceSpan(int index, bool tx, double& low, double& high, double& centre, int& rate)
{
    const std::vector<DeviceSet*>& sets = MainCore::instance()->getDeviceSets();

    if (index < 0 || index >= static_cast<int>(sets.size()) || !sets[index] || !sets[index]->m_deviceAPI) {
        return false;
    }
    DeviceAPI *api = sets[index]->m_deviceAPI;
    if (tx)
    {
        if (!api->getSampleSink()) {
            return false;
        }
        centre = api->getSampleSink()->getCenterFrequency();
        rate = api->getSampleSink()->getSampleRate();
    }
    else
    {
        if (!api->getSampleSource()) {
            return false;
        }
        centre = api->getSampleSource()->getCenterFrequency();
        rate = api->getSampleSource()->getSampleRate();
    }
    // the carriers go in 75 % of the band of the device
    low = centre - 0.375 * rate;
    high = centre + 0.375 * rate;
    return rate > 0;
}

bool CellularNetworkDialog::carrierFrequencies(const CellularNetworkSettings& n, std::vector<double>& downs,
    std::vector<double>& ups, double& half)
{
    QString error;

    downs.clear();
    ups.clear();
    if (n.isAmpsFamily())
    {
        std::vector<modemamps::AmpsCarrierConfig> carriers;
        if (!CellularNetworkSettings::parseAmpsCarriers(n.m_carriers, 0, carriers, error)) {
            return false;
        }
        half = modemamps::ampsAir(n.ampsVariant()).passband;
        for (const modemamps::AmpsCarrierConfig& c : carriers)
        {
            modemamps::AmpsChannelFrequency f;
            if (modemamps::ampsChannelFrequency(n.ampsVariant(), c.channel, f))
            {
                downs.push_back(f.downlink);
                ups.push_back(f.uplink);
            }
        }
    }
    else
    {
        std::vector<modemnmt::NmtCarrierConfig> carriers;
        const modemnmt::NmtCountry *country = modemnmt::nmtCountry(n.m_system == CellularNetworkSettings::SystemNmt900
            ? modemnmt::System::Nmt900 : modemnmt::System::Nmt450, n.m_country.toStdString());
        if (!country || !CellularNetworkSettings::parseCarriers(n.m_carriers, carriers, error)) {
            return false;
        }
        half = 12.5e3;
        for (const modemnmt::NmtCarrierConfig& c : carriers)
        {
            modemnmt::NmtChannelFrequency f;
            if (modemnmt::nmtChannelFrequency(*country, c.channel, f))
            {
                downs.push_back(f.downlink);
                ups.push_back(f.uplink);
            }
        }
    }
    return !downs.empty();
}

// The span of the chosen channels, the sample rate it needs, and whether the devices of the network
// carry it.
void CellularNetworkDialog::showBandwidth()
{
    const std::vector<modemnmt::NmtCarrierConfig> carriers = m_grid->carriers();
    const modemnmt::NmtCountry *country = m_grid->country();

    if (carriers.empty() || !country)
    {
        m_bandwidth->setText("No carriers.");
        return;
    }
    double downMin = 1e12, downMax = 0.0, upMin = 1e12, upMax = 0.0;
    for (const modemnmt::NmtCarrierConfig& c : carriers)
    {
        modemnmt::NmtChannelFrequency f;
        if (modemnmt::nmtChannelFrequency(*country, c.channel, f))
        {
            downMin = std::min(downMin, f.downlink);
            downMax = std::max(downMax, f.downlink);
            upMin = std::min(upMin, f.uplink);
            upMax = std::max(upMax, f.uplink);
        }
    }
    // a channel is 25 kHz wide; any rate from 96 kS/s works
    const double span = std::max(downMax - downMin, upMax - upMin) + 25e3;
    const int needed = std::max(static_cast<int>(std::ceil(span / 0.75 / 1e3)) * 1000, 96000);
    QString text = spanRows(downMin, downMax, upMin, upMax, span, needed);

    std::vector<double> downs, ups;
    for (const modemnmt::NmtCarrierConfig& c : carriers)
    {
        modemnmt::NmtChannelFrequency f;
        if (modemnmt::nmtChannelFrequency(*country, c.channel, f))
        {
            downs.push_back(f.downlink);
            ups.push_back(f.uplink);
        }
    }
    text += describeDevice("Transmitter", m_txDeviceSet->currentData().toInt(), true, downs, 12.5e3, m_txCentre);
    text += describeDevice("Receiver", m_rxDeviceSet->currentData().toInt(), false, ups, 12.5e3, m_rxCentre);
    m_bandwidth->setText("<table cellspacing=\"0\" cellpadding=\"1\">" + text + "</table>");
    m_centreTx->setEnabled(m_txCentre > 0.0);
    m_centreRx->setEnabled(m_rxCentre > 0.0);
}

// One device of the network: where it is, whether it takes the carriers, else the centre that
// does (kept in `suggested` for its Centre button, 0 if it takes them or is not there).
QString CellularNetworkDialog::describeDevice(const char *name, int index, bool tx, const std::vector<double>& frequencies,
    double half, double& suggested) const
{
    double low, high, centre;
    int rate;

    // a row of the table: the device, where it is, and in colour whether it takes the carriers
    const QString row("<tr><td style=\"color:#a0a0a0;\">%1&nbsp;&nbsp;</td><td>%2</td></tr>");
    const QString bad("<span style=\"color:#ff6060;\"><b>%1</b></span>");
    suggested = 0.0;
    if (!deviceSpan(index, tx, low, high, centre, rate)) {
        return row.arg(name).arg(bad.arg(QString("no device set %1").arg(index)));
    }
    if (frequencies.empty()) {
        return QString();
    }
    const double minHz = *std::min_element(frequencies.begin(), frequencies.end());
    const double maxHz = *std::max_element(frequencies.begin(), frequencies.end());
    const bool fits = minHz - half >= low && maxHz + half <= high;
    // one line: where the device is, and whether it takes the carriers or its fix
    QString s = QString("%1%2: %3 MHz, %4 kS/s &nbsp; ").arg(tx ? "T" : "R").arg(index)
        .arg(centre / 1e6, 0, 'f', 4).arg(rate / 1000);
    const double needed = modemcellular::CarrierRadio::rateFor(frequencies, half);
    const double clear = fits && !modemcellular::CarrierRadio::mirrorsClear(frequencies, half, centre)
        ? modemcellular::CarrierRadio::centreFor(frequencies, half, rate) : 0.0;
    if (clear > 0.0 && modemcellular::CarrierRadio::mirrorsClear(frequencies, half, clear))
    {
        // it takes them, but a carrier is on the device's mirror of another (or on its centre)
        suggested = clear;
        s += QString("<span style=\"color:#e0b040;\"><b>mirror: Centre: %1 MHz</b></span>")
            .arg(clear / 1e6, 0, 'f', 4);
    }
    else if (fits) {
        s += "<span style=\"color:#5fd07f;\"><b>fits</b></span>";
    }
    else if (rate > 0 && rate < needed)
    {
        // no centre takes them: the rate is the fix
        s += bad.arg(QString("rate %1 kS/s at least").arg(needed / 1e3, 0, 'f', 0));
    }
    else
    {
        // the Centre button puts it there (any centre that takes the carriers does)
        suggested = modemcellular::CarrierRadio::centreFor(frequencies, half, rate);
        s += bad.arg(QString("Centre: %1 MHz").arg(suggested / 1e6, 0, 'f', 4));
    }
    return row.arg(name).arg(s);
}

// The carriers' frequencies and what they need, as the first rows of the table
QString CellularNetworkDialog::spanRows(double downMin, double downMax, double upMin, double upMax, double span, int needed)
{
    const QString row("<tr><td style=\"color:#a0a0a0;\">%1&nbsp;&nbsp;</td><td>%2</td></tr>");
    auto range = [](double a, double b) {
        return a == b ? QString("%1 MHz").arg(a / 1e6, 0, 'f', 4) : QString("%1 - %2 MHz").arg(a / 1e6, 0, 'f', 4).arg(b / 1e6, 0, 'f', 4);
    };
    return row.arg("Downlink").arg(range(downMin, downMax)) + row.arg("Uplink").arg(range(upMin, upMax))
        + row.arg("Span").arg(QString("%1 MHz: at least %2 kS/s").arg(span / 1e6, 0, 'f', 3).arg(needed / 1000));
}

// The device of a network on the centre its check found: the dialog stays open meanwhile
void CellularNetworkDialog::centreDevice(bool tx)
{
    const double centre = tx ? m_txCentre : m_rxCentre;
    const int index = (tx ? m_txDeviceSet : m_rxDeviceSet)->currentData().toInt();

    if (centre <= 0.0 || index < 0) {
        return;
    }
    ChannelWebAPIUtils::setCenterFrequency(static_cast<unsigned int>(index), centre);
    // the device takes it a moment later: check again then
    QTimer::singleShot(300, this, [this, tx, index]() {
        // the list shows the frequencies of the devices: the new one
        QComboBox *combo = tx ? m_txDeviceSet : m_rxDeviceSet;
        combo->blockSignals(true);
        fillDeviceSets(combo, tx, index);
        combo->blockSignals(false);
        if (ampsFamily()) {
            showAmpsBandwidth();
        } else {
            onPlanChanged();
        }
    });
}

// AMPS, TACS, JTACS: the span of the carriers of the text (30 or 25 kHz each) and whether the devices take it
void CellularNetworkDialog::showAmpsBandwidth()
{
    const modemamps::AmpsVariant variant = ampsVariant();
    std::vector<modemamps::AmpsCarrierConfig> carriers;
    QString error;

    if (!CellularNetworkSettings::parseAmpsCarriers(m_carriers->text(), 0, carriers, error))
    {
        m_bandwidth->setText("No carriers.");
        return;
    }
    double downMin = 1e12, downMax = 0.0, upMin = 1e12, upMax = 0.0;
    for (const modemamps::AmpsCarrierConfig& c : carriers)
    {
        modemamps::AmpsChannelFrequency f;
        if (modemamps::ampsChannelFrequency(variant, c.channel, f))
        {
            downMin = std::min(downMin, f.downlink);
            downMax = std::max(downMax, f.downlink);
            upMin = std::min(upMin, f.uplink);
            upMax = std::max(upMax, f.uplink);
        }
    }
    if (downMax == 0.0)
    {
        m_bandwidth->setText("No carriers.");
        return;
    }
    const double span = std::max(downMax - downMin, upMax - upMin) + modemamps::AmpsBaseStation::carrierBandwidth(variant);
    const int needed = std::max(static_cast<int>(std::ceil(span / modemamps::AmpsBaseStation::kUsableBandwidth / 1e3)) * 1000, 96000);
    QString text = spanRows(downMin, downMax, upMin, upMax, span, needed);

    const double half = modemamps::ampsAir(variant).passband;
    std::vector<double> downs, ups;
    for (const modemamps::AmpsCarrierConfig& c : carriers)
    {
        modemamps::AmpsChannelFrequency f;
        if (modemamps::ampsChannelFrequency(variant, c.channel, f))
        {
            downs.push_back(f.downlink);
            ups.push_back(f.uplink);
        }
    }
    text += describeDevice("Transmitter", m_txDeviceSet->currentData().toInt(), true, downs, half, m_txCentre);
    text += describeDevice("Receiver", m_rxDeviceSet->currentData().toInt(), false, ups, half, m_rxCentre);
    m_bandwidth->setText("<table cellspacing=\"0\" cellpadding=\"1\">" + text + "</table>");
    m_centreTx->setEnabled(m_txCentre > 0.0);
    m_centreRx->setEnabled(m_rxCentre > 0.0);
}

// the countries of the system, the short name as the data
void CellularNetworkDialog::fillCountries(const QString& selected)
{
    const modemnmt::System system = m_system->currentIndex() == 1 ? modemnmt::System::Nmt900 : modemnmt::System::Nmt450;
    QStringList seen;

    m_country->clear();
    for (const modemnmt::NmtCountry& c : modemnmt::nmtCountries())
    {
        const QString shortName = QString::fromLatin1(c.shortName);

        if (c.system != system || seen.contains(shortName)) {
            continue;
        }
        seen.append(shortName);
        QString label = QString("%1 - %2").arg(shortName).arg(QString::fromLatin1(c.longName));
        if (!c.tested) {
            label += " (untested)";
        }
        m_country->addItem(label, shortName);
    }
    const int at = m_country->findData(selected);
    m_country->setCurrentIndex(at >= 0 ? at : 0);
}

void CellularNetworkDialog::getSettings(CellularNetworkSettings& s) const
{
    s.m_name = m_name->text().trimmed().isEmpty() ? QString("Network %1").arg(s.m_id) : m_name->text().trimmed();
    s.m_enabled = m_enabled->isChecked();
    s.m_system = m_system->currentIndex();
    s.m_country = m_country->currentData().toString();
    s.m_y1 = m_y1->value();
    s.m_area = m_area->value();
    s.m_areaNo = m_areaNo->value();
    s.m_msPower = m_msPower->currentData().toInt();
    s.m_ampsPower = m_ampsPower->currentData().toInt();
    s.m_sid = m_sid->value();
    s.m_dcc = m_dcc->value();
    s.m_scc = m_scc->currentData().toInt();
    s.m_carriers = m_carriers->text();
    s.m_compandor = m_compandor->isChecked();
    s.m_sendCallerId = m_callerId->isChecked();
    s.m_callWaiting = m_callWaiting->isChecked();
    s.m_sendClock = m_clock->isChecked();
    s.m_smscNumber = m_smsc->text();
    s.m_smsCodepage = m_smsCodepage->currentIndex() > 0 ? m_smsCodepage->currentData().toString() : QString();
    s.m_smsRetryS = m_smsRetry->value();
    s.m_smsKeepS = std::max(s.m_smsRetryS, m_smsKeep->value() == m_smsKeepShown ? m_smsKeepS : m_smsKeep->value() * 60);
    // a network that changes between NMT and the AMPS family keeps its rules, unless they are the
    // defaults of the system it had (then it gets those of its new one: AMPS has no SMS centre)
    const bool nmt = !s.isAmpsFamily();
    if (nmt == m_settings.isAmpsFamily() && s.m_dialplan == CellularDialRule::defaults(!nmt)) {
        s.m_dialplan = CellularDialRule::defaults(nmt);
    }
    s.m_rxDeviceSetIndex = m_rxDeviceSet->currentData().toInt();
    s.m_txDeviceSetIndex = m_txDeviceSet->currentData().toInt();
}

// ---- the tester ----

CellularGUI* CellularGUI::create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature)
{
    return new CellularGUI(pluginAPI, featureUISet, feature);
}

void CellularGUI::destroy()
{
    delete this;
}

CellularGUI::CellularGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent) :
    FeatureGUI(parent),
    m_cellular(reinterpret_cast<Cellular*>(feature)),
    m_doApplySettings(true),
    m_tickCount(0)
{
    (void) pluginAPI;
    (void) featureUISet;

    m_feature = feature;
    setAttribute(Qt::WA_DeleteOnClose, true);
    m_helpURL = "plugins/feature/cellular/readme.md";

    buildUI();

    RollupContents *rollupContents = getRollupContents();
    rollupContents->arrangeRollups();
    connect(rollupContents, SIGNAL(widgetRolled(QWidget*,bool)), this, SLOT(onWidgetRolled(QWidget*,bool)));

    m_cellular->setMessageQueueToGUI(&m_inputMessageQueue);
    connect(getInputMessageQueue(), SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));
    connect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick())); // 50 ms

    m_settings.setRollupState(&m_rollupState);
    displaySettings();
    applySettings();
    // the feature sends the records of its book
    m_cellular->getInputMessageQueue()->push(Cellular::MsgBookReplace::create(QByteArray()));
    sizeToContents();
    m_resizer.enableChildMouseTracking();
}

CellularGUI::~CellularGUI()
{
    disconnect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick()));
    m_cellular->setMessageQueueToGUI(nullptr);
}

// The contents need more height when the window is narrower (the summary wraps, so do the forms
// of the tabs) and on some tabs than on others, but SDRangel takes the minimum size of a feature
// window from its contents only when a section rolls up or down: the bottom of the window, with
// its size grip, was cut off.
void CellularGUI::fitHeight()
{
    m_tabs->updateGeometry();       // the height for the width of the tab shown is cached
    getRollupContents()->arrangeRollups();
    sizeToContents();
    if (!isMaximized() && (height() < minimumHeight())) {
        resize(width(), minimumHeight());
    }
}

void CellularGUI::resizeEvent(QResizeEvent *event)
{
    FeatureGUI::resizeEvent(event);
    // a narrow window: the Mobiles tab is one column, the state of a phone a chip under its name
    // (the Call section has the state in full and the speech of the selected phone)
    const bool narrow = width() < kNarrowWidth;
    if (m_phones && m_phones->isColumnHidden(MobileState) != narrow)
    {
        m_phones->setColumnHidden(MobileNetwork, narrow);
        m_phones->setColumnHidden(MobileState, narrow);
        m_phones->setColumnHidden(MobileSpeech, narrow);
        m_phones->horizontalHeader()->setSectionResizeMode(MobileName, narrow ? QHeaderView::Stretch : QHeaderView::ResizeToContents);
        showMobiles();
        // the rows fit once the columns have their new widths
        QTimer::singleShot(0, m_phones, [this]() { m_phones->resizeRowsToContents(); });
    }
    fitHeight();
}

void CellularGUI::buildUI()
{
    RollupContents *rollupContents = getRollupContents();
    QWidget *main = new QWidget(rollupContents);
    main->setObjectName("cellular");
    main->setWindowTitle("Cellular");
    QVBoxLayout *layout = new QVBoxLayout(main);
    layout->setContentsMargins(3, 3, 3, 3);

    // the tester on or off, what is on the air, the options
    QHBoxLayout *top = new QHBoxLayout();
    m_startStop = new ButtonSwitch(main);
    QIcon startStop;
    startStop.addFile(":/play.png", QSize(16, 16), QIcon::Normal, QIcon::Off);
    startStop.addFile(":/stop.png", QSize(16, 16), QIcon::Normal, QIcon::On);
    m_startStop->setIcon(startStop);
    m_startStop->setToolTip("Start or stop the tester: the networks that are on go on the air");
    top->addWidget(m_startStop);
    m_summary = new QLabel("Stopped", main);
    m_summary->setWordWrap(true);
    m_summary->setMinimumWidth(0);
    m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    top->addWidget(m_summary, 1);
    // the SIP connection of the networks: one button, one dialog
    m_sipButton = new QToolButton(main);
    m_sipButton->setText("SIP");
    top->addWidget(m_sipButton);
    connect(m_sipButton, &QToolButton::clicked, this, &CellularGUI::openSip);
    showSip();
    QToolButton *options = iconButton(main, ":/listing.png", "Options of the tester");
    top->addWidget(options);
    layout->addLayout(top);

    m_tabs = new QTabWidget(main);
    m_tabs->setTabPosition(QTabWidget::West);
    // in the order of Tab
    m_tabs->insertTab(TabMobiles, buildPhones(), "Mobiles");
    m_tabs->insertTab(TabConsole, buildConsole(), "Console");
    m_tabs->insertTab(TabNumbers, buildNumbers(), "Numbers");
    m_tabs->insertTab(TabTest, buildTest(), "Test");
    m_tabs->insertTab(TabLog, buildLog(), "Log");
    m_tabs->insertTab(TabNetworks, buildNetworks(), "Networks");
    m_tabs->insertTab(TabCarriers, buildCarriers(), "Carriers");
    layout->addWidget(m_tabs, 1);
    main->setMinimumWidth(0);
    // the tabs take the height of the window
    main->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    connect(m_startStop, &ButtonSwitch::toggled, this, &CellularGUI::onStartStop);
    connect(options, &QToolButton::clicked, this, &CellularGUI::openSettings);
    connect(m_tabs, &QTabWidget::currentChanged, this, &CellularGUI::fitHeight);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this]() { showSpeech(); });

    // the followed call in a section of its own: meters drawn large, the phone's radio line and
    // the log lines of that phone and its channel
    QWidget *call = new QWidget(rollupContents);
    call->setObjectName("call");
    call->setWindowTitle("Call");
    QVBoxLayout *callLayout = new QVBoxLayout(call);
    callLayout->setContentsMargins(3, 3, 3, 3);
    callLayout->setSpacing(2);
    QHBoxLayout *callTop = new QHBoxLayout();
    m_callPanel = new CellularCallPanel(call);
    callTop->addWidget(m_callPanel, 1);
    // listening in on the call (as the speaker button of its row in Mobiles)
    m_callListen = iconButton(nullptr, ":/sound_off.png", "Listen in on this call: both sides (the phone left, the far end "
        "right), the phone only, the far end only, or off. It plays on the console's speaker");
    m_callListen->setEnabled(false);
    callTop->addWidget(m_callListen, 0, Qt::AlignTop);
    callLayout->addLayout(callTop);
    connect(m_callListen, &QToolButton::clicked, this, [this]() {
        const CellularSpeechSeen *seen = m_callNumber.isEmpty() ? nullptr : speechOf(m_callNumber);
        if (!seen || !seen->live()) {
            return;
        }
        const int mode = CellularSpeechPaint::speakerMenu(m_callListen, m_callListen->mapToGlobal(QPoint(0, m_callListen->height())),
            seen->call.listen);
        for (int row = 0; row < m_phones->rowCount() && mode >= 0; row++)
        {
            const QTableWidgetItem *item = m_phones->item(row, MobileName);
            if (item && item->data(CellularMobileRole::Number).toString() == m_callNumber) {
                requestAction(item->data(CellularMobileRole::Network).toInt(), m_callNumber, Cellular::MsgAction::Listen, QString(), mode);
            }
        }
    });
    // the Log tab's lines of the followed phone and of its channel, in the same table
    m_callLog = makeLogTable(call);
    m_callLog->setFixedHeight(m_callLog->verticalHeader()->defaultSectionSize() * 8 + m_callLog->horizontalHeader()->sizeHint().height() + 4);
    m_callLog->setToolTip("The Log tab's lines of the followed phone and of the channel of its call: the date and time, the "
        "network, the kind, the phone and what happened. Click a phone: its row in Mobiles. Right click: copy");
    callLayout->addWidget(m_callLog);
    call->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

// A log line of the followed call: it names the phone (whole, or its six digits after X=) or its channel.
bool CellularGUI::callLine(int network, const QString& text) const
{
    if (m_callNumber.isEmpty() || (m_callNetwork && network != m_callNetwork)) {
        return false;
    }
    return text.contains(m_callNumber) || text.contains("X=" + m_callNumber.mid(1))
        || (m_callChannel > 0 && text.startsWith(QString("ch %1 ").arg(m_callChannel)));
}

QWidget *CellularGUI::buildPhones()
{
    QWidget *page = new QWidget(m_tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);

    // one row per phone: the book and the phones the networks hear; two lines each (the delegate)
    m_phones = makeTable(page, {"Mobile", "Network", "State", "Speech"});
    // the state takes the room that is left (its text grows with the call: destination and
    // signalling state); the phone keeps the width of its name and chips, the network of its name
    m_phones->horizontalHeader()->setSectionResizeMode(MobileName, QHeaderView::ResizeToContents);
    m_phones->horizontalHeader()->setSectionResizeMode(MobileNetwork, QHeaderView::ResizeToContents);
    m_phones->horizontalHeaderItem(MobileNetwork)->setToolTip("The network that hears the phone now (the other networks "
        "that know it in brackets, reg: registered there); when none on the air hears it, the network that heard it last");
    m_phones->horizontalHeader()->setSectionResizeMode(MobileState, QHeaderView::Stretch);
    m_phones->horizontalHeader()->setSectionResizeMode(MobileSpeech, QHeaderView::ResizeToContents);
    m_phones->horizontalHeader()->setStretchLastSection(false);
    m_phones->setItemDelegateForColumn(MobileName, new CellularMobileDelegate(m_phones));
    CellularSpeechDelegate *speech = new CellularSpeechDelegate(m_phones, CellularMobileRole::Number,
        [this](const QString& number) { return speechOf(number); });
    // the speaker button of a call: listen in on the network the phone is heard on
    speech->setSpeaker([this](const QModelIndex& index, const QPoint& globalPos, int listen) {
        const QTableWidgetItem *item = m_phones->item(index.row(), MobileName);
        if (!item) {
            return;
        }
        const int mode = CellularSpeechPaint::speakerMenu(m_phones, globalPos, listen);
        if (mode >= 0) {
            requestAction(item->data(CellularMobileRole::Network).toInt(), item->data(CellularMobileRole::Number).toString(),
                Cellular::MsgAction::Listen, QString(), mode);
        }
    });
    m_phones->setItemDelegateForColumn(MobileSpeech, speech);
    m_phones->horizontalHeaderItem(MobileSpeech)->setToolTip(QString("The speech of the phone's call: %1 from the phone "
        "(demodulated, before the noise gate), %2 to the phone. Each: where the samples landed from -40 to +4 dB of the "
        "reference, a mark under it at the rms level, a red line at the limit (NMT 4.7 kHz, the largest deviation; "
        "the AMPS limit of 12 kHz is above the scale), six bands from 300 Hz to 3.4 kHz, the share at the limit. "
        "The last 2 s during the call; after it, the whole call dimmed").arg(CellularSpeechPaint::up())
        .arg(CellularSpeechPaint::down()));
    m_phones->setWordWrap(true);
    m_phones->setToolTip("The phones the tester knows (its book) and the ones the networks hear. "
        "Double click: the record of the phone; right click: actions on it");
    m_phones->setContextMenuPolicy(Qt::CustomContextMenu);
    // while the list is empty: how a phone gets into it
    QLabel *hint = new QLabel("<b>No phone yet.</b> Start a network (Networks: + adds one from a preset) and switch the phone "
        "on: it registers by itself and is listed here.<br>If it does not come:<br>"
        "&bull; AMPS, TACS: a phone may look on one system only. Try the other preset (system or band A, B).<br>"
        "&bull; NMT: a phone looks for the country it is set to (the digit Y1 of the network). Try the other "
        "countries, or the roaming setting of the phone.<br>"
        "&bull; The Log lists every frame heard from a phone, also when it is refused.", page);
    hint->setWordWrap(true);
    hint->setTextFormat(Qt::RichText);
    hint->setContentsMargins(6, 6, 6, 6);
    hint->setMinimumWidth(0);
    layout->addWidget(hint);
    const auto showHint = [this, hint]() { hint->setVisible(m_phones->rowCount() == 0); };
    connect(m_phones->model(), &QAbstractItemModel::rowsInserted, hint, showHint);
    connect(m_phones->model(), &QAbstractItemModel::rowsRemoved, hint, showHint);
    connect(m_phones->model(), &QAbstractItemModel::modelReset, hint, showHint);
    layout->addWidget(m_phones);
    QToolButton *add = iconButton(nullptr, ":/plus.png", "Add a phone to the book by its number");
    QToolButton *edit = iconButton(nullptr, ":/edit.png", "The record of the selected phone");
    QToolButton *forget = iconButton(nullptr, ":/bin.png", "Forget the selected phone (its record goes; a phone the "
        "networks hear comes back)");
    layout->addWidget(flowRow(page, {add, edit, forget}));

    auto selected = [this](modemcellular::Standard& system, QString& number) {
        const QModelIndexList rows = m_phones->selectionModel()->selectedRows();
        const QTableWidgetItem *item = rows.isEmpty() ? nullptr : m_phones->item(rows.first().row(), MobileName);
        if (!item) {
            return false;
        }
        system = static_cast<modemcellular::Standard>(item->data(CellularMobileRole::System).toInt());
        number =item->data(CellularMobileRole::Number).toString();
        return true;
    };
    connect(m_phones, &QTableWidget::customContextMenuRequested, this, &CellularGUI::phoneMenu);
    connect(m_phones, &QTableWidget::itemSelectionChanged, this, &CellularGUI::showSpeech);
    connect(m_phones, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (const QTableWidgetItem *item = m_phones->item(row, MobileName)) {
            editMobile(static_cast<modemcellular::Standard>(item->data(CellularMobileRole::System).toInt()),
                item->data(CellularMobileRole::Number).toString());
        }
    });
    connect(add, &QToolButton::clicked, this, &CellularGUI::addMobile);
    connect(edit, &QToolButton::clicked, this, [this, selected]() {
        modemcellular::Standard system;
        QString number;
        if (selected(system, number)) {
            editMobile(system, number);
        }
    });
    connect(forget, &QToolButton::clicked, this, [this, selected]() {
        modemcellular::Standard system;
        QString number;
        if (selected(system, number)) {
            forgetMobile(system, number);
        }
    });
    // the chips wrap to the width of the column
    connect(m_phones->horizontalHeader(), &QHeaderView::sectionResized, this, [this](int section) {
        if (section == MobileName) {
            m_phones->resizeRowsToContents();
        }
    });
    return page;
}

QWidget *CellularGUI::buildTest()
{
    QWidget *page = new QWidget(m_tabs);
    QFormLayout *form = new QFormLayout(page);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setContentsMargins(3, 3, 3, 3);

    m_testNetwork = new QComboBox(page);
    m_testNetwork->setToolTip("The network that does the action");
    form->addRow("Network", m_testNetwork);
    m_testPhone = new QComboBox(page);
    m_testPhone->setEditable(true);
    m_testPhone->setMinimumContentsLength(7);
    m_testPhone->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_testPhone->lineEdit()->setPlaceholderText("3726136");
    m_testPhone->setToolTip("Number of the phone: the country digit and the six digits (Z X1..X6), "
        "or one the network heard");
    form->addRow("Phone", m_testPhone);
    m_testState = new QLabel(page);
    m_testState->setWordWrap(true);
    form->addRow(m_testState);

    QPushButton *call = new QPushButton("Call");
    call->setToolTip("The network calls the phone: it is paged, registered or not, and rings. "
        "When it answers it hears the echo of itself or music, as set in Other numbers of the network");
    QPushButton *release = new QPushButton("Release");
    m_testRelease = release;
    release->setToolTip("Ends the call of the phone from the network side: the test call, or any other call it has");
    form->addRow("Call", flowRow(page, {call, release}));

    m_smsText = new QLineEdit(page);
    m_smsText->setPlaceholderText("Short message to the phone");
    m_smsText->setToolTip("Text of a short message to the phone (NMT Doc 450-3 Annex 24)");
    m_smsText->setMinimumWidth(80);
    QPushButton *sms = new QPushButton("Send", page);
    sms->setToolTip("The phone is paged and called without ringing, the message goes over the data link of the call; "
        "the log tells whether the phone took it");
    QPushButton *keep = new QPushButton("Keep", page);
    keep->setToolTip("The SMS centre keeps the message until the phone calls the centre for its waiting messages, "
        "e.g. after an SMS indicator");
    QWidget *smsWidget = new QWidget(page);
    QHBoxLayout *smsRow = new QHBoxLayout(smsWidget);
    smsRow->setContentsMargins(0, 0, 0, 0);
    smsRow->setSpacing(3);
    smsRow->addWidget(m_smsText, 1);
    QWidget *table = codepageTableButton(smsWidget, m_smsText, [this]() { return m_testNetwork->currentData().toInt(); });
    smsRow->addWidget(table);
    smsRow->addWidget(sms);
    smsRow->addWidget(keep);
    form->addRow("SMS", smsWidget);

    // AMPS: the flash with info, a text the phone shows in its call (the caller of a waiting call)
    m_flashInfoText = new QLineEdit(page);
    m_flashInfoText->setPlaceholderText("Text shown on the phone in its call");
    m_flashInfoText->setToolTip("Up to 33 ASCII characters the phone shows in its call, as the caller of a waiting call: "
        "the flash with info (TIA/EIA-553-A 3.7.2.1)");
    m_flashInfoText->setMinimumWidth(80);
    QPushButton *flashInfo = new QPushButton("Send", page);
    flashInfo->setToolTip("The flash with info goes on the voice channel of the phone that rings or talks; the log shows "
        "its confirmation");
    QWidget *flashInfoWidget = new QWidget(page);
    QHBoxLayout *flashInfoRow = new QHBoxLayout(flashInfoWidget);
    flashInfoRow->setContentsMargins(0, 0, 0, 0);
    flashInfoRow->setSpacing(3);
    flashInfoRow->addWidget(m_flashInfoText, 1);
    flashInfoRow->addWidget(flashInfo);
    form->addRow("Call waiting info", flashInfoWidget);

    QWidget *indicators = indicatorRow(page, [this](int flags) {
        requestAction(m_testNetwork->currentData().toInt(), m_testPhone->currentText().trimmed(),
            Cellular::MsgAction::Mwi, QString(), flags);
    });
    form->addRow("Messages waiting", indicators);
    m_testNmtRows = {smsWidget, indicators};

    // AMPS: the message waiting order with the count (0 clears the indicator)
    m_ampsMwiCount = new QSpinBox(page);
    m_ampsMwiCount->setRange(0, 31);
    m_ampsMwiCount->setValue(1);
    m_ampsMwiCount->setSpecialValueText("0 (clear)");
    m_ampsMwiCount->setToolTip("How many messages wait (MSG_TYPE, TIA/EIA-553-A Table 3.7.1-1); 0 clears the indicator");
    QPushButton *ampsMwi = new QPushButton("Send", page);
    ampsMwi->setToolTip("The message waiting order: on the control channel to an idle phone, on its voice channel in a call "
        "or while it rings; a phone being paged gets it when it is free. The log shows its confirmation");
    QWidget *ampsMwiRow = flowRow(page, {m_ampsMwiCount, ampsMwi});
    form->addRow("Messages waiting", ampsMwiRow);
    m_testAmpsRows = {flashInfoWidget, ampsMwiRow};

    m_powerLevel = new QComboBox();
    m_powerLevel->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    QPushButton *power = new QPushButton("Order");
    m_testPower = power;
    power->setToolTip("Orders the power level to the phone in its call; the log tells whether it took it");
    form->addRow("Power", flowRow(page, {m_powerLevel, power}));

    m_moveChannel = new QComboBox();
    m_moveChannel->setToolTip("The voice (traffic) channel to move the call to: one of the network's, or any free one");
    QPushButton *move = new QPushButton("Move");
    m_testMove = move;
    move->setToolTip("Moves the call of the phone to that voice channel (switching a call in progress, NMT Doc 450-1 4.4.1.4)");
    QWidget *moveRow = flowRow(page, {m_moveChannel, move});
    form->addRow("Voice channel", moveRow);

    // AMPS: the audit order, whether the phone is there
    QPushButton *audit = new QPushButton("Audit", page);
    audit->setToolTip("The audit order: the phone confirms it is there, on the control channel when idle, on its voice "
        "channel in a call (TIA/EIA-553-A 2.6.2.3); the log shows the confirmation");
    QPushButton *disableDtmf = new QPushButton("Disable DTMF", page);
    disableDtmf->setToolTip("The disable DTMF order to the phone in its conversation: it mutes its touch tones until it has "
        "sent the called address after its next flash (TIA/EIA-553-A 2.6.4.4); the log shows the confirmation");
    QWidget *auditRow = flowRow(page, {audit, disableDtmf});
    form->addRow("Orders", auditRow);
    m_testAmpsRows.append(auditRow);
    m_testForm = form;

    auto act = [this](int action, const QString& text, int value) {
        requestAction(m_testNetwork->currentData().toInt(), m_testPhone->currentText().trimmed(), action, text, value);
    };
    connect(audit, &QPushButton::clicked, this, [act]() { act(Cellular::MsgAction::Audit, QString(), 0); });
    connect(disableDtmf, &QPushButton::clicked, this, [act]() { act(Cellular::MsgAction::DisableDtmf, QString(), 0); });
    connect(ampsMwi, &QPushButton::clicked, this, [this, act]() {
        act(Cellular::MsgAction::Mwi, QString(), m_ampsMwiCount->value());
    });
    connect(call, &QPushButton::clicked, this, [act]() { act(Cellular::MsgAction::Call, QString(), 0); });
    connect(release, &QPushButton::clicked, this, [act]() { act(Cellular::MsgAction::Release, QString(), 0); });
    connect(sms, &QPushButton::clicked, this, [this, act]() { act(Cellular::MsgAction::Sms, m_smsText->text(), 0); });
    connect(keep, &QPushButton::clicked, this, [this, act]() { act(Cellular::MsgAction::Hold, m_smsText->text(), 0); });
    connect(flashInfo, &QPushButton::clicked, this, [this, act]() { act(Cellular::MsgAction::FlashInfo, m_flashInfoText->text(), 0); });
    connect(power, &QPushButton::clicked, this, [this, act]() {
        act(Cellular::MsgAction::Power, QString(), m_powerLevel->currentData().toInt());
    });
    connect(move, &QPushButton::clicked, this, [this, act]() {
        act(Cellular::MsgAction::Move, QString(), m_moveChannel->currentData().toInt());
    });
    connect(m_testNetwork, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        voiceChannels(m_moveChannel, m_testNetwork->currentData().toInt());
        showTestSystem();
        showTestPhone();
    });
    connect(m_testPhone, &QComboBox::currentTextChanged, this, [this]() { showTestPhone(); });
    showTestSystem();
    return page;
}

bool CellularGUI::isAmpsNetwork(int network) const
{
    const CellularNetworkSettings *n = m_settings.network(network);
    return n && n->isAmpsFamily();
}

// The rows of the Test tab for the system of its network: AMPS has the call waiting info (flash with
// info) in place of SMS, the message waiting order with a count, power levels 0..7, the audit
void CellularGUI::showTestSystem()
{
    const bool amps = isAmpsNetwork(m_testNetwork->currentData().toInt());
    const auto show = [this](QWidget *w, bool visible) {
        w->setVisible(visible);
        if (QWidget *label = m_testForm->labelForField(w)) {
            label->setVisible(visible);
        }
    };

    for (QWidget *w : m_testNmtRows) {
        show(w, !amps);
    }
    for (QWidget *w : m_testAmpsRows) {
        show(w, amps);
    }
    m_testMove->setToolTip(amps
        ? "Hands the call of the phone off to that voice channel (TIA/EIA-553-A handoff order); the call moves when the "
          "phone's SAT is heard there"
        : "Moves the call of the phone to that traffic channel (switching a call in progress, NMT Doc 450-1 4.4.1.4)");
    // NMT names it a traffic channel, AMPS a voice channel
    if (QLabel *label = qobject_cast<QLabel*>(m_testForm->labelForField(m_testMove->parentWidget()))) {
        label->setText(amps ? "Voice channel" : "Traffic channel");
    }
    m_testPhone->lineEdit()->setPlaceholderText(amps ? "2162177526" : "3726136");
    m_testPhone->setMinimumContentsLength(amps ? 10 : 7);
    m_testPhone->setToolTip(amps ? "Number of the phone: its 10 digits (MIN), or one the network heard"
        : "Number of the phone: the country digit and the six digits (Z X1..X6), or one the network heard");

    powerLevels(m_powerLevel, amps);
}

// The power levels a phone can be ordered to in its call, of its system (AMPS 0..7, NMT high,
// medium, low); the choice kept while the system stays (AMPS starts at 4, NMT at high)
QList<QPair<QString, int>> CellularGUI::powerLevelList(bool amps)
{
    QList<QPair<QString, int>> levels;
    if (amps)
    {
        for (int l = 0; l <= 7; l++) {
            levels.append({l == 0 ? QString("0 (highest)") : l == 7 ? QString("7 (lowest)") : QString::number(l), l});
        }
    }
    else
    {
        levels = {{"High", 3}, {"Medium", 2}, {"Low", 1}};
    }
    return levels;
}

void CellularGUI::powerLevels(QComboBox *box, bool amps)
{
    const bool wasAmps = box->count() == 8;
    if (box->count() > 0 && wasAmps == amps) {
        return;
    }
    box->blockSignals(true);
    box->clear();
    for (const QPair<QString, int>& l : powerLevelList(amps)) {
        box->addItem(l.first, l.second);
    }
    box->setToolTip(amps
        ? "Power level ordered to the phone in its call, 0..7, 4 dB apart (change power order, TIA/EIA-553-A Table 3.7.1-1)"
        : "Power level ordered to the phone in its call (NMT Doc 450-1 4.4.1.8): high 15 W or 7 W, medium 10 dB less, "
          "low 20 dB less");
    box->setCurrentIndex(amps ? 4 : 0);
    box->blockSignals(false);
}

QTableWidget *CellularGUI::makeLogTable(QWidget *parent)
{
    QTableWidget *table = makeTable(parent, {"Date", "Time", "Network", "Kind", "Mobile", "Channel", "Message", "What happened"});
    table->horizontalHeaderItem(LogPhone)->setToolTip("The mobile station the line is about: its number (AMPS: the MIN, "
        "NMT: the mobile subscriber number). Click: its row in Mobiles");
    table->horizontalHeaderItem(LogChannel)->setToolTip("Of a message on the air: its channel. AMPS: FOCC and RECC are the "
        "forward (base station to mobile station) and reverse control channel, FVC and RVC the forward and reverse voice "
        "channel (TIA/EIA-553-A). NMT: the channel number and the direction, MTX to MS or MS to MTX");
    table->horizontalHeaderItem(LogMessage)->setToolTip("Of a message on the air: its name in the standard. AMPS: the order "
        "(TIA/EIA-553-A Table 3.7.1-1) or message. NMT: the number and name of the frame (NMT Doc 450-1, 900-1 4.3.2)");
    table->horizontalHeaderItem(LogText)->setToolTip("What happened; of a message on the air its fields by their names in the "
        "standard, then what the receiver measured");
    // fixed widths: sizing 5000 rows to their contents on every line would be slow
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setStretchLastSection(true);
    const QFontMetrics fm(table->font());
    table->setColumnWidth(LogDate, fm.horizontalAdvance("Wed Sep 30 2026") + 12);
    table->setColumnWidth(LogTime, fm.horizontalAdvance("00:00:00") + 12);
    table->setColumnWidth(LogNetwork, fm.horizontalAdvance("Network 10") + 12);
    table->setColumnWidth(LogKind, fm.horizontalAdvance("PHONE") + 16);
    table->setColumnWidth(LogPhone, fm.horizontalAdvance("2162177526") + 12);
    table->setColumnWidth(LogChannel, fm.horizontalAdvance("100 MTX→MS") + 12);
    table->setColumnWidth(LogMessage, fm.horizontalAdvance("Initial voice channel designation") + 12);
    table->verticalHeader()->setDefaultSectionSize(fm.height() + 4);
    table->setWordWrap(false);
    connect(table, &QTableWidget::cellClicked, this, [this, table](int row, int col) {
        const QTableWidgetItem *phone = table->item(row, LogPhone);
        const QTableWidgetItem *network = table->item(row, LogNetwork);
        if (col != LogPhone || !phone || phone->text().isEmpty() || !network) {
            return;
        }
        const int mobile = mobileRow(systemOf(network->data(Qt::UserRole).toInt()), phone->text());
        if (mobile >= 0)
        {
            m_tabs->setCurrentIndex(TabMobiles);
            m_phones->selectRow(mobile);
            m_phones->scrollToItem(m_phones->item(mobile, MobileName));
        }
    });
    table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table, &QTableWidget::customContextMenuRequested, this, [table](const QPoint& pos) {
        const QTableWidgetItem *item = table->itemAt(pos);
        if (!item) {
            return;
        }
        const auto lineOf = [table](int row) {
            QStringList cells;
            for (int col = 0; col < LogColumns; col++) {
                cells.append(table->item(row, col) ? table->item(row, col)->text() : QString());
            }
            return cells.join('\t');
        };
        QMenu *menu = new QMenu(table);
        connect(menu, &QMenu::aboutToHide, menu, &QMenu::deleteLater);
        const QString cell = item->text();
        const QString line = lineOf(item->row());
        if (!cell.isEmpty()) {
            menu->addAction("Copy", menu, [cell]() { QGuiApplication::clipboard()->setText(cell); });
        }
        menu->addAction("Copy the line", menu, [line]() { QGuiApplication::clipboard()->setText(line); });
        menu->addAction(QString("Copy all %1 lines shown").arg(table->rowCount()), menu, [table, lineOf]() {
            QStringList all;
            for (int row = 0; row < table->rowCount(); row++) {
                all.append(lineOf(row));
            }
            QGuiApplication::clipboard()->setText(all.join('\n'));
        });
        menu->popup(table->viewport()->mapToGlobal(pos));
    });
    return table;
}

QWidget *CellularGUI::buildLog()
{
    QWidget *page = new QWidget(m_tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);

    m_logNetwork = new QComboBox();
    m_logNetwork->setToolTip("The events of all networks, of the tester itself or of one network");
    // the kinds shown: a tick per kind (all by default, as the frames were)
    m_logKinds = new QToolButton(page);
    m_logKinds->setText("All kinds");
    m_logKinds->setPopupMode(QToolButton::InstantPopup);
    m_logKinds->setToolTip("The kinds of lines shown: events, frames from and to the phones (ch 18 < 10b ...), calls, "
        "short messages, indicators, power, phones, touch tones, the networks, warnings");
    QMenu *kinds = new QMenu(m_logKinds);
    static const char *const kindLabels[] = {"Events (no badge)", "FRAME: frames", "CALL: calls", "SMS: short messages",
        "IND: indicators", "PWR: power", "PHONE: phones", "TONE: touch tones", "NET: networks", "WARN: warnings"};
    for (int k = Cellular::MsgReportLog::Event; k <= Cellular::MsgReportLog::Warning; k++)
    {
        QAction *action = kinds->addAction(kindLabels[k]);
        action->setCheckable(true);
        action->setChecked(true);
        connect(action, &QAction::toggled, this, [this, k](bool on) {
            m_logKindMask = on ? (m_logKindMask | (1u << k)) : (m_logKindMask & ~(1u << k));
            const int shown = static_cast<int>(std::bitset<32>(m_logKindMask).count());
            m_logKinds->setText(shown == Cellular::MsgReportLog::Warning + 1 ? QString("All kinds")
                : shown == 0 ? QString("No kinds") : QString("%1 kinds").arg(shown));
            renderLog();
        });
    }
    kinds->addSeparator();
    kinds->addAction("All", this, [kinds]() {
        for (QAction *a : kinds->actions()) {
            if (a->isCheckable()) {
                a->setChecked(true);
            }
        }
    });
    m_logKinds->setMenu(kinds);
    m_logText = new QLineEdit(page);
    m_logText->setPlaceholderText("filter: number or text");
    m_logText->setClearButtonEnabled(true);
    m_logText->setToolTip("Only the lines whose phone or text has this (any case)");
    QToolButton *clear = iconButton(nullptr, ":/bin.png", "Clear the log");
    // into a .csv file, as SDRangel's decoders log
    m_logEnable = new ButtonSwitch();
    m_logEnable->setIcon(QIcon(":/record_off.png"));
    m_logEnable->setToolTip("Start/stop logging into the .csv file: every line of all networks, also the frames");
    m_logFilename = iconButton(nullptr, ":/save.png", QString());
    layout->addWidget(flowRow(page, {m_logNetwork, m_logKinds, m_logText, clear, m_logEnable, m_logFilename}));
    m_log = makeLogTable(page);
    m_log->setToolTip("The events of the networks, one per row: the date and time, the network, the kind, the phone the line is "
        "about and what happened (the tooltip of a row has the whole text). Rows stay where they are; the table "
        "follows the newest line only while it is scrolled to the end. Click a phone: its row in Mobiles. Right "
        "click: copy the cell, the line or all lines shown");
    layout->addWidget(m_log);

    connect(m_logNetwork, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { renderLog(); });
    connect(m_logText, &QLineEdit::textChanged, this, [this]() { renderLog(); });
    connect(clear, &QToolButton::clicked, this, [this]() {
        m_logLines.clear();
        m_log->setRowCount(0);
        m_callLog->setRowCount(0);
        m_callLastIsLast = false;
    });
    connect(m_logEnable, &ButtonSwitch::clicked, this, [this](bool checked) {
        m_settings.m_logEnabled = checked;
        applySettings();
    });
    connect(m_logFilename, &QToolButton::clicked, this, [this]() {
        QFileDialog dialog(this, "Select file to log to", m_settings.m_logFilename, "*.csv");
        dialog.setDefaultSuffix("csv");
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        // appended to: an existing file is not overwritten
        dialog.setOption(QFileDialog::DontConfirmOverwrite);
        if (dialog.exec() && !dialog.selectedFiles().isEmpty())
        {
            m_settings.m_logFilename = dialog.selectedFiles().first();
            m_logFilename->setToolTip(logFileTip(m_settings.m_logFilename));
            applySettings();
        }
    });
    return page;
}

QWidget *CellularGUI::buildNetworks()
{
    QWidget *page = new QWidget(m_tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);

    // the devices with all the networks on each: whether they take them, and one button to centre them
    m_deviceFit = new QLabel(page);
    m_deviceFit->setTextFormat(Qt::RichText);
    m_deviceFit->setWordWrap(true);
    m_deviceFit->setToolTip("Each device set and the networks switched on that use it: whether the device takes the "
        "carriers of all of them (75 % of its sample rate around its centre), else the centre that takes them all or "
        "the sample rate they need together. The network dialog checks one network alone");
    m_centreAll = new QPushButton("Centre", page);
    m_centreAll->setToolTip("Tunes each device set that misses carriers to the centre that takes those of all its networks");
    m_centreAll->setEnabled(false);
    QHBoxLayout *fitRow = new QHBoxLayout();
    fitRow->addWidget(m_deviceFit, 1);
    fitRow->addWidget(m_centreAll, 0, Qt::AlignTop);
    layout->addLayout(fitRow);
    connect(m_centreAll, &QPushButton::clicked, this, [this]() {
        for (const auto& c : m_fitCentres) {
            ChannelWebAPIUtils::setCenterFrequency(static_cast<unsigned int>(c.first), c.second);
        }
        // the devices take it a moment later
        QTimer::singleShot(300, this, [this]() { showDeviceFit(); });
    });

    m_networks = makeTable(page, {"State", "Name", "System", "Country", "Y1", "Area", "Carriers", "Devices"});
    m_networks->horizontalHeaderItem(NetDevices)->setToolTip("The device sets of the network: the receiver (R) and the transmitter (T)");
    m_networks->horizontalHeaderItem(NetOn)->setToolTip("Tick: the network goes on the air while the tester runs (switch "
        "one on or off without touching the others). The text: what it does now, and why it is off with the fix "
        "(e.g. the frequency to centre a device on)");
    m_networks->setToolTip("The networks of the tester; double click to edit one, right click to copy a cell. "
        "Right click on the header: show or hide columns; drag a header to move a column");
    CellularColumns::setup(m_networks, &m_settings.m_networkColumnIndexes, &m_settings.m_networkColumnSizes,
        {"    centre the transmitter on 880.7250 MHz", "Y1=8 test", "NMT-450", "FI - Finland", "8 (test)", "12", "10:cctc, 18:tc:1", "R10 / T11"});
    copyMenu(m_networks);
    layout->addWidget(m_networks);
    QToolButton *add = iconButton(nullptr, ":/plus.png", "Add a network from a preset (a system with its usual carriers: AMPS system A or B, "
        "TACS band A or B, JTACS, NMT-450, NMT-900); its settings open, everything can be changed there; it is off until switched on");
    QToolButton *edit = iconButton(nullptr, ":/edit.png", "Edit the settings of the selected network");
    QToolButton *remove = iconButton(nullptr, ":/bin.png", "Remove the selected network (it stops if it runs)");
    layout->addWidget(flowRow(page, {add, edit, remove}));

    connect(m_networks, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
        const QTableWidgetItem *item = m_networks->item(row, NetName);
        if (item && col != NetOn) {
            editNetwork(item->data(Qt::UserRole).toInt());
        }
    });
    connect(m_networks, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (!m_doApplySettings || item->column() != NetOn) {
            return;
        }
        const QTableWidgetItem *name = m_networks->item(item->row(), NetName);
        const int id = name ? name->data(Qt::UserRole).toInt() : 0;
        for (CellularNetworkSettings& n : m_settings.m_networks)
        {
            if (n.m_id == id && n.m_enabled != (item->checkState() == Qt::Checked))
            {
                n.m_enabled = item->checkState() == Qt::Checked;
                applySettings();
                // a network switched off sends no more reports: its state, the summary and the
                // carriers change now
                showNetworkStates();
                showSummary();
                showCarriers();
            }
        }
    });
    // a network of a preset: its system, carriers and identification, then its dialog for the rest
    connect(add, &QToolButton::clicked, this, [this, add]() {
        if (m_settings.m_networks.size() >= CellularSettings::kMaxNetworks)
        {
            QToolTip::showText(add->mapToGlobal(QPoint(0, add->height())),
                QString("At most %1 networks: the settings keep no more").arg(CellularSettings::kMaxNetworks), add);
            return;
        }
        QMenu menu(this);
        menu.setToolTipsVisible(true);
        for (const CellularNetworkSettings::Preset& p : CellularNetworkSettings::presets())
        {
            QAction *action = menu.addAction(p.label);
            action->setData(QString(p.key));
            action->setToolTip(p.about);
        }
        const QAction *chosen = menu.exec(add->mapToGlobal(QPoint(0, add->height())));
        if (!chosen) {
            return;
        }
        CellularNetworkSettings& n = m_settings.addNetwork();
        const int id = n.m_id;
        n.applyPreset(chosen->data().toString());
        // not the name of a network there is
        QStringList names;
        for (const CellularNetworkSettings& other : m_settings.m_networks) {
            if (other.m_id != id) {
                names.append(other.m_name);
            }
        }
        const QString base = n.m_name;
        for (int k = 2; names.contains(n.m_name); k++) {
            n.m_name = QString("%1 (%2)").arg(base).arg(k);
        }
        displaySettings();
        applySettings();
        if (!editNetwork(id))
        {
            // its dialog was cancelled: no network was wanted
            for (int i = 0; i < m_settings.m_networks.size(); i++)
            {
                if (m_settings.m_networks[i].m_id == id)
                {
                    m_settings.m_networks.removeAt(i);
                    break;
                }
            }
            m_status.remove(id);
            displaySettings();
            applySettings();
            showCarriers();
            showSummary();
        }
    });
    connect(edit, &QToolButton::clicked, this, [this]() {
        if (const int id = selectedNetwork()) {
            editNetwork(id);
        }
    });
    connect(remove, &QToolButton::clicked, this, [this]() {
        const int id = selectedNetwork();
        if (!id || QMessageBox::question(this, "Remove network", QString("Remove the network %1?").arg(networkName(id)))
                != QMessageBox::Yes) {
            return;
        }
        for (int i = 0; i < m_settings.m_networks.size(); i++)
        {
            if (m_settings.m_networks[i].m_id == id)
            {
                m_settings.m_networks.removeAt(i);
                break;
            }
        }
        m_status.remove(id);
        displaySettings();
        applySettings();
        showCarriers();
        showSummary();
    });
    return page;
}

QWidget *CellularGUI::buildCarriers()
{
    QWidget *page = new QWidget(m_tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);

    m_strip = new CellularBandStrip(page);
    layout->addWidget(m_strip);
    m_carriers = makeTable(page, {"Network", "Ch", "Type", "Down MHz", "Up MHz", "State", "Rx dB", "Tx ms", "Empty", "Phone"});
    m_carriers->horizontalHeaderItem(CarTxFill)->setToolTip("Milliseconds of audio in the transmit queue");
    m_carriers->horizontalHeaderItem(CarUnderruns)->setToolTip("Times the transmit queue ran empty: the transmit lead is too small");
    m_carriers->setToolTip("The carriers of the networks on the air. Red: it cannot go on the air, with the reason. "
        "Right click to copy a cell. Right click on the header: show or hide columns; drag a header to move a column");
    CellularColumns::setup(m_carriers, &m_settings.m_carrierColumnIndexes, &m_settings.m_carrierColumnSizes,
        {"Y1=8 test", "123", "CC/TC", "463.4250", "453.4250", "roaming: confirm", "-100.0", "1000", "0", "1234567"});
    copyMenu(m_carriers);
    layout->addWidget(m_carriers);
    return page;
}

void CellularGUI::openSip()
{
    QList<QPair<int, QString>> networks;
    for (const CellularNetworkSettings& n : m_settings.m_networks) {
        networks.append({n.m_id, n.m_name});
    }
#ifdef CELLULAR_SIP
    const bool available = true;
#else
    const bool available = false;
#endif
    CellularSipDialog dialog(m_settings.m_sip, networks, m_settings.m_sip.m_enabled ? m_sipStatus : QString(), available, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    m_settings.m_sip = dialog.sip();
    showSip();
    applySettings();
}

void CellularGUI::showSip()
{
    const CellularSip& s = m_settings.m_sip;
    QFont font = m_sipButton->font();
    font.setBold(s.m_enabled);
    m_sipButton->setFont(font);
    // its state in colour (0 off, 1 not confirmed, 2 working, 3 not working), its calls in the text
    const int health = s.m_enabled ? m_sipHealth : 0;
    m_sipButton->setText(health != 0 && m_sipCalls > 0 ? QString("SIP %1").arg(m_sipCalls) : QString("SIP"));
    m_sipButton->setStyleSheet(health == 2 ? "QToolButton { background-color: rgb(40,120,40); }"
        : health == 1 ? "QToolButton { background-color: rgb(150,110,20); }"
        : health == 3 ? "QToolButton { background-color: rgb(160,40,40); }"
        : QString());
    QString tip = "The SIP connection of the networks (a rule to SIP in a dialplan calls out by it): ";
    if (!s.m_enabled) {
        tip += "off";
    } else {
        tip += QString("%1 %2, %3").arg(s.m_mode == CellularSip::ModeAccount ? "account at" : "trunk to").arg(s.m_server)
            .arg(m_sipStatus.isEmpty() ? QString("not running") : m_sipStatus);
        tip += health == 2 ? QString("\nGreen: working (registered, or the peer answered or sent something)")
            : health == 1 ? QString("\nAmber: on, not confirmed yet (registering, or a trunk whose peer has not been heard: "
                "its keep-alive is off, or it has not answered yet)")
            : health == 3 ? QString("\nRed: not working (registration refused or timed out, the peer did not answer, or "
                "the connection could not start)")
            : QString("\nNot running (the tester is stopped)");
        if (m_sipCalls > 0) {
            tip += QString("\n%1 SIP call%2 up").arg(m_sipCalls).arg(m_sipCalls == 1 ? "" : "s");
        }
    }
    m_sipButton->setToolTip(tip);
}

void CellularGUI::openSettings()
{
    QDialog dialog(this);
    dialog.setWindowTitle("Cellular options");
    QFormLayout *form = new QFormLayout(&dialog);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    QSpinBox *lead = new QSpinBox(&dialog);
    lead->setRange(20, 1000);
    lead->setSuffix(" ms");
    lead->setValue(m_settings.m_leadMs);
    lead->setToolTip("How far the transmitters run ahead of the receivers. It is part of the round trip "
        "(keep the round trip below 300 ms); too little and the transmitters run empty. Taken when the tester starts");
    form->addRow("Transmit lead", lead);
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() == QDialog::Accepted && lead->value() != m_settings.m_leadMs)
    {
        m_settings.m_leadMs = lead->value();
        applySettings();
    }
}

// The dialog edits a copy; settings that came meanwhile are kept, the network is found again by its id.
// true when the dialog was taken with OK
bool CellularGUI::editNetwork(int id)
{
    const CellularNetworkSettings *current = m_settings.network(id);

    if (!current) {
        return false;
    }
    // the channels other networks take on the same receiver or transmitter; a channel number is a
    // frequency only in its plan: networks of the same system (NMT: and country)
    QMap<int, QString> others;
    for (const CellularNetworkSettings& n : m_settings.m_networks)
    {
        if (n.m_id == id || (n.m_rxDeviceSetIndex != current->m_rxDeviceSetIndex && n.m_txDeviceSetIndex != current->m_txDeviceSetIndex)) {
            continue;
        }
        if (n.m_system != current->m_system || (!current->isAmpsFamily() && n.m_country != current->m_country)) {
            continue;
        }
        if (current->isAmpsFamily())
        {
            std::vector<modemamps::AmpsCarrierConfig> carriers;
            QString error;
            CellularNetworkSettings::parseAmpsCarriers(n.m_carriers, 0, carriers, error);
            for (const modemamps::AmpsCarrierConfig& c : carriers) {
                others[c.channel] = n.m_name;
            }
            continue;
        }
        std::vector<modemnmt::NmtCarrierConfig> carriers;
        QString error;
        if (CellularNetworkSettings::parseCarriers(n.m_carriers, carriers, error) || !carriers.empty())
        {
            for (const modemnmt::NmtCarrierConfig& c : carriers) {
                others[c.channel] = n.m_name;
            }
        }
    }
    CellularNetworkDialog dialog(*current, others, this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const auto it = std::find_if(m_settings.m_networks.begin(), m_settings.m_networks.end(),
        [id](const CellularNetworkSettings& n) { return n.m_id == id; });
    if (it != m_settings.m_networks.end())
    {
        dialog.getSettings(*it);
        displaySettings();
        applySettings();
    }
    return true;
}

int CellularGUI::selectedNetwork() const
{
    // the highlighted row (the current index is not always set: rows are selected by the program too)
    const QModelIndexList rows = m_networks->selectionModel()->selectedRows();
    const int row = rows.isEmpty() ? m_networks->currentRow() : rows.first().row();
    const QTableWidgetItem *item = row >= 0 ? m_networks->item(row, NetName) : nullptr;

    return item ? item->data(Qt::UserRole).toInt() : 0;
}

QString CellularGUI::networkName(int id) const
{
    const CellularNetworkSettings *n = m_settings.network(id);

    return n ? n->m_name : QString("network %1").arg(id);
}

// ---- the console: the operator's own phone ----

QWidget *CellularGUI::buildConsole()
{
    QWidget *page = new QWidget(m_tabs);
    m_consolePage = page;
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(4, 4, 4, 4);

    // what it does now
    QHBoxLayout *stateRow = new QHBoxLayout();
    m_consoleBell = new QLabel(page);
    m_consoleBell->setPixmap(QIcon(":/bell_line.png").pixmap(16, 16));
    // one line whatever it says: the rows under it never move
    m_consoleState = new QLabel(page);
    m_consoleState->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_consoleState->setMinimumWidth(0);
    stateRow->addWidget(m_consoleBell);
    stateRow->addWidget(m_consoleState, 1);
    // its own number: a network number, the country digit and six digits
    m_consoleOwn = new QLineEdit(page);
    m_consoleOwn->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{7}"), m_consoleOwn));
    m_consoleOwn->setFixedWidth(m_consoleOwn->fontMetrics().horizontalAdvance("00000000") + 12);
    m_consoleOwn->setToolTip("The console's own number (7 digits, as a phone's): the phones call it on every "
        "network on the air, and its calls and messages come from it");
    // "Idle. Console number [1000001]": the number where it is read
    QLabel *own = new QLabel("Console number", page);
    stateRow->addWidget(own);
    stateRow->addWidget(m_consoleOwn);
    layout->addLayout(stateRow);
    // the phone of the call (two lines) and its touch tones (one): their room is always kept
    m_consoleRadio = new QLabel(page);
    m_consoleRadio->setToolTip("The phone of the call as the network hears it (as in Mobiles): its state, channel, "
        "power level and signal. The call's meters and log are in the Call section");
    m_consoleRadio->setFixedHeight(m_consoleRadio->fontMetrics().lineSpacing() * 2 + 2);
    m_consoleRadio->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(m_consoleRadio);
    m_consoleKeys = new QLabel(page);
    m_consoleKeys->setToolTip("Touch tones the phone sent in the call (in-band DTMF), as they come");
    m_consoleKeys->setFixedHeight(m_consoleKeys->fontMetrics().lineSpacing() + 2);
    m_consoleKeys->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(m_consoleKeys);

    // the number and the pad
    QHBoxLayout *numberRow = new QHBoxLayout();
    m_consoleNumber = new QLineEdit(page);
    m_consoleNumber->setPlaceholderText("number");
    m_consoleNumber->setToolTip("The number to call: a phone (NMT: country digit and six digits, AMPS: ten digits) "
        "or any other number (where the dialplan of its network sends it). In a call the pad sends touch tones");
    QFont big = m_consoleNumber->font();
    big.setPointSizeF(big.pointSizeF() * 1.5);
    m_consoleNumber->setFont(big);
    QToolButton *back = new QToolButton(page);
    back->setText(QString(QChar(0x232B)));
    back->setToolTip("Delete the last digit");
    // the phones of the book to pick the number from, the list made when it opens
    QToolButton *pick = new QToolButton(page);
    pick->setText(QString(QChar(0x25BE)));
    pick->setPopupMode(QToolButton::InstantPopup);
    pick->setToolTip("Pick a phone of the book (Mobiles): its number goes into the field");
    QMenu *phones = new QMenu(pick);
    pick->setMenu(phones);
    connect(phones, &QMenu::aboutToShow, this, [this, phones]() {
        phones->clear();
        for (const modemnmt::NmtPhoneRecord *r : m_book.all())
        {
            const QString number = QString::fromStdString(r->number);
            const QString name = QString::fromStdString(r->value(modemnmt::NmtPhoneRecord::Name));
            const QString system = CellularNetworkSettings::systemName(CellularNetworkSettings::systemOf(r->system));
            phones->addAction(name.isEmpty() ? QString("%1  (%2)").arg(number).arg(system)
                : QString("%1  %2  (%3)").arg(name).arg(number).arg(system), this, [this, number]() {
                m_consoleNumber->setText(number);
            });
        }
        if (phones->isEmpty()) {
            phones->addAction("No phones in the book")->setEnabled(false);
        }
    });
    numberRow->addWidget(m_consoleNumber, 1);
    numberRow->addWidget(pick);
    numberRow->addWidget(back);
    layout->addLayout(numberRow);
    m_consoleNetwork = new QComboBox(page);
    m_consoleNetwork->setToolTip("The network the console calls on. By the number: the network the phone was heard "
        "on, else the first on the air with numbers like it (NMT 7 digits, AMPS 10). The rows below are those of "
        "the system the call goes to (AMPS: no SMS, the count of waiting messages); greyed out until that is known");
    QFormLayout *networkRow = new QFormLayout();
    networkRow->addRow("Call on", m_consoleNetwork);
    layout->addLayout(networkRow);

    QGridLayout *pad = new QGridLayout();
    pad->setSpacing(3);
    const char *keys = "123456789*0#";
    for (int i = 0; i < 12; i++)
    {
        const QChar key(keys[i]);
        QToolButton *b = new QToolButton(page);
        b->setText(key);
        b->setFont(big);
        b->setMinimumSize(40, 32);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        pad->addWidget(b, i / 3, i % 3);
        connect(b, &QToolButton::clicked, this, [this, key]() { consoleKey(key); });
    }
    layout->addLayout(pad);

    // the call, then the audio: as SDRangel's NFM demodulator and modulator (left: on/off, right: the device)
    // as on a phone: the green key calls, or answers the call that rings; the red one hangs up or refuses
    m_consoleCall = new QToolButton(page);
    m_consoleCall->setMinimumWidth(64);
    m_consoleHangUp = new QToolButton(page);
    m_consoleHangUp->setText("Hang up");
    m_consoleHangUp->setMinimumWidth(64);
    m_consoleHangUp->setToolTip("Hang up, or refuse the call that rings");
    m_consoleFlash = new QToolButton(page);
    m_consoleFlash->setText("F");
    m_consoleFlash->setMaximumWidth(22);
    m_consoleFlash->setEnabled(false);
    m_consoleFlash->setToolTip("Flash (register recall): sends the flash signal to the network, in a connected call. "
        "The network logs it");
    m_consoleSpeakerMute = new QToolButton(page);
    QIcon sound;
    sound.addFile(":/sound_on.png", QSize(), QIcon::Normal, QIcon::Off);
    sound.addFile(":/sound_off.png", QSize(), QIcon::Normal, QIcon::On);
    m_consoleSpeakerMute->setIcon(sound);
    m_consoleSpeakerMute->setCheckable(true);
    m_consoleVolume = new QSpinBox(page);
    m_consoleVolume->setRange(-40, 0);
    m_consoleVolume->setSuffix(" dB");
    m_consoleVolume->setToolTip("The speaker's level, at most 0 dB");
    m_consoleMicOn = new ButtonSwitch(page);
    m_consoleMicOn->setIcon(QIcon(":/microphone.png"));
    m_consoleMicOn->setCheckable(true);
    m_consoleGain = new QSpinBox(page);
    m_consoleGain->setRange(-20, 20);
    m_consoleGain->setSuffix(" dB");
    m_consoleGain->setToolTip("The microphone's gain");
    m_consoleAuto = new ButtonSwitch(page);
    m_consoleAuto->setText("AUTO");
    m_consoleAuto->setToolTip("Auto answer: a call to the console is answered at once, without ringing "
        "(tests without anyone at the PC)");
    layout->addWidget(flowRow(page, {m_consoleCall, m_consoleHangUp, m_consoleAuto, m_consoleFlash,
        m_consoleSpeakerMute, m_consoleVolume, m_consoleMicOn, m_consoleGain}));
    CRightClickEnabler *speakerRight = new CRightClickEnabler(m_consoleSpeakerMute);
    connect(speakerRight, &CRightClickEnabler::rightClick, this, [this](const QPoint& p) { consoleDevice(p, false); });
    CRightClickEnabler *micRight = new CRightClickEnabler(m_consoleMicOn);
    connect(micRight, &CRightClickEnabler::rightClick, this, [this](const QPoint& p) { consoleDevice(p, true); });

    // messages to the number
    QFormLayout *form = new QFormLayout();
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    // the text over the window's width, the send key at its end
    m_consoleSmsRow = new QWidget(page);
    QHBoxLayout *smsRow = new QHBoxLayout(m_consoleSmsRow);
    smsRow->setContentsMargins(0, 0, 0, 0);
    m_consoleSms = new QLineEdit(page);
    m_consoleSms->setPlaceholderText("text");
    QToolButton *sms = iconButton(page, ":/sms.png", "Send the text as a short message from the console's number");
    smsRow->addWidget(new QLabel("SMS", page));
    smsRow->addWidget(m_consoleSms, 1);
    smsRow->addWidget(codepageTableButton(page, m_consoleSms, [this]() { return networkOfPhone(consoleTarget()); }));
    smsRow->addWidget(sms);
    layout->addWidget(m_consoleSmsRow);
    connect(m_consoleSms, &QLineEdit::returnPressed, sms, &QToolButton::click);
    // messages waiting, in one place: NMT the indicators (one message with the flags ticked), AMPS
    // the count (0 clears); delivered when the phone can take it
    QWidget *mwi = new QWidget(page);
    QHBoxLayout *mwiLayout = new QHBoxLayout(mwi);
    mwiLayout->setContentsMargins(0, 0, 0, 0);
    m_consoleMwiNmt = indicatorRow(mwi, [this](int flags) {
        const QString number = consoleTarget();
        if (!number.isEmpty()) {
            requestAction(networkOfPhone(number), number, Cellular::MsgAction::Mwi, QString(), flags);
        }
    });
    m_consoleMwiCount = new QSpinBox(mwi);
    m_consoleMwiCount->setRange(0, 31);
    m_consoleMwiCount->setValue(1);
    m_consoleMwiCount->setSpecialValueText("0 (clear)");
    m_consoleMwiCount->setToolTip("How many messages wait (MSG_TYPE, TIA/EIA-553-A Table 3.7.1-1); 0 clears the indicator");
    QToolButton *mwiSend = new QToolButton(mwi);
    mwiSend->setText("Send");
    mwiSend->setToolTip("The message waiting order to the phone (AMPS): on the control channel when idle, on its voice "
        "channel in a call");
    m_consoleMwiAmps = new QWidget(mwi);
    QHBoxLayout *ampsLayout = new QHBoxLayout(m_consoleMwiAmps);
    ampsLayout->setContentsMargins(0, 0, 0, 0);
    ampsLayout->addWidget(m_consoleMwiCount);
    ampsLayout->addWidget(mwiSend);
    mwiLayout->addWidget(m_consoleMwiNmt);
    mwiLayout->addWidget(m_consoleMwiAmps);
    mwiLayout->addStretch(1);
    m_consoleMwiAmps->hide();
    connect(mwiSend, &QToolButton::clicked, this, [this]() {
        const QString number = consoleTarget();
        if (!number.isEmpty()) {
            requestAction(networkOfPhone(number), number, Cellular::MsgAction::Mwi, QString(), m_consoleMwiCount->value());
        }
    });
    form->addRow("Messages waiting", mwi);
    layout->addLayout(form);

    // the call with a phone: what the network can do to it (as the Test tab)
    m_consoleInCall = new QWidget(page);
    QFormLayout *inCall = new QFormLayout(m_consoleInCall);
    inCall->setContentsMargins(0, 0, 0, 0);
    m_consoleChannel = new QComboBox(m_consoleInCall);
    m_consoleChannel->setToolTip("The voice (traffic) channel to move the call to: one of the network's, or any free one");
    QToolButton *move = iconButton(m_consoleInCall, ":/swap.png",
        "Move the call to that voice channel (switching a call in progress, NMT Doc 450-1 4.4.1.4)");
    inCall->addRow("Voice channel", flowRow(m_consoleInCall, {m_consoleChannel, move}));
    m_consolePower = new QComboBox(m_consoleInCall);
    m_consolePower->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    powerLevels(m_consolePower, false);
    QToolButton *power = iconButton(m_consoleInCall, ":/antenna.png", "Order the power level");
    inCall->addRow("Power", flowRow(m_consoleInCall, {m_consolePower, power}));
    layout->addWidget(m_consoleInCall);
    connect(move, &QToolButton::clicked, this, [this]() {
        requestAction(m_consoleReport.m_network, m_consoleReport.m_peer, Cellular::MsgAction::Move, QString(), m_consoleChannel->currentData().toInt());
    });
    connect(power, &QToolButton::clicked, this, [this]() {
        requestAction(m_consoleReport.m_network, m_consoleReport.m_peer, Cellular::MsgAction::Power, QString(),
            m_consolePower->currentData().toInt());
    });

    // its settings
    layout->addStretch(1);

    connect(back, &QToolButton::clicked, this, [this]() { m_consoleNumber->backspace(); });
    // the rows of the number's system as it is typed
    connect(m_consoleNumber, &QLineEdit::textChanged, this, [this]() { showConsole(); });
    // the network to call on decides the rows of its system (AMPS: no SMS, its messages waiting count)
    connect(m_consoleNetwork, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { showConsole(); });
    connect(m_consoleNumber, &QLineEdit::returnPressed, this, [this]() {
        if (!m_consoleNumber->text().isEmpty()) {
            requestAction(m_consoleNetwork->currentData().toInt(), m_consoleNumber->text(), Cellular::MsgAction::ConsoleDial, QString(), 0);
        }
    });
    connect(m_consoleCall, &QToolButton::clicked, this, [this]() {
        if (m_consoleReport.m_state == Cellular::MsgReportConsole::Incoming) {
            requestAction(0, QString(), Cellular::MsgAction::ConsoleAnswer, QString(), 0);
        } else if (!m_consoleNumber->text().isEmpty()) {
            requestAction(m_consoleNetwork->currentData().toInt(), m_consoleNumber->text(), Cellular::MsgAction::ConsoleDial, QString(), 0);
        }
    });
    connect(m_consoleFlash, &QToolButton::clicked, this, [this]() {
        requestAction(0, QString(), Cellular::MsgAction::ConsoleFlash, QString(), 0);
    });
    connect(m_consoleHangUp, &QToolButton::clicked, this, [this]() {
        requestAction(0, QString(), Cellular::MsgAction::ConsoleHangUp, QString(), 0);
    });
    connect(sms, &QToolButton::clicked, this, [this]() {
        const QString text = m_consoleSms->text();
        if (!consoleTarget().isEmpty() && !text.isEmpty()) {
            requestAction(m_consoleNetwork->currentData().toInt(), consoleTarget(), Cellular::MsgAction::ConsoleSms, text, 0);
        }
    });
    auto changed = [this]() {
        if (!m_doApplySettings) {
            return;
        }
        CellularConsole& c = m_settings.m_console;
        c.m_number = m_consoleOwn->text().trimmed();
        c.m_speakerMute = m_consoleSpeakerMute->isChecked();
        c.m_micMute = !m_consoleMicOn->isChecked();
        c.m_volumeDb = m_consoleVolume->value();
        c.m_micGainDb = m_consoleGain->value();
        c.m_autoAnswer = m_consoleAuto->isChecked();
        applySettings();
    };
    connect(m_consoleOwn, &QLineEdit::editingFinished, this, changed);
    connect(m_consoleSpeakerMute, &QToolButton::toggled, this, changed);
    connect(m_consoleMicOn, &QToolButton::toggled, this, changed);
    connect(m_consoleVolume, QOverload<int>::of(&QSpinBox::valueChanged), this, changed);
    connect(m_consoleGain, QOverload<int>::of(&QSpinBox::valueChanged), this, changed);
    connect(m_consoleAuto, &QToolButton::toggled, this, changed);
    showConsole();
    return page;
}

// The phone in the console's call, as its row in Mobiles shows it.
QString CellularGUI::radioOf(const QString& number) const
{
    for (int row = 0; row < m_phones->rowCount() && !number.isEmpty(); row++)
    {
        const QTableWidgetItem *item = m_phones->item(row, MobileName);
        const QTableWidgetItem *network = m_phones->item(row, MobileNetwork);
        const QTableWidgetItem *state = m_phones->item(row, MobileState);
        if (item && state && item->data(CellularMobileRole::Number).toString() == number) {
            return network && !network->text().isEmpty() ? network->text() + ": " + state->text() : state->text();
        }
    }
    return QString();
}

void CellularGUI::showConsoleRadio()
{
    const QString text = m_consoleReport.m_state != Cellular::MsgReportConsole::Idle ? radioOf(m_consoleReport.m_peer) : QString();
    m_consoleRadio->setText(text);
}

// the speaker's or microphone's device, as SDRangel's channels select theirs
void CellularGUI::consoleDevice(const QPoint& p, bool input)
{
    CellularConsole& c = m_settings.m_console;
    AudioSelectDialog select(DSPEngine::instance()->getAudioDeviceManager(), input ? c.m_microphone : c.m_speaker, input);
    select.move(p);
    new DialogPositioner(&select, false);
    select.exec();
    if (!select.m_selected) {
        return;
    }
    (input ? c.m_microphone : c.m_speaker) = select.m_audioDeviceName;
    showConsole();
    applySettings();
}

// the number the console's messages go to: the phone of its call, else the number typed
QString CellularGUI::consoleTarget() const
{
    return (m_consoleReport.m_state != Cellular::MsgReportConsole::Idle && !m_consoleReport.m_peer.isEmpty())
        ? m_consoleReport.m_peer : m_consoleNumber->text().trimmed();
}

int CellularGUI::networkOfPhone(const QString& number) const
{
    if (m_consoleReport.m_network && consoleTarget() == m_consoleReport.m_peer) {
        return m_consoleReport.m_network;
    }
    for (int row = 0; row < m_phones->rowCount(); row++)
    {
        const QTableWidgetItem *item = m_phones->item(row, MobileName);
        if (item && item->data(CellularMobileRole::Number).toString() == number) {
            return item->data(CellularMobileRole::Network).toInt();
        }
    }
    return m_status.isEmpty() ? 0 : m_status.firstKey();
}

// A key of the pad: a touch tone in a call, else a digit of the number.
void CellularGUI::consoleKey(QChar key)
{
    if (m_consoleReport.m_state == Cellular::MsgReportConsole::Connected) {
        requestAction(0, QString(), Cellular::MsgAction::ConsoleDigit, QString(key), 0);
    } else {
        m_consoleNumber->insert(QString(key));
    }
}

void CellularGUI::showConsole()
{
    const CellularConsole& c = m_settings.m_console;
    const bool apply = m_doApplySettings;
    m_doApplySettings = false;
    if (!m_consoleOwn->hasFocus()) {
        m_consoleOwn->setText(c.m_number);
    }
    m_consoleSpeakerMute->setChecked(c.m_speakerMute);
    m_consoleMicOn->setChecked(!c.m_micMute);
    const auto deviceName = [](const QString& name) {
        return name.isEmpty() || name == AudioDeviceManager::m_defaultDeviceName ? QString("the default device") : name;
    };
    m_consoleSpeakerMute->setToolTip(QString("Left: mute/unmute the speaker (also listening in). Right: select the "
        "audio output device (now %1)").arg(deviceName(c.m_speaker)));
    m_consoleMicOn->setToolTip(QString("Left: microphone on/off (touch tones still go). Right: select the audio "
        "input device (now %1)").arg(deviceName(c.m_microphone)));
    m_consoleVolume->setValue(c.m_volumeDb);
    m_consoleGain->setValue(c.m_micGainDb);
    m_consoleAuto->setChecked(c.m_autoAnswer);
    m_doApplySettings = apply;

    using R = Cellular::MsgReportConsole;
    const ConsoleView& r = m_consoleReport;
    const qint64 s = r.m_since.isValid() ? r.m_since.secsTo(QDateTime::currentDateTime()) : 0;
    const QString time = QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
    QString text;
    switch (r.m_state)
    {
    case R::Idle: text = "Idle."; break;
    case R::Calling: text = QString("Calling %1: paging").arg(r.m_peer); break;
    case R::Ringback: text = QString("Calling %1: it rings").arg(r.m_peer); break;
    case R::Incoming: text = QString("<b>%1 calls the console</b>").arg(r.m_peer); break;
    case R::Connected: text = QString("In a call with %1, %2").arg(r.m_peer).arg(time); break;
    }
    if (r.m_network && r.m_state != R::Idle) {
        text += QString(" (%1)").arg(networkName(r.m_network));
    }
    m_consoleState->setText(text);
    m_consoleBell->setPixmap(QIcon(r.m_state == R::Incoming ? ":/bell_red.png" : ":/bell_line.png").pixmap(16, 16));
    m_consoleKeys->setText(r.m_keys.isEmpty() ? QString() : QString("Tones from %1: %2").arg(r.m_peer).arg(r.m_keys));
    // the green key: dark idle (call), bright while a call rings (answer), mid in a call;
    // the red key red while there is a call; the speaker green while a call is heard
    const bool ringing = r.m_state == R::Incoming;
    const bool inCall = r.m_state != R::Idle;
    m_consoleCall->setText(ringing ? "Answer" : "Call");
    m_consoleCall->setToolTip(ringing ? "Answer the call that rings" : "Call the number");
    m_consoleCall->setEnabled(r.m_state == R::Idle || ringing);
    m_consoleCall->setStyleSheet(ringing ? "QToolButton { background-color: rgb(40,200,40); color: black; font-weight: bold; }"
        : inCall ? "QToolButton { background-color: rgb(40,120,40); }"
        : "QToolButton { background-color: rgb(30,80,30); }");
    m_consoleHangUp->setEnabled(inCall);
    m_consoleFlash->setEnabled(r.m_state == R::Connected);
    m_consoleHangUp->setStyleSheet(inCall ? "QToolButton { background-color: rgb(200,40,40); }"
        : "QToolButton { background:rgb(79,79,79); }");
    m_consoleSpeakerMute->setStyleSheet(inCall && !c.m_speakerMute ? "QToolButton { background-color : green; }"
        : "QToolButton { background:rgb(79,79,79); }");
    // with a phone in the call: its orders (only a phone number has a call on a channel)
    // always there (rows never move), usable only in a call with a phone
    // a phone of NMT (7 digits) or AMPS (10 digits); the console's own number and other numbers have no channel
    const bool peerIsPhone = (r.m_peer.size() == 7 || r.m_peer.size() == 10) && r.m_peer != c.m_number;
    m_consoleInCall->setEnabled(r.m_state == R::Connected && peerIsPhone);
    if (r.m_network) {
        voiceChannels(m_consoleChannel, r.m_network);
    }
    // the rows of the phone the console is on (in a call) or dials, of its system
    // (AMPS has no short messages): the network of the call, else the network chosen to call on, else
    // the number (10 digits AMPS, 7 NMT); not known (By the number with another number or none): the
    // indicators of a phone are greyed out. A short message goes to an NMT phone only (7 digits, or
    // an NMT network chosen before the number is typed); AMPS has none, another number is not a phone
    const QString target = consoleTarget();
    const int network = (r.m_state != R::Idle && r.m_network) ? r.m_network : m_consoleNetwork->currentData().toInt();
    const bool known = network || target.size() == 10 || target.size() == 7;
    const bool amps = network ? isAmpsNetwork(network) : target.size() == 10;
    m_consoleMwiNmt->setEnabled(known);
    m_consoleMwiAmps->setEnabled(known);
    powerLevels(m_consolePower, amps);
    m_consoleMwiNmt->setVisible(!amps);
    m_consoleMwiAmps->setVisible(amps);
    // NMT names it a traffic channel, AMPS a voice channel
    if (const QFormLayout *form = qobject_cast<QFormLayout*>(m_consoleInCall->layout())) {
        if (QLabel *label = qobject_cast<QLabel*>(form->labelForField(m_consoleChannel->parentWidget()))) {
            label->setText(amps ? "Voice channel" : "Traffic channel");
        }
    }
    const bool nmtPhone = !amps && (target.isEmpty() ? network != 0 : target.size() == 7);
    m_consoleSmsRow->setEnabled(nmtPhone);
    m_consoleSmsRow->setToolTip(amps ? "AMPS has no short messages: the Test tab's call waiting info shows a text on "
        "the phone in its call"
        : nmtPhone ? QString() : "Short messages go to an NMT phone: its country digit and six digits");
}

// "Table": the codepage of the SMS of a network as a table to click characters into a text field (as the
// paging composer)
QToolButton *CellularGUI::codepageTableButton(QWidget *parent, QLineEdit *field, const std::function<int()>& network)
{
    QToolButton *button = new QToolButton(parent);
    button->setText("Table");
    button->setToolTip("The table of the SMS codepage of the network: click a character to insert it; <0xNN> sends the code NN");
    PagingCodepageTable *table = new PagingCodepageTable(parent);
    connect(button, &QToolButton::clicked, this, [this, table, button, network]() {
        const CellularNetworkSettings *n = m_settings.network(network());
        const RadioPagingCharset::Key key = CellularSmsText::keyOf(n ? n->m_smsCodepage : QString());
        table->setCodepage(CellularSmsText::codepage(key));
        table->popup(button);
    });
    connect(table, &PagingCodepageTable::codeSelected, this, [field](const QString& text) {
        field->insert(text);
        field->setFocus();
    });
    return button;
}

void CellularGUI::requestAction(int network, const QString& number, int action, const QString& text, int value)
{
    m_cellular->getInputMessageQueue()->push(Cellular::MsgAction::create(network,
        static_cast<Cellular::MsgAction::Action>(action), number, text, value));
}

void CellularGUI::phoneMenu(const QPoint& pos)
{
    const QTableWidgetItem *item = m_phones->itemAt(pos);
    const QTableWidgetItem *numberItem = item ? m_phones->item(item->row(), MobileName) : nullptr;

    if (!numberItem) {
        return;
    }
    const QString number = numberItem->data(CellularMobileRole::Number).toString();
    const modemcellular::Standard system = static_cast<modemcellular::Standard>(numberItem->data(CellularMobileRole::System).toInt());
    // the network that heard it last acts; a phone no network heard: the one of the Test tab
    const int heardOn = numberItem->data(CellularMobileRole::Network).toInt();
    const int network = heardOn ? heardOn : m_testNetwork->currentData().toInt();
    QMenu menu(this);

    menu.addAction("Record...", this, [this, system, number]() { editMobile(system, number); });
    menu.addAction("Copy number", this, [number]() { QGuiApplication::clipboard()->setText(number); });
    menu.addSeparator();
    menu.addAction("Call", this, [=]() { requestAction(network, number, Cellular::MsgAction::Call, QString(), 0); });
    menu.addAction("Hang up", this, [=]() { requestAction(network, number, Cellular::MsgAction::HangUp, QString(), 0); });
    menu.addAction("Release", this, [=]() { requestAction(network, number, Cellular::MsgAction::Release, QString(), 0); });
    menu.addSeparator();
    if (isAmpsNetwork(network))
    {
        // AMPS has no short messages: a text the phone shows in its call
        menu.addAction("Call waiting info...", this, [=]() {
            bool ok = false;
            const QString text = QInputDialog::getText(this, "Call waiting info",
                QString("Text %1 shows in its call (up to 33 characters)").arg(number), QLineEdit::Normal, QString(), &ok);
            if (ok) {
                requestAction(network, number, Cellular::MsgAction::FlashInfo, text, 0);
            }
        });
    }
    else
    {
        menu.addAction("SMS...", this, [=]() {
            bool ok = false;
            const QString text = QInputDialog::getText(this, "SMS", QString("Short message to %1").arg(number), QLineEdit::Normal, QString(), &ok);
            if (ok) {
                requestAction(network, number, Cellular::MsgAction::Sms, text, 0);
            }
        });
        menu.addAction("Keep SMS...", this, [=]() {
            bool ok = false;
            const QString text = QInputDialog::getText(this, "Keep SMS", QString("Message the centre keeps for %1").arg(number),
                QLineEdit::Normal, QString(), &ok);
            if (ok) {
                requestAction(network, number, Cellular::MsgAction::Hold, text, 0);
            }
        });
    }
    const bool amps = modemcellular::ampsFamily(system);
    if (amps)
    {
        // AMPS, TACS, JTACS: the message waiting order with a count, 0 clears
        menu.addAction("Messages waiting...", this, [=]() {
            bool ok = false;
            const int count = QInputDialog::getInt(this, "Messages waiting",
                QString("How many messages wait for %1 (0 clears the indicator)").arg(number), 1, 0, 31, 1, &ok);
            if (ok) {
                requestAction(network, number, Cellular::MsgAction::Mwi, QString(), count);
            }
        });
    }
    else
    {
        QMenu *indicator = menu.addMenu("Messages waiting");
        indicator->setToolTipsVisible(true);
        for (const Indicator& i : kIndicators)
        {
            const int flags = i.flag;
            QAction *a = indicator->addAction(i.name, this, [=]() {
                requestAction(network, number, Cellular::MsgAction::Mwi, QString(), flags);
            });
            a->setToolTip(kIndicatorTip);
        }
    }
    QMenu *power = menu.addMenu("Power in call");
    for (const QPair<QString, int>& l : powerLevelList(amps))
    {
        const int level = l.second;
        power->addAction(l.first, this, [=]() {
            requestAction(network, number, Cellular::MsgAction::Power, QString(), level);
        });
    }
    menu.addAction("Move call to a free channel", this, [=]() {
        requestAction(network, number, Cellular::MsgAction::Move, QString(), 0);
    });
    menu.addSeparator();
    menu.addAction("Test this phone", this, [this, network, number]() {
        const int at = m_testNetwork->findData(network);
        if (at >= 0) {
            m_testNetwork->setCurrentIndex(at);
        }
        m_testPhone->setCurrentText(number);
        m_tabs->setCurrentIndex(TabTest);
    });
    menu.addAction("Forget", this, [this, system, number]() { forgetMobile(system, number); });
    menu.exec(m_phones->viewport()->mapToGlobal(pos));
}

// ---- the book ----

modemcellular::Standard CellularGUI::systemOf(int network) const
{
    const CellularNetworkSettings *n = m_settings.network(network);
    return n ? n->standard() : modemcellular::Standard::Nmt450;
}

// What the phone does on the networks now: the network that heard it last gives the state; how it
// was heard is in `line`. The network's name, and the other networks that know it, go into `place`
// when it is given (the Network column), else at the start of `line`.
QString CellularGUI::liveText(const QString& number, int& network, QColor& colour, QString& line,
    const modemnmt::NmtPhoneRecord *record, QString *place) const
{
    QDateTime last;
    QString state;
    QString name;
    QMap<int, QString> where;

    network = 0;
    colour = QColor(0x55, 0x55, 0x55);
    line.clear();
    if (place) {
        place->clear();
    }
    for (auto it = m_status.constBegin(); it != m_status.constEnd(); ++it)
    {
        for (const Cellular::MsgReportStatus::Phone& p : it->phones)
        {
            if (p.number != number) {
                continue;
            }
            where.insert(it.key(), networkName(it.key()) + (p.registered ? " (reg)" : ""));
            if (!network || (p.lastHeard.isValid() && (!last.isValid() || p.lastHeard > last)))
            {
                network = it.key();
                last = p.lastHeard;
                state = p.state.isEmpty() ? QString("idle") : p.state;
                name = networkName(it.key());
                line = p.lastHeard.isValid() ? QString("%1 dB%2, %3").arg(p.level, 0, 'f', 1)
                        .arg(p.power >= 0 ? QString(", power %1").arg(p.power) : QString())   // level in its frames
                        .arg(p.lastHeard.toString("HH:mm:ss")) : QString();
                // in a call green (AMPS "Conversation", NMT "speech"); being called or signalling amber
                colour = state.contains("conversation", Qt::CaseInsensitive) || state.contains("speech") ? QColor(0x3f, 0xbf, 0x5f)
                    : state.contains("ring") || state.contains("page", Qt::CaseInsensitive) || state.contains("Alerting")
                        || state.contains("is called") || state.contains("short message") ? QColor(0xe0, 0xa0, 0x30)
                    : p.registered ? QColor(0x4a, 0x8a, 0xd0) : QColor(0x9a, 0x9a, 0x9a);
            }
        }
    }
    if (!network)
    {
        // not heard by a network that runs: when a network heard it last, from the book
        if (record && record->lastSeenMs > 0)
        {
            const QDateTime seen = QDateTime::fromMSecsSinceEpoch(record->lastSeenMs);
            (place ? *place : line) = QString::fromStdString(record->lastSeenNetwork);
            return QString("last seen %1 %2").arg(seen.date().toString()).arg(seen.time().toString());
        }
        return "not seen";
    }
    where.remove(network);
    const QString also = where.isEmpty() ? QString() : " (also " + QStringList(where.values()).join(", ") + ")";
    if (place) {
        *place = name + also;
    } else {
        line = name + (line.isEmpty() ? QString() : ", " + line) + also;
    }
    return state;
}

int CellularGUI::mobileRow(modemcellular::Standard system, const QString& number) const
{
    for (int row = 0; row < m_phones->rowCount(); row++)
    {
        const QTableWidgetItem *item = m_phones->item(row, MobileName);
        if (item && item->data(CellularMobileRole::Number).toString() == number
            && item->data(CellularMobileRole::System).toInt() == static_cast<int>(system)) {
            return row;
        }
    }
    return -1;
}

// One row per phone, the book and the phones the networks hear. Rows stay where they are; new
// phones come at the end; a forgotten phone that no network hears goes.
void CellularGUI::showMobiles()
{
    struct Key { modemcellular::Standard system; QString number; };
    std::vector<Key> keys;
    const auto add = [&keys](modemcellular::Standard system, const QString& number) {
        if (std::none_of(keys.begin(), keys.end(), [&](const Key& k) { return k.system == system && k.number == number; })) {
            keys.push_back({system, number});
        }
    };
    for (const modemnmt::NmtPhoneRecord *r : m_book.all()) {
        add(r->system, QString::fromStdString(r->number));
    }
    for (auto it = m_status.constBegin(); it != m_status.constEnd(); ++it) {
        for (const Cellular::MsgReportStatus::Phone& p : it->phones) {
            add(systemOf(it.key()), p.number);
        }
    }

    bool heightChanged = false;
    for (const Key& k : keys)
    {
        const modemnmt::NmtPhoneRecord *r = m_book.find(k.system, k.number.toStdString());
        int network;
        QColor colour;
        QString line;
        QString place;
        const QString state = liveText(k.number, network, colour, line, r, &place);
        const QString name = r ? QString::fromStdString(r->value(modemnmt::NmtPhoneRecord::Name)) : QString();
        QStringList chips;
        // a narrow window has no Network and State columns: the state is the first chip, in its
        // colour, the network the second
        if (m_phones->isColumnHidden(MobileState))
        {
            chips << QString("%1|%2").arg(state).arg(colour.darker(180).name());
            if (!place.isEmpty()) {
                chips << QString("%1|#3a3a3a").arg(place);
            }
        }
        if (r)
        {
            if (!r->areas.empty()) {
                chips << QString("Y1 %1|#2b4867").arg(r->areas.front().first);
            }
            if (!r->value(modemnmt::NmtPhoneRecord::Password).empty()) {
                chips << QString("K %1|#2b4867").arg(QString::fromStdString(r->value(modemnmt::NmtPhoneRecord::Password)));
            }
            if (!r->value(modemnmt::NmtPhoneRecord::SmsCentre).empty()) {
                chips << QString("SMSC %1|#5b4a20").arg(QString::fromStdString(r->value(modemnmt::NmtPhoneRecord::SmsCentre)));
            }
            if (!r->value(modemnmt::NmtPhoneRecord::VoiceMail).empty()) {
                chips << QString("VM %1|#2b5b47").arg(QString::fromStdString(r->value(modemnmt::NmtPhoneRecord::VoiceMail)));
            }
            if (r->esn != 0)
            {
                // the ESN (with the number, what the phone is), then the maker by its code (the TIA list), else the code
                chips << QString("ESN %1|#2b4867").arg(QString("%1").arg(r->esn, 8, 16, QChar('0')).toUpper());
                const uint8_t code = static_cast<uint8_t>(r->esn >> 24);
                const char *maker = modemamps::ampsManufacturer(code);
                chips << QString("%1|#3a3a3a").arg(maker ? QString::fromLatin1(maker) : QString("maker %1").arg(code));
            }
        }
        // what waits for it on the network that knows it
        for (auto it = m_status.constBegin(); it != m_status.constEnd(); ++it)
        {
            for (const Cellular::MsgReportStatus::Phone& p : it->phones)
            {
                if (p.number != k.number) {
                    continue;
                }
                // an AMPS phone not in the book: its ESN as the network heard it
                if (p.esn != 0 && !(r && r->esn != 0)) {
                    chips.prepend(QString("ESN %1|#2b4867").arg(QString("%1").arg(p.esn, 8, 16, QChar('0')).toUpper()));
                }
                if (p.held > 0) {
                    chips << QString("%1 SMS kept|#4a3b6b").arg(p.held);
                }
                if (p.pendingMwi) {
                    chips << QString("indicator waits|#4a3b6b");
                }
                if (p.queued > 0) {
                    chips << QString("%1 SMS queued|#4a3b6b").arg(p.queued);
                }
                if (p.memoryFull) {
                    chips << QString("SMS memory full|#7a2b2b");
                }
            }
        }

        int row = mobileRow(k.system, k.number);
        if (row < 0)
        {
            row = m_phones->rowCount();
            m_phones->insertRow(row);
            QTableWidgetItem *item = new QTableWidgetItem();
            m_phones->setItem(row, MobileName, item);
            setCell(m_phones, row, MobileNetwork, QString());
            setCell(m_phones, row, MobileState, QString());
            heightChanged = true;
        }
        QTableWidgetItem *item = m_phones->item(row, MobileName);
        const QStringList oldChips = item->data(CellularMobileRole::Chips).toStringList();
        item->setData(CellularMobileRole::Number, k.number);
        item->setData(CellularMobileRole::System, static_cast<int>(k.system));
        item->setData(CellularMobileRole::Network, network);
        item->setData(CellularMobileRole::Title, name.isEmpty() ? k.number : name);
        item->setData(CellularMobileRole::Subtitle, name.isEmpty() ? QString() : k.number);
        item->setData(CellularMobileRole::StateColour, colour);
        item->setData(CellularMobileRole::Chips, chips);
        item->setText(name.isEmpty() ? k.number : name + " " + k.number);     // for search and copy
        setCell(m_phones, row, MobileNetwork, place);
        setCell(m_phones, row, MobileState, line.isEmpty() ? state : state + "\n" + line);
        heightChanged = heightChanged || oldChips != chips;
    }
    // rows of phones that are neither in the book nor heard any more
    for (int row = m_phones->rowCount() - 1; row >= 0; row--)
    {
        const QTableWidgetItem *item = m_phones->item(row, MobileName);
        const QString number = item ? item->data(CellularMobileRole::Number).toString() : QString();
        const modemcellular::Standard system = static_cast<modemcellular::Standard>(item ? item->data(CellularMobileRole::System).toInt() : 0);
        const bool keep = std::any_of(keys.begin(), keys.end(), [&](const Key& k) { return k.system == system && k.number == number; });
        if (!keep)
        {
            m_phones->removeRow(row);
            heightChanged = true;
        }
    }
    if (heightChanged) {
        m_phones->resizeRowsToContents();
    }
    showSpeech();       // the followed call's radio line
}

void CellularGUI::editMobile(modemcellular::Standard system, const QString& number)
{
    const modemnmt::NmtPhoneRecord *found = m_book.find(system, number.toStdString());
    modemnmt::NmtPhoneRecord record;

    if (found) {
        record = *found;
    }
    else
    {
        record.system = system;
        record.number = number.toStdString();
    }
    int network;
    QColor colour;
    QString line;
    const QString state = liveText(number, network, colour, line, &record);
    // the signal of its last message, from the network that heard one
    QString signal;
    for (auto it = m_status.constBegin(); it != m_status.constEnd() && signal.isEmpty(); ++it)
    {
        for (const Cellular::MsgReportStatus::Phone& p : it->phones)
        {
            if (p.number == number && !p.signal.isEmpty()) {
                signal = QString("%1 (%2)").arg(p.signal).arg(networkName(it.key()));
            }
        }
    }
    CellularMobileDialog dialog(record, line.isEmpty() ? state : state + ", " + line, signal, this);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    // only what the user changed: what was learned meanwhile stays
    for (const auto& change : dialog.changes()) {
        m_cellular->getInputMessageQueue()->push(Cellular::MsgBookEdit::create(system, number.toStdString(), change.first, change.second));
    }
}

void CellularGUI::addMobile()
{
    bool ok = false;
    const QString number = QInputDialog::getText(this, "Add a phone",
        "Number: NMT the country digit and the six digits, AMPS ten digits", QLineEdit::Normal, QString(), &ok).trimmed();

    if (!ok) {
        return;
    }
    if ((number.size() != 7 && number.size() != 10) || number.contains(QRegularExpression("[^0-9]")))
    {
        QMessageBox::warning(this, "Add a phone", QString("%1 is no phone number: NMT has 7 digits, AMPS, TACS and JTACS 10").arg(number));
        return;
    }
    // ten digits are AMPS, TACS or JTACS, seven NMT: of the system of the Test tab's network if it has as many
    const modemcellular::Standard tested = systemOf(m_testNetwork->currentData().toInt());
    const modemcellular::Standard system = number.size() == 10
        ? (modemcellular::ampsFamily(tested) ? tested : modemcellular::Standard::Amps)
        : (modemcellular::ampsFamily(tested) ? modemcellular::Standard::Nmt450 : tested);
    // a record with no name yet: the feature makes it and sends it back
    m_cellular->getInputMessageQueue()->push(Cellular::MsgBookEdit::create(system, number.toStdString(),
        modemnmt::NmtPhoneRecord::Name, std::string()));
    editMobile(system, number);
}

void CellularGUI::forgetMobile(modemcellular::Standard system, const QString& number)
{
    if (QMessageBox::question(this, "Forget", QString("Forget the phone %1 and what was learned of it?").arg(number))
            != QMessageBox::Yes) {
        return;
    }
    m_cellular->getInputMessageQueue()->push(Cellular::MsgBookEdit::create(system, number.toStdString(), -1, std::string()));
}

// The lists of networks of the Test and Log tabs follow the settings; the choices stay.
void CellularGUI::fillNetworkCombos()
{
    const int test = m_testNetwork->currentData().toInt();
    const QVariant log = m_logNetwork->currentData();
    const int console = m_consoleNetwork->currentData().toInt();

    m_testNetwork->blockSignals(true);
    m_logNetwork->blockSignals(true);
    m_testNetwork->clear();
    m_logNetwork->clear();
    m_consoleNetwork->clear();
    m_logNetwork->addItem("All networks", -1);
    m_logNetwork->addItem("Tester", 0);
    m_consoleNetwork->addItem("By the number", 0);
    for (const CellularNetworkSettings& n : m_settings.m_networks)
    {
        m_testNetwork->addItem(n.m_name, n.m_id);
        m_logNetwork->addItem(n.m_name, n.m_id);
        m_consoleNetwork->addItem(QString("%1 (%2)").arg(n.m_name).arg(CellularNetworkSettings::systemName(n.m_system)), n.m_id);
    }
    const int consoleAt = m_consoleNetwork->findData(console);
    m_consoleNetwork->setCurrentIndex(consoleAt >= 0 ? consoleAt : 0);
    const int testAt = m_testNetwork->findData(test);
    m_testNetwork->setCurrentIndex(testAt >= 0 ? testAt : 0);
    const int logAt = m_logNetwork->findData(log.isValid() ? log.toInt() : -1);
    m_logNetwork->setCurrentIndex(logAt >= 0 ? logAt : 0);
    m_testNetwork->blockSignals(false);
    m_logNetwork->blockSignals(false);
    showTestSystem();           // a network's system may have changed
    showTestPhone();
    showConsole();              // its rows follow the systems of the networks too

    const int numbers = m_numbersNetwork->currentData().toInt();
    m_numbersNetwork->blockSignals(true);
    m_numbersNetwork->clear();
    for (const CellularNetworkSettings& n : m_settings.m_networks) {
        m_numbersNetwork->addItem(QString("%1 (%2)").arg(n.m_name).arg(CellularNetworkSettings::systemName(n.m_system)), n.m_id);
    }
    const int numbersAt = m_numbersNetwork->findData(numbers);
    m_numbersNetwork->setCurrentIndex(numbersAt >= 0 ? numbersAt : 0);
    m_numbersNetwork->blockSignals(false);
    showNumbers();
}

// ---- Numbers: the dialplan of each network ----

CellularNetworkSettings *CellularGUI::numbersNetwork()
{
    const int id = m_numbersNetwork->currentData().toInt();

    for (CellularNetworkSettings& n : m_settings.m_networks)
    {
        if (n.m_id == id) {
            return &n;
        }
    }
    return nullptr;
}

QWidget *CellularGUI::buildNumbers()
{
    QWidget *page = new QWidget(m_tabs);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);

    m_numbersNetwork = new QComboBox(page);
    m_numbersNetwork->setToolTip("The network whose dialplan is shown: each network has its own; calls from its phones "
        "and from the console on it go through it");
    QPushButton *copyFrom = new QPushButton("Copy from...", page);
    copyFrom->setToolTip("Take the rules of another network in place of these");
    m_callLimit = new QSpinBox(page);
    m_callLimit->setRange(0, 3600);
    m_callLimit->setSuffix(" s");
    m_callLimit->setSpecialValueText("no limit");
    m_callLimit->setToolTip("The longest call of this network (between phones, to the echo or the music) after the "
        "answer; it is ended then on both sides, so no call stays on. Off by default");
    layout->addWidget(flowRow(page, {new QLabel("Dialplan of", page), m_numbersNetwork, copyFrom,
        new QLabel("Longest call", page), m_callLimit}));

    m_rules = makeTable(page, {"#", "Match", "Length", "Dialled becomes", "Caller becomes", "Goes to"});
    m_rules->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_rules->setSelectionMode(QAbstractItemView::SingleSelection);
    m_rules->setToolTip("The rules in order: the first that matches a dialled number takes the call; a number no rule "
        "takes is refused as unknown. Double click: edit. Changes apply at once, without restarting the network");
    layout->addWidget(m_rules);
    QToolButton *add = iconButton(nullptr, ":/plus.png", "Add a rule after the selected one (at the end without a selection)");
    QToolButton *edit = iconButton(nullptr, ":/edit.png", "Edit the selected rule");
    QToolButton *up = new QToolButton(page);
    up->setArrowType(Qt::UpArrow);
    up->setToolTip("Move the selected rule up: it is tried earlier");
    QToolButton *down = new QToolButton(page);
    down->setArrowType(Qt::DownArrow);
    down->setToolTip("Move the selected rule down: it is tried later");
    QToolButton *remove = iconButton(nullptr, ":/bin.png", "Remove the selected rule");
    layout->addWidget(flowRow(page, {add, edit, up, down, remove,
        new QLabel("first match wins; no match: refused, number unknown", page)}));

    // a number through the rules, without a call
    m_testCaller = new QLineEdit(page);
    m_testCaller->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{0,16}"), m_testCaller));
    m_testCaller->setPlaceholderText("caller");
    m_testCaller->setToolTip("The calling phone (its own SMS centre from the book counts for the SMS centre rule)");
    m_testDialled = new QLineEdit(page);
    m_testDialled->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9*#]{0,32}"), m_testDialled));
    m_testDialled->setPlaceholderText("dials");
    m_testDialled->setToolTip("The number dialled");
    QPushButton *test = new QPushButton("Test", page);
    test->setToolTip("Runs the number through the rules without a call: each rule tried, the one that takes it, the "
        "numbers as rewritten, where the call would go. A phone is a number of the phones' form here (NMT 7 digits, "
        "AMPS 10), as the network pages it");
    layout->addWidget(flowRow(page, {new QLabel("Test: caller", page), m_testCaller, new QLabel("dials", page), m_testDialled, test}));
    // a fixed height (rows do not move when a result comes); a long one scrolls
    m_testResult = new QPlainTextEdit(page);
    m_testResult->setReadOnly(true);
    m_testResult->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_testResult->setFixedHeight(6 * m_testResult->fontMetrics().lineSpacing() + 12);
    m_testResult->setPlaceholderText("Type a number and press Test: the rules it is tried against, the one that takes it");
    layout->addWidget(m_testResult);
    const auto runTest = [this]() {
        const CellularNetworkSettings *n = numbersNetwork();
        if (!n || m_testDialled->text().isEmpty())
        {
            m_testResult->clear();
            return;
        }
        const modemnmt::NmtPhoneRecord *r = m_book.find(n->standard(), m_testCaller->text().toStdString());
        const QString centre = r ? QString::fromStdString(r->value(modemnmt::NmtPhoneRecord::SmsCentre)) : QString();
        m_testResult->setPlainText(CellularDialplanText::test(*n, m_settings.m_console.m_number, centre,
            m_testCaller->text(), m_testDialled->text()).join("\n"));
    };
    connect(test, &QPushButton::clicked, this, runTest);
    connect(m_testDialled, &QLineEdit::returnPressed, this, runTest);

    const auto selected = [this]() {
        const QList<QTableWidgetSelectionRange> ranges = m_rules->selectedRanges();
        return ranges.isEmpty() ? -1 : ranges.first().topRow();
    };
    const auto changed = [this](int select) {
        applySettings();
        showNumbers();
        if (select >= 0 && select < m_rules->rowCount()) {
            m_rules->selectRow(select);
        }
    };
    connect(m_numbersNetwork, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { showNumbers(); });
    connect(m_callLimit, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        CellularNetworkSettings *n = numbersNetwork();
        if (m_doApplySettings && n && n->m_callLimitS != value)
        {
            n->m_callLimitS = value;
            applySettings();
        }
    });
    connect(m_rules, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { editRule(row, false); });
    connect(edit, &QToolButton::clicked, this, [this, selected]() {
        if (selected() >= 0) {
            editRule(selected(), false);
        }
    });
    connect(add, &QToolButton::clicked, this, [this, selected]() { editRule(selected(), true); });
    connect(up, &QToolButton::clicked, this, [this, selected, changed]() {
        CellularNetworkSettings *n = numbersNetwork();
        const int row = selected();
        if (n && row > 0 && row < n->m_dialplan.size())
        {
            n->m_dialplan.swapItemsAt(row, row - 1);
            changed(row - 1);
        }
    });
    connect(down, &QToolButton::clicked, this, [this, selected, changed]() {
        CellularNetworkSettings *n = numbersNetwork();
        const int row = selected();
        if (n && row >= 0 && row + 1 < n->m_dialplan.size())
        {
            n->m_dialplan.swapItemsAt(row, row + 1);
            changed(row + 1);
        }
    });
    connect(remove, &QToolButton::clicked, this, [this, selected, changed]() {
        CellularNetworkSettings *n = numbersNetwork();
        const int row = selected();
        if (n && row >= 0 && row < n->m_dialplan.size())
        {
            n->m_dialplan.removeAt(row);
            changed(std::min(row, static_cast<int>(n->m_dialplan.size()) - 1));
        }
    });
    connect(copyFrom, &QPushButton::clicked, this, [this, copyFrom, changed]() {
        CellularNetworkSettings *n = numbersNetwork();
        if (!n) {
            return;
        }
        QMenu menu(this);
        for (const CellularNetworkSettings& other : m_settings.m_networks)
        {
            if (other.m_id == n->m_id) {
                continue;
            }
            QAction *action = menu.addAction(QString("%1 (%2, %3 rules)").arg(other.m_name)
                .arg(CellularNetworkSettings::systemName(other.m_system)).arg(other.m_dialplan.size()));
            const int id = other.m_id;
            connect(action, &QAction::triggered, this, [this, id, changed]() {
                CellularNetworkSettings *target = numbersNetwork();
                const CellularNetworkSettings *source = m_settings.network(id);
                if (target && source)
                {
                    target->m_dialplan = source->m_dialplan;
                    changed(-1);
                }
            });
        }
        QAction *defaults = menu.addAction("The defaults of a new network");
        connect(defaults, &QAction::triggered, this, [this, changed]() {
            if (CellularNetworkSettings *target = numbersNetwork())
            {
                target->m_dialplan = CellularDialRule::defaults(!target->isAmpsFamily());
                changed(-1);
            }
        });
        menu.exec(copyFrom->mapToGlobal(QPoint(0, copyFrom->height())));
    });
    return page;
}

void CellularGUI::showNumbers()
{
    const CellularNetworkSettings *n = numbersNetwork();
    const bool apply = m_doApplySettings;
    m_doApplySettings = false;
    m_callLimit->setEnabled(n != nullptr);
    m_callLimit->setValue(n ? n->m_callLimitS : 0);
    m_doApplySettings = apply;
    // AMPS, TACS and JTACS have no short messages
    if (m_testCaller)
    {
        m_testCaller->setToolTip(n && n->isAmpsFamily() ? QString("The calling phone")
            : QString("The calling phone (its own SMS centre from the book counts for the SMS centre rule)"));
    }

    const int rows = n ? n->m_dialplan.size() : 0;
    m_rules->setRowCount(rows);
    for (int row = 0; row < rows; row++)
    {
        const CellularDialRule& r = n->m_dialplan[row];
        const bool nmtOnly = n->isAmpsFamily() && (r.m_match == CellularDialRule::MatchSmsCentre
            || r.m_target == CellularDialRule::TargetSmsCentre);
        setCell(m_rules, row, 0, QString::number(row + 1));
        setCell(m_rules, row, 1, CellularDialplanText::match(r));
        setCell(m_rules, row, 2, CellularDialplanText::length(r));
        setCell(m_rules, row, 3, CellularDialplanText::dialled(r));
        setCell(m_rules, row, 4, CellularDialplanText::caller(r));
        setCell(m_rules, row, 5, CellularDialplanText::target(r) + (nmtOnly ? " (NMT only: never taken here)" : ""));
    }
    m_rules->resizeColumnsToContents();
}

void CellularGUI::editRule(int row, bool add)
{
    CellularNetworkSettings *n = numbersNetwork();

    if (!n) {
        return;
    }

    const bool valid = row >= 0 && row < n->m_dialplan.size();
    CellularDialRule rule;
    if (add && n->m_dialplan.size() >= CellularNetworkSettings::kMaxRules)
    {
        QToolTip::showText(QCursor::pos(), QString("At most %1 rules: the settings keep no more")
            .arg(CellularNetworkSettings::kMaxRules), this);
        return;
    }
    if (add) {
        rule = CellularDialRule::make(CellularDialRule::MatchPrefix, CellularDialRule::TargetEcho);
    } else if (valid) {
        rule = n->m_dialplan[row];
    } else {
        return;
    }
    const int at = add ? (valid ? row + 1 : n->m_dialplan.size()) : row;
    CellularRuleDialog dialog(rule, n->isAmpsFamily(), QString("%1: rule %2%3").arg(n->m_name).arg(at + 1)
        .arg(add ? " (new)" : ""), this);
    new DialogPositioner(&dialog, true);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    // the network may be gone while the dialog was open
    n = numbersNetwork();
    if (!n) {
        return;
    }
    if (add) {
        n->m_dialplan.insert(std::min(at, static_cast<int>(n->m_dialplan.size())), dialog.rule());
    } else if (row < n->m_dialplan.size()) {
        n->m_dialplan[row] = dialog.rule();
    }
    applySettings();
    showNumbers();
    m_rules->selectRow(std::min(at, m_rules->rowCount() - 1));
}

// The networks table is updated in place: rows stay, the selection stays.
void CellularGUI::displaySettings()
{
    m_doApplySettings = false;
    showSip();
    setTitleColor(QColor::fromRgb(m_settings.m_rgbColor));
    setWindowTitle(m_settings.m_title);
    setTitle(m_settings.m_title);
    m_logEnable->setChecked(m_settings.m_logEnabled);
    m_logFilename->setToolTip(logFileTip(m_settings.m_logFilename));
    showConsole();

    const int selected = selectedNetwork();
    m_networks->setRowCount(m_settings.m_networks.size());
    for (int row = 0; row < m_settings.m_networks.size(); row++)
    {
        const CellularNetworkSettings& n = m_settings.m_networks[row];
        QTableWidgetItem *on = m_networks->item(row, NetOn);
        if (!on)
        {
            on = new QTableWidgetItem();
            on->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            m_networks->setItem(row, NetOn, on);
        }
        on->setCheckState(n.m_enabled ? Qt::Checked : Qt::Unchecked);
        setCell(m_networks, row, NetName, n.m_name);
        m_networks->item(row, NetName)->setData(Qt::UserRole, n.m_id);
        setCell(m_networks, row, NetSystem, CellularNetworkSettings::systemName(n.m_system));
        // country, Y1 and traffic area are NMT's: an AMPS, TACS or JTACS network has none of them
        setCell(m_networks, row, NetCountry, n.isAmpsFamily() ? QString() : n.m_country);
        // Y1 of the country is its digit; another value is a test network
        const modemnmt::NmtCountry *country = n.isAmpsFamily() ? nullptr : modemnmt::nmtCountry(
            n.m_system == CellularNetworkSettings::SystemNmt900 ? modemnmt::System::Nmt900 : modemnmt::System::Nmt450, n.m_country.toStdString());
        setCell(m_networks, row, NetY1, n.isAmpsFamily() ? QString()
            : n.m_y1 >= 0 ? QString("%1 (test)").arg(n.m_y1) : country ? QString::number(country->y) : QString("?"));
        setCell(m_networks, row, NetArea, n.isAmpsFamily() ? QString() : QString::number(n.m_area));
        setCell(m_networks, row, NetCarriers, n.m_carriers);
        setCell(m_networks, row, NetDevices, QString("R%1 / T%2").arg(n.m_rxDeviceSetIndex).arg(n.m_txDeviceSetIndex));
        if (n.m_id == selected) {
            m_networks->selectionModel()->select(m_networks->model()->index(row, 0),
                QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        }
    }
    showNetworkStates();
    fillNetworkCombos();
    CellularColumns::apply(m_networks, m_settings.m_networkColumnIndexes, m_settings.m_networkColumnSizes);
    CellularColumns::apply(m_carriers, m_settings.m_carrierColumnIndexes, m_settings.m_carrierColumnSizes);

    getRollupContents()->restoreState(m_rollupState);
    m_doApplySettings = true;
}

void CellularGUI::applySettings()
{
    if (m_doApplySettings) {
        m_cellular->getInputMessageQueue()->push(Cellular::MsgConfigureCellular::create(m_settings));
    }
}

void CellularGUI::onStartStop(bool checked)
{
    if (!m_doApplySettings) {
        return;
    }
    m_cellular->getInputMessageQueue()->push(Cellular::MsgStartStop::create(checked));
}

// ---- what the tester reports ----

const CellularSpeechSeen *CellularGUI::speechOf(const QString& number) const
{
    const auto it = m_speech.constFind(number);
    return it == m_speech.constEnd() ? nullptr : &it.value();
}

// The Call section follows one phone, from before its call, through its channel moves, to after
// it: the phone selected in Mobiles; on the Console tab the console's call; with no phone
// selected the call it follows while that is on, else a call that is on (the others are in their
// rows of Mobiles, each with its meters and speaker button).
void CellularGUI::showSpeech()
{
    const QModelIndexList rows = m_phones->selectionModel()->selectedRows();
    const QTableWidgetItem *item = rows.isEmpty() ? nullptr : m_phones->item(rows.first().row(), MobileName);
    QString number = item ? item->data(CellularMobileRole::Number).toString() : QString();
    const bool console = m_consoleReport.m_state != Cellular::MsgReportConsole::Idle && !m_consoleReport.m_peer.isEmpty();
    int live = 0;
    QString anyLive;
    for (auto it = m_speech.constBegin(); it != m_speech.constEnd(); ++it)
    {
        if (it->live())
        {
            live++;
            anyLive = it->call.phone;
        }
    }

    if (console && m_tabs->currentWidget() == m_consolePage)
    {
        // the call of the console (its other side, a phone of a network)
        number = m_consoleReport.m_peer;
    }
    else if (number.isEmpty())
    {
        const CellularSpeechSeen *current = m_callNumber.isEmpty() ? nullptr : speechOf(m_callNumber);
        number = current && current->live() ? m_callNumber : !anyLive.isEmpty() ? anyLive
            : console ? m_consoleReport.m_peer : m_callNumber;
    }
    showConsoleRadio();

    if (!number.isEmpty() && number != m_callNumber)
    {
        m_callNumber = number;
        m_callNetwork = number == m_consoleReport.m_peer && m_consoleReport.m_network ? m_consoleReport.m_network
            : item && item->data(CellularMobileRole::Number).toString() == number ? item->data(CellularMobileRole::Network).toInt() : 0;
        const CellularSpeechSeen *seen = speechOf(number);
        m_callChannel = seen && seen->live() ? seen->call.channel : 0;
        // what the phone did before: the lines that name it
        renderCallLog();
    }
    const CellularSpeechSeen *followed = m_callNumber.isEmpty() ? nullptr : speechOf(m_callNumber);
    const bool followedLive = followed && followed->live();
    // the lines of the channel it is on (it moved: of the new one from now on)
    m_callChannel = followedLive ? followed->call.channel : 0;
    m_callListen->setEnabled(followedLive);
    m_callListen->setIcon(QIcon(followedLive && followed->call.listen > 0 ? ":/sound_on.png" : ":/sound_off.png"));
    QString title = m_callNumber;
    if (console && m_callNumber == m_consoleReport.m_peer) {
        title += " with the console";
    }
    const int others = live - (followedLive ? 1 : 0);
    if (others > 0) {
        title = QString("%1 (%2 more call%3: select a phone in Mobiles)").arg(title).arg(others).arg(others > 1 ? "s" : "");
    }
    m_callPanel->show(followed, title, radioOf(m_callNumber));
}

void CellularGUI::showStatus(const Cellular::MsgReportStatus& report)
{
    NetworkStatus& s = m_status[report.m_network];

    s.onAir = report.m_onAir;
    s.registered = report.m_registered;
    s.calls = report.m_calls;
    s.summary = report.m_summary;
    s.carriers = report.m_carriers;
    s.phones = report.m_phones;
    // the last calls of the phones, for a GUI that opened after them
    for (const Cellular::MsgReportStatus::Phone& p : report.m_phones)
    {
        if (p.lastCall.call > 0 && !m_speech.contains(p.number))
        {
            m_speech[p.number].call = p.lastCall;
            m_speech[p.number].received = p.lastCall.ended;
        }
    }
    showMobiles();
    showSpeech();
    showCarriers();
    showSummary();
    showNetworkStates();
    showTestPhone();
}

// The carriers of all networks, in the order of the networks.
void CellularGUI::showCarriers()
{
    int row = 0;
    bool changed = false;
    QList<QPair<double, double>> spans;
    QList<CellularBandStrip::Carrier> bars;

    for (const CellularNetworkSettings& n : m_settings.m_networks)
    {
        const auto it = m_status.constFind(n.m_id);
        if (it == m_status.constEnd() || !n.m_enabled) {    // a network switched off keeps its last report
            continue;
        }
        double low, high, centre;
        int rate;
        if (CellularNetworkDialog::deviceSpan(n.m_rxDeviceSetIndex, false, low, high, centre, rate)
            && !spans.contains(qMakePair(low, high)))
        {
            spans.append(qMakePair(low, high));
        }
        for (const Cellular::MsgReportStatus::Carrier& c : it->carriers)
        {
            CellularBandStrip::Carrier bar;
            bar.key = n.m_id * 10000 + c.channel;
            bar.network = n.m_name;
            bar.channel = c.channel;
            bar.type = c.type;
            bar.colour = CellularChannelGrid::typeColourOf(c.type);
            bar.uplink = c.uplink;
            bar.state = c.state;
            bar.free = c.free;
            bar.carrierOff = c.carrierOff;
            bar.rxLevel = c.rxLevel;
            bar.phone = c.phone;
            bar.framesReceived = c.framesReceived;
            bars.append(bar);

            if (row >= m_carriers->rowCount()) {
                m_carriers->insertRow(row);
            }
            // waiting: a free AMPS voice channel, no carrier until a call (normal, not a fault)
            const bool waiting = c.carrierOff;
            const bool on = !c.state.startsWith("off") && !waiting;
            setCell(m_carriers, row, CarNetwork, n.m_name);
            setCell(m_carriers, row, CarChannel, QString::number(c.channel));
            setCell(m_carriers, row, CarType, c.type);
            setCell(m_carriers, row, CarDownlink, QString::number(c.downlink / 1e6, 'f', 4));
            setCell(m_carriers, row, CarUplink, QString::number(c.uplink / 1e6, 'f', 4));
            changed = changed || !m_carriers->item(row, CarState) || m_carriers->item(row, CarState)->text() != c.state;
            setCell(m_carriers, row, CarState, c.state);
            setCell(m_carriers, row, CarRxLevel, on ? QString::number(c.rxLevel, 'f', 1) : QString());
            setCell(m_carriers, row, CarTxFill, on ? QString::number(c.txFillMs, 'f', 0) : QString());
            setCell(m_carriers, row, CarUnderruns, on ? QString::number(c.underruns) : QString());
            setCell(m_carriers, row, CarPhone, c.phone);
            for (int col = 0; col < CarColCount; col++) {
                m_carriers->item(row, col)->setForeground(on ? QBrush()
                    : waiting ? palette().brush(QPalette::Disabled, QPalette::Text) : QBrush(Qt::red));
            }
            row++;
        }
    }
    m_carriers->setRowCount(row);
    // a state is read whole (why a carrier is off): its row takes the lines it needs
    if (changed) {
        m_carriers->resizeRowsToContents();
    }
    m_strip->setData(spans, bars);
}

void CellularGUI::showSummary()
{
    if (m_cellular->getState() != Feature::StRunning)
    {
        m_summary->setText("Stopped");
        return;
    }
    int onAir = 0;
    int registered = 0;
    int calls = 0;
    for (const CellularNetworkSettings& n : m_settings.m_networks)
    {
        const auto it = m_status.constFind(n.m_id);
        if (n.m_enabled && it != m_status.constEnd() && it->onAir)
        {
            onAir++;
            registered += it->registered;
            calls += it->calls;
        }
    }
    m_summary->setText(QString("%1 on the air, %2 registered, %3 %4").arg(onAir).arg(registered).arg(calls)
        .arg(calls == 1 ? "call" : "calls"));
}

// Each device set with the networks switched on that use it: whether it takes all their carriers,
// else the centre that does (for the Centre button) or the rate they need. One line per device.
void CellularGUI::showDeviceFit()
{
    struct Use
    {
        bool tx = false;
        std::vector<double> frequencies;
        double half = 0.0;
        QStringList names;
    };
    std::map<int, Use> uses;    // by device set index (a device set is of one direction)

    for (const CellularNetworkSettings& n : m_settings.m_networks)
    {
        std::vector<double> downs, ups;
        double half = 0.0;
        if (!n.m_enabled || !CellularNetworkDialog::carrierFrequencies(n, downs, ups, half)) {
            continue;
        }
        const std::pair<int, const std::vector<double>*> sides[] = {{n.m_txDeviceSetIndex, &downs}, {n.m_rxDeviceSetIndex, &ups}};
        for (int i = 0; i < 2; i++)
        {
            Use& u = uses[sides[i].first];
            u.tx = i == 0;
            u.frequencies.insert(u.frequencies.end(), sides[i].second->begin(), sides[i].second->end());
            u.half = std::max(u.half, half);
            u.names.append(n.m_name);
        }
    }
    m_fitCentres.clear();
    QStringList lines;
    const QString bad("<span style=\"color:#ff6060;\"><b>%1</b></span>");
    for (const auto& entry : uses)
    {
        const int index = entry.first;
        const Use& u = entry.second;
        double low, high, centre;
        int rate;
        QString line = QString("%1%2 (%3): ").arg(u.tx ? "T" : "R").arg(index).arg(u.names.join(", ").toHtmlEscaped());
        if (!CellularNetworkDialog::deviceSpan(index, u.tx, low, high, centre, rate))
        {
            lines.append(line + bad.arg("no device set"));
            continue;
        }
        const double minHz = *std::min_element(u.frequencies.begin(), u.frequencies.end());
        const double maxHz = *std::max_element(u.frequencies.begin(), u.frequencies.end());
        const double needed = modemcellular::CarrierRadio::rateFor(u.frequencies, u.half);
        // the rate the networks need together, always: how much room is left
        line += QString("%1 MHz, %2 kS/s (%3 needed) &nbsp; ").arg(centre / 1e6, 0, 'f', 4).arg(rate / 1000)
            .arg(needed / 1e3, 0, 'f', 0);
        const bool fits = minHz - u.half >= low && maxHz + u.half <= high;
        const double clear = fits && !modemcellular::CarrierRadio::mirrorsClear(u.frequencies, u.half, centre)
            ? modemcellular::CarrierRadio::centreFor(u.frequencies, u.half, rate) : 0.0;
        if (clear > 0.0 && modemcellular::CarrierRadio::mirrorsClear(u.frequencies, u.half, clear))
        {
            // it takes them, but a carrier is on the device's mirror of another ("mirror"): a phone of one
            // network can be heard by the other (or on the device's centre)
            m_fitCentres[index] = clear;
            line += QString("<span style=\"color:#e0b040;\"><b>mirror: Centre: %1 MHz</b></span>")
                .arg(clear / 1e6, 0, 'f', 4);
        } else if (fits) {
            line += "<span style=\"color:#5fd07f;\"><b>fits</b></span>";
        } else if (rate < needed) {
            line += bad.arg("rate too low");
        }
        else
        {
            const double to = modemcellular::CarrierRadio::centreFor(u.frequencies, u.half, rate);
            m_fitCentres[index] = to;
            line += bad.arg(QString("Centre: %1 MHz").arg(to / 1e6, 0, 'f', 4));
        }
        lines.append(line);
    }
    const QString text = lines.join("<br>");
    if (m_deviceFit->text() != text) {
        m_deviceFit->setText(text);
    }
    m_deviceFit->setVisible(!lines.isEmpty());
    m_centreAll->setVisible(!lines.isEmpty());
    m_centreAll->setEnabled(!m_fitCentres.empty());
}

// Next to the tick of each network: what it does now. On the air in green; off with the reason
// and its fix in red; switched off or the tester stopped in grey. The whole text in the tooltip.
// Above the list: whether the devices take all their networks.
void CellularGUI::showNetworkStates()
{
    showDeviceFit();
    const bool running = m_cellular->getState() == Feature::StRunning;
    bool changed = false;

    for (int row = 0; row < m_networks->rowCount() && row < m_settings.m_networks.size(); row++)
    {
        const CellularNetworkSettings& n = m_settings.m_networks[row];
        QTableWidgetItem *item = m_networks->item(row, NetOn);
        if (!item) {
            continue;
        }
        // the devices as they are now (a device may be retuned or removed meanwhile)
        if (QTableWidgetItem *devices = m_networks->item(row, NetDevices))
        {
            const QString tip = QString("Receiver: %1\nTransmitter: %2")
                .arg(deviceSetText(n.m_rxDeviceSetIndex, false)).arg(deviceSetText(n.m_txDeviceSetIndex, true));
            if (devices->toolTip() != tip) {
                devices->setToolTip(tip);
            }
        }
        const auto it = m_status.constFind(n.m_id);
        QString text;
        QColor colour = palette().color(QPalette::Disabled, QPalette::Text);
        if (!n.m_enabled) {
            text = "off";
        } else if (!running) {
            text = "on when started";
        } else if (it == m_status.constEnd()) {
            text = "starting";
        } else if (it->onAir)
        {
            text = QString("on the air, %1 registered").arg(it->registered);
            colour = QColor(0x4c, 0xaf, 0x50);
        }
        else
        {
            // red says off: the reason and its fix only
            text = it->summary.startsWith("Off: ") ? it->summary.mid(5) : it->summary;
            colour = QColor(0xe5, 0x39, 0x35);
        }
        const bool apply = m_doApplySettings;
        m_doApplySettings = false;      // the text is no change of the tick
        changed = changed || item->text() != text;
        item->setText(text);
        item->setForeground(colour);
        item->setToolTip(it != m_status.constEnd() && running && n.m_enabled ? it->summary : text);
        m_doApplySettings = apply;
    }
    // a reason is read whole: its row takes the lines it needs
    if (changed) {
        m_networks->resizeRowsToContents();
    }
}

// What the phone of the Test tab does now, and the phones its network heard to choose from.
void CellularGUI::voiceChannels(QComboBox *box, int network) const
{
    const int kept = box->currentData().toInt();
    QString error;
    const CellularNetworkSettings *n = m_settings.network(network);
    QList<int> channels;
    if (n && n->isAmpsFamily())
    {
        // AMPS, TACS, JTACS: the voice channels (the handoff)
        std::vector<modemamps::AmpsCarrierConfig> amps;
        CellularNetworkSettings::parseAmpsCarriers(n->m_carriers, n->m_scc, amps, error);
        for (const modemamps::AmpsCarrierConfig& c : amps)
        {
            if (c.type == modemamps::AmpsChannelType::Voice) {
                channels.append(c.channel);
            }
        }
    }
    else if (n)
    {
        std::vector<modemnmt::NmtCarrierConfig> carriers;
        CellularNetworkSettings::parseCarriers(n->m_carriers, carriers, error);
        for (const modemnmt::NmtCarrierConfig& c : carriers)
        {
            if (c.type == modemnmt::ChannelType::Tc || c.type == modemnmt::ChannelType::AcTc || c.type == modemnmt::ChannelType::CcTc) {
                channels.append(c.channel);
            }
        }
    }
    QList<int> shown;
    for (int i = 1; i < box->count(); i++) {
        shown.append(box->itemData(i).toInt());
    }
    if (box->count() > 0 && shown == channels) {
        return;
    }
    box->clear();
    box->addItem("any free", 0);
    for (int c : channels) {
        box->addItem(QString::number(c), c);
    }
    box->setCurrentIndex(std::max(0, box->findData(kept)));
}

void CellularGUI::showTestPhone()
{
    const int network = m_testNetwork->currentData().toInt();
    const QString number = m_testPhone->currentText().trimmed();
    const auto it = m_status.constFind(network);
    QStringList heard;
    QString state = "Not heard by this network";

    if (it != m_status.constEnd())
    {
        for (const Cellular::MsgReportStatus::Phone& p : it->phones)
        {
            heard.append(p.number);
            if (p.number == number)
            {
                state = QString("%1, %2%3").arg(p.state.isEmpty() ? "idle" : p.state)
                    .arg(p.registered ? "registered" : "not registered")
                    .arg(p.lastHeard.isValid() ? QString(", heard %1 on channel %2").arg(p.lastHeard.toString("HH:mm:ss")).arg(p.channel) : QString());
            }
        }
    }
    m_testState->setText(state);
    m_testState->setVisible(!number.isEmpty());
    voiceChannels(m_moveChannel, network);

    // the orders of a call only while the phone has one: release any call, power and voice
    // channel in a conversation on a voice channel
    bool busy = false;
    if (it != m_status.constEnd())
    {
        for (const Cellular::MsgReportStatus::Phone& p : it->phones) {
            busy = busy || (p.number == number && !p.state.isEmpty());
        }
    }
    const CellularSpeechSeen *seen = speechOf(number);
    const bool talking = seen && seen->live();
    m_testRelease->setEnabled(busy || talking);
    // AMPS takes change power on the voice channel from the alert on (the system postpones it
    // while the phone is paged)
    const bool powerOk = talking || (isAmpsNetwork(network) && busy);
    m_powerLevel->setEnabled(powerOk);
    m_testPower->setEnabled(powerOk);
    m_moveChannel->setEnabled(talking);
    m_testMove->setEnabled(talking);

    // the list changes only when other phones were heard; the text being typed stays
    QStringList items;
    for (int i = 0; i < m_testPhone->count(); i++) {
        items.append(m_testPhone->itemText(i));
    }
    if (items != heard)
    {
        m_testPhone->blockSignals(true);
        const QString text = m_testPhone->currentText();
        m_testPhone->clear();
        m_testPhone->addItems(heard);
        m_testPhone->setCurrentText(text);
        m_testPhone->blockSignals(false);
    }
}

bool CellularGUI::logShown(const LogLine& line) const
{
    const int network = m_logNetwork->currentData().toInt();

    if (network >= 0 && line.network != network) {
        return false;
    }
    const int kind = (line.kind >= Cellular::MsgReportLog::Event && line.kind <= Cellular::MsgReportLog::Warning) ? line.kind : 0;
    if (!(m_logKindMask & (1u << kind))) {
        return false;
    }
    const QString filter = m_logText->text().trimmed();
    return filter.isEmpty() || line.text.contains(filter, Qt::CaseInsensitive);
}

// The phone a log line is about: the first number of a phone's form in it (NMT 7 digits, AMPS,
// TACS, JTACS 10), empty for none.
static QString logPhone(const QString& text)
{
    static const QRegularExpression number("(?<![0-9])([0-9]{10}|[0-9]{7})(?![0-9])");
    const QRegularExpressionMatch m = number.match(text);
    return m.hasMatch() ? m.captured(1) : QString();
}

// the text of a line, its count in front when it came again ("x3 ..."): seen however narrow the column
static QString logText(const QString& text, int repeat)
{
    return repeat > 1 ? QString("x%1 %2").arg(repeat).arg(text) : text;
}

// A line of a message on the air, "ch 353 < Page Response: MIN 2162177526, ... (level -0.3 dB)", in
// its parts: the channel, the direction, the name of the message and its fields. The name ends at
// the ": " before the fields (of an NMT frame the one before its first "X=": a name may have a
// colon), or where the measurements "(...)" or the count "again N times" begin.
struct CellularLogFrame
{
    bool valid = false;
    int channel = 0;
    bool toPhone = false;
    QString message;
    QString fields;
};

static CellularLogFrame logFrame(const QString& text)
{
    static const QRegularExpression head("^ch (\\d+) ([<>]) (.*)$");
    const QRegularExpressionMatch m = head.match(text);
    CellularLogFrame f;

    if (!m.hasMatch()) {
        return f;
    }
    f.valid = true;
    f.channel = m.captured(1).toInt();
    f.toPhone = m.captured(2) == ">";
    const QString rest = m.captured(3);
    const int again = rest.indexOf(" again ");
    const int equals = rest.indexOf('=');
    const int colon = equals > 0 ? rest.lastIndexOf(": ", equals) : rest.indexOf(": ");
    // the measurements follow the fields: a "(" before the colon is of the name ("10a ... (shortened frame)")
    const int measured = rest.indexOf(" (", colon > 0 ? colon : 0);

    if (colon > 0 && (measured < 0 || colon < measured))
    {
        f.message = rest.left(colon);
        f.fields = rest.mid(colon + 2);
    }
    else if (again > 0)
    {
        f.message = rest.left(again);
        f.fields = rest.mid(again + 1);
    }
    else if (measured > 0)
    {
        f.message = rest.left(measured);
        f.fields = rest.mid(measured + 1);
    }
    else
    {
        f.message = rest;
    }
    return f;
}

// The channel of a message on the air by the names of its standard. AMPS, TACS, JTACS: the forward
// or reverse control or voice channel (TIA/EIA-553-A 1.2) by the type the network gives the
// channel; NMT: the number and the direction (NMT Doc 450-1 4.3.2.1, 4.3.2.2).
QString CellularGUI::logChannel(int network, int channel, bool toPhone, QString *tip) const
{
    const CellularNetworkSettings *n = m_settings.network(network);

    if (!n || !n->isAmpsFamily())
    {
        if (tip) {
            *tip = toPhone ? "Direction MTX to MS" : "Direction MS to MTX";
        }
        return QString("%1 %2").arg(channel).arg(toPhone ? "MTX→MS" : "MS→MTX");
    }
    // the type of the channel in the carriers of the network: "353:cc, 356:vc:1"
    QString type;
    for (const QString& carrier : n->m_carriers.split(',', Qt::SkipEmptyParts))
    {
        const QStringList parts = carrier.trimmed().split(':');
        if (parts.size() >= 2 && parts[0].trimmed().toInt() == channel) {
            type = parts[1].trimmed().toLower();
        }
    }
    const bool control = type.contains("cc") || type.contains("pc");
    const bool voice = type.contains("vc");
    const QString name = (control && voice) ? (toPhone ? "FOCC/FVC" : "RECC/RVC")
        : control ? (toPhone ? "FOCC" : "RECC") : (toPhone ? "FVC" : "RVC");
    if (tip)
    {
        *tip = QString("%1 %2 channel: %3").arg(toPhone ? "Forward" : "Reverse")
            .arg((control && voice) ? "control and voice" : control ? "control" : "voice")
            .arg(toPhone ? "base station to mobile station" : "mobile station to base station");
    }
    return QString("%1 %2").arg(name).arg(channel);
}

// the last row of a table counts the line again ("x3 ..."), with the time of the newest
void CellularGUI::foldLogRow(QTableWidget *table, const LogLine& line)
{
    const int row = table->rowCount() - 1;
    if (row < 0) {
        return;
    }
    const CellularLogFrame frame = line.kind == Cellular::MsgReportLog::Frame ? logFrame(line.text) : CellularLogFrame();
    table->item(row, LogDate)->setText(line.when.date().toString());
    table->item(row, LogTime)->setText(line.when.time().toString());
    table->item(row, LogText)->setText(logText(frame.valid ? frame.fields : line.text, line.repeat));
    table->item(row, LogText)->setToolTip(logText(line.text, line.repeat));
}

// One line as the last row of the table: the kind as a coloured badge; a message on the air in its
// parts (channel, name, fields); the text as it came (it may carry what a phone sent), whole in
// the tooltip.

void CellularGUI::appendLogRow(QTableWidget *table, const LogLine& line)
{
    using K = Cellular::MsgReportLog;
    // by kind: Event (no badge), Frame, Call, Sms, Mwi, Power, Phone, Tone, Network, Warning
    static const QColor colours[] = {
        QColor(), QColor(0x3a, 0x3a, 0x3a), QColor(0x2e, 0x6b, 0x3e), QColor(0x5b, 0x4a, 0x20), QColor(0x4a, 0x3b, 0x6b),
        QColor(0x6b, 0x4a, 0x2b), QColor(0x2b, 0x48, 0x67), QColor(0x2b, 0x5b, 0x5b), QColor(0x3b, 0x3b, 0x5b), QColor(0x7a, 0x2b, 0x2b)
    };
    const int kind = (line.kind >= K::Event && line.kind <= K::Warning) ? line.kind : K::Event;
    const int row = table->rowCount();

    table->insertRow(row);
    const CellularLogFrame frame = kind == K::Frame ? logFrame(line.text) : CellularLogFrame();
    QString channelTip;
    const QString channel = frame.valid ? logChannel(line.network, frame.channel, frame.toPhone, &channelTip) : QString();
    const QString texts[] = {line.when.date().toString(), line.when.time().toString(),
        line.network ? networkName(line.network) : QString("tester"),
        K::kindName(static_cast<K::Kind>(kind)), logPhone(line.text), channel, frame.message,
        logText(frame.valid ? frame.fields : line.text, line.repeat)};
    for (int col = 0; col < LogColumns; col++)
    {
        QTableWidgetItem *item = new QTableWidgetItem(texts[col]);
        if (col == LogChannel && frame.valid)
        {
            item->setToolTip(channelTip);
            // what the mobile station sent stands out from what the network sent
            if (!frame.toPhone) {
                item->setForeground(QColor(0x7f, 0xc8, 0xe8));
            }
        }
        if (col == LogMessage && frame.valid)
        {
            item->setToolTip(frame.message);
            if (!frame.toPhone) {
                item->setForeground(QColor(0x7f, 0xc8, 0xe8));
            }
        }
        if (col == LogKind && colours[kind].isValid())
        {
            item->setBackground(colours[kind]);
            item->setForeground(QColor(0xe8, 0xe8, 0xe8));
            item->setTextAlignment(Qt::AlignCenter);
        }
        if (col == LogText)
        {
            item->setToolTip(logText(line.text, line.repeat));
            // what went wrong in red (warnings) or amber (a call or message that failed), what
            // arrived in green; the rest as it is
            static const QRegularExpression failed("refused|failed|dropped|not delivered|did not answer|not taken|not sent|"
                "not acknowledged|no result|released: (?!normal)|\\b4[0-9]{2} |\\b5[0-9]{2} |lost\\b|reorder");
            static const QRegularExpression arrived("delivered|answered|\\bregistered\\b|taken: 2|on the air with|confirmed");
            if (kind == K::Warning) {
                item->setForeground(QColor(0xff, 0x80, 0x80));
            } else if (kind != K::Frame && failed.match(line.text).hasMatch()) {
                item->setForeground(QColor(0xe8, 0xa8, 0x48));
            } else if (kind != K::Frame && arrived.match(line.text).hasMatch()) {
                item->setForeground(QColor(0x7f, 0xd0, 0x8f));
            }
        }
        if (col == LogNetwork) {
            item->setData(Qt::UserRole, line.network);
        }
        if (col == LogPhone && !texts[col].isEmpty() && texts[col] != m_settings.m_console.m_number)
        {
            // a link to its row in Mobiles
            QFont font = item->font();
            font.setUnderline(true);
            item->setFont(font);
            item->setForeground(QColor(0x6a, 0xa5, 0xe6));
            item->setToolTip("Click: this phone in Mobiles");
        }
        table->setItem(row, col, item);
    }
}

void CellularGUI::addLog(int network, const QString& text, int kind)
{
    // the SIP connection's state for its button
    static const QRegularExpression sipState("^SIP: (listening on|registering at|registered at|not registered|no server|off)");
    if (network == 0 && sipState.match(text).hasMatch())
    {
        m_sipStatus = text.mid(5);
        showSip();
    }
    const QDateTime now = QDateTime::currentDateTime();
    LogLine line{now.toString("HH:mm:ss"), now, network, text, kind};

    // the same line again: the last one counts it, with the time of the newest
    if (!m_logLines.empty())
    {
        LogLine& last = m_logLines.back();
        if (last.network == network && last.kind == kind && last.text == text)
        {
            last.repeat++;
            last.when = now;
            last.time = line.time;
            if (logShown(last)) {
                foldLogRow(m_log, last);
            }
            if (m_callLastIsLast) {
                foldLogRow(m_callLog, last);
            }
            return;
        }
    }
    m_logLines.push_back(line);
    if (m_logLines.size() > static_cast<size_t>(m_maxLogLines)) {
        m_logLines.pop_front();
    }
    // the Call section: the lines of the followed phone and its channel
    m_callLastIsLast = callLine(network, text);
    if (m_callLastIsLast)
    {
        QScrollBar *bar = m_callLog->verticalScrollBar();
        const bool atEnd = bar->value() >= bar->maximum();
        appendLogRow(m_callLog, line);
        if (m_callLog->rowCount() > m_maxLogLines) {
            m_callLog->removeRow(0);
        }
        if (atEnd) {
            m_callLog->scrollToBottom();
        }
    }
    if (!logShown(line)) {
        return;
    }
    // the view stays where the user scrolled to; at the end it follows
    QScrollBar *bar = m_log->verticalScrollBar();
    const bool atEnd = bar->value() >= bar->maximum();

    appendLogRow(m_log, line);
    if (m_log->rowCount() > m_maxLogLines) {
        m_log->removeRow(0);
    }
    if (atEnd) {
        m_log->scrollToBottom();
    }
}

void CellularGUI::renderLog()
{
    m_log->setUpdatesEnabled(false);
    m_log->setRowCount(0);
    for (const LogLine& line : m_logLines)
    {
        if (logShown(line)) {
            appendLogRow(m_log, line);
        }
    }
    m_log->setUpdatesEnabled(true);
    m_log->scrollToBottom();
}

// the Call section's table anew: the lines of the followed phone (and of its channel now)
void CellularGUI::renderCallLog()
{
    m_callLog->setUpdatesEnabled(false);
    m_callLog->setRowCount(0);
    m_callLastIsLast = false;
    for (const LogLine& line : m_logLines)
    {
        m_callLastIsLast = callLine(line.network, line.text);
        if (m_callLastIsLast) {
            appendLogRow(m_callLog, line);
        }
    }
    m_callLog->setUpdatesEnabled(true);
    m_callLog->scrollToBottom();
}

// ---- the plumbing of a feature GUI ----

void CellularGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();
    applySettings();
}

// the settings with the book (presets are saved from here)
QByteArray CellularGUI::serialize() const
{
    CellularSettings settings = m_settings;

    settings.m_book = CellularBook::toBytes(m_book);
    return settings.serialize();
}

bool CellularGUI::deserialize(const QByteArray& data)
{
    const bool ok = m_settings.deserialize(data);

    m_feature->setWorkspaceIndex(m_settings.m_workspaceIndex);
    displaySettings();
    applySettings();
    // the book of the settings replaces the feature's (settings without a book leave it); the
    // feature sends its records back
    if (!m_settings.m_book.isEmpty())
    {
        m_book = modemnmt::NmtPhoneBook();
        CellularBook::fromBytes(m_settings.m_book, m_book);
        m_cellular->getInputMessageQueue()->push(Cellular::MsgBookReplace::create(m_settings.m_book));
        m_phones->setRowCount(0);
        showMobiles();
    }
    return ok;
}

void CellularGUI::setWorkspaceIndex(int index)
{
    m_settings.m_workspaceIndex = index;
    m_feature->setWorkspaceIndex(index);
}

void CellularGUI::onWidgetRolled(QWidget* widget, bool rollDown)
{
    (void) widget;
    (void) rollDown;
    getRollupContents()->saveState(m_rollupState);
}

void CellularGUI::handleInputMessages()
{
    Message* message;

    while ((message = getInputMessageQueue()->pop()))
    {
        handleMessage(*message);
        delete message;
    }
}

bool CellularGUI::handleMessage(const Message& message)
{
    if (Cellular::MsgReportLog::match(message))
    {
        const Cellular::MsgReportLog& report = static_cast<const Cellular::MsgReportLog&>(message);
        addLog(report.getNetwork(), report.getText(), report.getKind());
        return true;
    }
    else if (Cellular::MsgReportStatus::match(message))
    {
        showStatus(static_cast<const Cellular::MsgReportStatus&>(message));
        return true;
    }
    else if (Cellular::MsgReportSip::match(message))
    {
        const Cellular::MsgReportSip& r = static_cast<const Cellular::MsgReportSip&>(message);
        m_sipHealth = r.getHealth();
        m_sipCalls = r.getCalls();
        if (!r.getStatus().isEmpty()) {
            m_sipStatus = r.getStatus();
        }
        showSip();
        return true;
    }
    else if (Cellular::MsgReportConsole::match(message))
    {
        const Cellular::MsgReportConsole& r = static_cast<const Cellular::MsgReportConsole&>(message);
        const bool rings = r.m_state == Cellular::MsgReportConsole::Incoming && m_consoleReport.m_state != r.m_state;
        m_consoleReport.m_state = r.m_state;
        m_consoleReport.m_network = r.m_network;
        m_consoleReport.m_peer = r.m_peer;
        m_consoleReport.m_since = r.m_since;
        m_consoleReport.m_keys = r.m_keys;
        showConsole();
        showSpeech();
        // a call to the console: its tab shows
        if (rings) {
            m_tabs->setCurrentIndex(TabConsole);
        }
        return true;
    }
    else if (Cellular::MsgReportSpeech::match(message))
    {
        const Cellular::MsgReportSpeech& report = static_cast<const Cellular::MsgReportSpeech&>(message);
        const QDateTime now = QDateTime::currentDateTime();
        for (const CellularCallSpeech& call : report.m_calls)
        {
            m_speech[call.phone].call = call;
            m_speech[call.phone].received = now;
        }
        m_phones->viewport()->update();
        showSpeech();
        return true;
    }
    else if (Cellular::MsgBookRecord::match(message))
    {
        // the feature's record as it is now: the copy follows it exactly
        const Cellular::MsgBookRecord& msg = static_cast<const Cellular::MsgBookRecord&>(message);
        m_book.forget(msg.m_record.system, msg.m_record.number);
        if (!msg.m_removed) {
            m_book.merge(msg.m_record);
        }
        showMobiles();
        return true;
    }
    else if (Cellular::MsgConfigureCellular::match(message))
    {
        // the columns are the GUI's: moving one does not reach the feature, its copy is old
        const CellularSettings view = m_settings;
        m_settings = static_cast<const Cellular::MsgConfigureCellular&>(message).getSettings();
        m_settings.m_networkColumnIndexes = view.m_networkColumnIndexes;
        m_settings.m_networkColumnSizes = view.m_networkColumnSizes;
        m_settings.m_carrierColumnIndexes = view.m_carrierColumnIndexes;
        m_settings.m_carrierColumnSizes = view.m_carrierColumnSizes;
        m_settings.setRollupState(&m_rollupState);
        displaySettings();
        return true;
    }
    return false;
}

void CellularGUI::tick()
{
    if (++m_tickCount % 10 != 0) {
        return;
    }
    // the tester was started or stopped, by its button or by itself
    const bool running = m_cellular->getState() == Feature::StRunning;
    if (m_startStop->isChecked() != running || m_shownRunning != running)
    {
        m_shownRunning = running;
        m_doApplySettings = false;
        m_startStop->setChecked(running);
        m_doApplySettings = true;
        if (!running)
        {
            // the reports were of the run that ended: nothing is on the air now
            m_status.clear();
            showCarriers();
            showMobiles();
        }
        showSummary();
        showNetworkStates();
    }
    // a device may be retuned or its rate changed from its own window, also while the tester is stopped
    showDeviceFit();
}
