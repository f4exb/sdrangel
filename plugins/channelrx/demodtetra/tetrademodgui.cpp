///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026, Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#include <QDateTime>
#include <QDebug>
#include <QHeaderView>
#include <QScrollBar>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>

#include "device/deviceuiset.h"
#include "dsp/dspcommands.h"
#include "plugin/pluginapi.h"
#include "util/db.h"
#include "gui/basicchannelsettingsdialog.h"
#include "gui/crightclickenabler.h"
#include "gui/audioselectdialog.h"
#include "gui/dialpopup.h"
#include "gui/dialogpositioner.h"
#include "dsp/dspengine.h"
#include "maincore.h"

#include "tetrademod.h"
#include "tetrademodgui.h"
#include "ui_tetrademodgui.h"

namespace {

void appendLog(QTextEdit *edit, const QString& line)
{
    QDateTime dt = QDateTime::currentDateTime();
    QTextCursor cursor(edit->document());
    cursor.movePosition(QTextCursor::End, QTextCursor::MoveAnchor);
    cursor.insertText(QString("%1 %2\n").arg(dt.toString("HH:mm:ss")).arg(line));
    edit->setTextCursor(cursor);
    edit->ensureCursorVisible();
    edit->verticalScrollBar()->setValue(edit->verticalScrollBar()->maximum());
    // The document layout and scroll bar range are updated on the next event
    // loop pass, especially with a maximum block count: scroll again then so
    // that the last line is fully visible.
    QTimer::singleShot(0, edit, [edit]() {
        QScrollBar *scrollBar = edit->verticalScrollBar();
        scrollBar->setValue(scrollBar->maximum());
    });
}

} // namespace

TetraDemodGUI* TetraDemodGUI::create(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSink *rxChannel)
{
    TetraDemodGUI* gui = new TetraDemodGUI(pluginAPI, deviceUISet, rxChannel);
    return gui;
}

void TetraDemodGUI::destroy()
{
    delete this;
}

void TetraDemodGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    blockApplySettings(true);
    displaySettings();
    blockApplySettings(false);
    applySettings(QList<QString>(), true);
}

QByteArray TetraDemodGUI::serialize() const
{
    return m_settings.serialize();
}

bool TetraDemodGUI::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data))
    {
        displaySettings();
        applySettings(QList<QString>(), true);
        return true;
    }
    else
    {
        resetToDefaults();
        return false;
    }
}

bool TetraDemodGUI::handleMessage(const Message& message)
{
    if (TetraDemod::MsgConfigureTetraDemod::match(message))
    {
        const TetraDemod::MsgConfigureTetraDemod& cfg = (TetraDemod::MsgConfigureTetraDemod&) message;

        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }

        blockApplySettings(true);
        m_channelMarker.updateSettings(static_cast<const ChannelMarker*>(m_settings.m_channelMarker));
        displaySettings();
        blockApplySettings(false);
        return true;
    }
    else if (DSPSignalNotification::match(message))
    {
        DSPSignalNotification& notif = (DSPSignalNotification&) message;
        m_deviceCenterFrequency = notif.getCenterFrequency();
        m_basebandSampleRate = notif.getSampleRate();
        ui->deltaFrequency->setValueRange(false, 7, -m_basebandSampleRate/2, m_basebandSampleRate/2);
        ui->deltaFrequencyLabel->setToolTip(tr("Range %1 %L2 Hz").arg(QChar(0xB1)).arg(m_basebandSampleRate/2));
        updateAbsoluteCenterFrequency();
        return true;
    }
    else if (TetraDemod::MsgReportSDS::match(message))
    {
        const TetraDemod::MsgReportSDS& report = (TetraDemod::MsgReportSDS&) message;
        appendLog(ui->sdsLog, tr("%1 -> %2: %3")
            .arg(report.getFrom())
            .arg(report.getTo())
            .arg(report.getText()));
        return true;
    }
    else if (TetraDemod::MsgReportCall::match(message))
    {
        const TetraDemod::MsgReportCall& report = (TetraDemod::MsgReportCall&) message;

        if (ui->callsTable->rowCount() >= 500) {
            ui->callsTable->removeRow(0);
        }

        int row = ui->callsTable->rowCount();
        ui->callsTable->insertRow(row);
        ui->callsTable->setItem(row, 0, new QTableWidgetItem(QDateTime::currentDateTime().toString("HH:mm:ss")));
        ui->callsTable->setItem(row, 1, new QTableWidgetItem(report.getTime()));
        ui->callsTable->setItem(row, 2, new QTableWidgetItem(report.getState()));
        ui->callsTable->setItem(row, 3, new QTableWidgetItem(QString::number(report.getCallId())));
        ui->callsTable->setItem(row, 4, new QTableWidgetItem(report.getSrc()));
        ui->callsTable->setItem(row, 5, new QTableWidgetItem(report.getDst()));
        ui->callsTable->setItem(row, 6, new QTableWidgetItem(report.isGroup() ? tr("yes") : tr("no")));
        ui->callsTable->setItem(row, 7, new QTableWidgetItem(report.isEncrypted() ? tr("yes") : tr("no")));
        ui->callsTable->setItem(row, 8, new QTableWidgetItem(QString("0x%1").arg(report.getTimeslots(), 0, 16)));
        ui->callsTable->setItem(row, 9, new QTableWidgetItem(QString::number(report.getCause())));
        ui->callsTable->scrollToBottom();
        return true;
    }
    else if (TetraDemod::MsgReportCell::match(message))
    {
        const TetraDemod::MsgReportCell& report = (TetraDemod::MsgReportCell&) message;
        QString cell = tr("Cell: MCC %1 MNC %2 CC %3")
            .arg(report.getMcc())
            .arg(report.getMnc())
            .arg(report.getColourCode());

        if (report.getHaveSysinfo())
        {
            cell += tr(" LA %1 DL %2 Hz UL %3 Hz")
                .arg(report.getLocationArea())
                .arg(report.getDlFreqHz())
                .arg(report.getUlFreqHz());
        }
        if (report.getAirEncryption()) {
            cell += tr(" [air encryption]");
        }

        ui->cellText->setText(cell);
        appendLog(ui->logText, cell);
        return true;
    }
    else if (TetraDemod::MsgReportInfo::match(message))
    {
        const TetraDemod::MsgReportInfo& report = (TetraDemod::MsgReportInfo&) message;
        appendLog(ui->logText, report.getText());
        return true;
    }
    else
    {
        return false;
    }
}

void TetraDemodGUI::handleInputMessages()
{
    Message* message;

    while ((message = getInputMessageQueue()->pop()))
    {
        if (!handleMessage(*message)) {
            qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
        }
        delete message;
    }
}

void TetraDemodGUI::on_deltaFrequency_changed(qint64 value)
{
    m_channelMarker.setCenterFrequency(value);
    m_settings.m_inputFrequencyOffset = value;
    updateAbsoluteCenterFrequency();
    applySettings(QList<QString>({"inputFrequencyOffset"}));
}

void TetraDemodGUI::on_rfBW_valueChanged(int value)
{
    m_channelMarker.setBandwidth(value * 100);
    m_settings.m_rfBandwidth = value * 100.0;
    ui->rfBWText->setText(QString("%1k").arg(value / 10.0, 0, 'f', 1));
    applySettings(QList<QString>({"rfBandwidth"}));
}

void TetraDemodGUI::on_volume_valueChanged(int value)
{
    m_settings.m_volume = value / 100.0;
    ui->volumeText->setText(QString("%1").arg(value / 100.0, 0, 'f', 2));
    applySettings(QList<QString>({"volume"}));
}

void TetraDemodGUI::on_audioMute_toggled(bool checked)
{
    m_settings.m_audioMute = checked;
    applySettings(QList<QString>({"audioMute"}));
}

void TetraDemodGUI::on_clearLog_clicked()
{
    ui->logText->clear();
}

void TetraDemodGUI::on_clearCalls_clicked()
{
    ui->callsTable->setRowCount(0);
}

void TetraDemodGUI::on_clearSds_clicked()
{
    ui->sdsLog->clear();
}

void TetraDemodGUI::onWidgetRolled(QWidget* widget, bool rollDown)
{
    (void) widget;
    (void) rollDown;

    getRollupContents()->saveState(m_rollupState);
    applySettings(QList<QString>({"rollupState"}));
}

void TetraDemodGUI::onMenuDialogCalled(const QPoint &p)
{
    if (m_contextMenuType == ContextMenuType::ContextMenuChannelSettings)
    {
        BasicChannelSettingsDialog dialog(&m_channelMarker, this);
        dialog.setUseReverseAPI(m_settings.m_useReverseAPI);
        dialog.setReverseAPIAddress(m_settings.m_reverseAPIAddress);
        dialog.setReverseAPIPort(m_settings.m_reverseAPIPort);
        dialog.setReverseAPIDeviceIndex(m_settings.m_reverseAPIDeviceIndex);
        dialog.setReverseAPIChannelIndex(m_settings.m_reverseAPIChannelIndex);
        dialog.setDefaultTitle(m_displayedName);

        if (m_deviceUISet->m_deviceMIMOEngine)
        {
            dialog.setNumberOfStreams(m_tetraDemod->getNumberOfDeviceStreams());
            dialog.setStreamIndex(m_settings.m_streamIndex);
        }

        dialog.move(p);
        new DialogPositioner(&dialog, false);
        dialog.exec();

        m_settings.m_rgbColor = m_channelMarker.getColor().rgb();
        m_settings.m_title = m_channelMarker.getTitle();
        m_settings.m_useReverseAPI = dialog.useReverseAPI();
        m_settings.m_reverseAPIAddress = dialog.getReverseAPIAddress();
        m_settings.m_reverseAPIPort = dialog.getReverseAPIPort();
        m_settings.m_reverseAPIDeviceIndex = dialog.getReverseAPIDeviceIndex();
        m_settings.m_reverseAPIChannelIndex = dialog.getReverseAPIChannelIndex();

        setWindowTitle(m_settings.m_title);
        setTitle(m_channelMarker.getTitle());
        setTitleColor(m_settings.m_rgbColor);

        QList<QString> settingsKeys({
            "rgbColor",
            "title",
            "useReverseAPI",
            "reverseAPIAddress",
            "reverseAPIPort",
            "reverseAPIDeviceIndex",
            "reverseAPIChannelIndex"
        });

        if (m_deviceUISet->m_deviceMIMOEngine)
        {
            settingsKeys.append("streamIndex");
            m_settings.m_streamIndex = dialog.getSelectedStreamIndex();
            m_channelMarker.clearStreamIndexes();
            m_channelMarker.addStreamIndex(m_settings.m_streamIndex);
            updateIndexLabel();
        }

        applySettings(settingsKeys);
    }

    resetContextMenuType();
}

TetraDemodGUI::TetraDemodGUI(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSink *rxChannel, QWidget* parent) :
    ChannelGUI(parent),
    ui(new Ui::TetraDemodGUI),
    m_pluginAPI(pluginAPI),
    m_deviceUISet(deviceUISet),
    m_channelMarker(this),
    m_deviceCenterFrequency(0),
    m_basebandSampleRate(1),
    m_doApplySettings(true),
    m_tetraDemod(nullptr),
    m_audioSampleRate(-1),
    m_locked(false),
    m_modemUsable(true),
    m_tickCount(0)
{
    setAttribute(Qt::WA_DeleteOnClose, true);
    m_helpURL = "plugins/channelrx/demodtetra/readme.md";
    RollupContents *rollupContents = getRollupContents();
    ui->setupUi(rollupContents);
    setSizePolicy(rollupContents->sizePolicy());
    rollupContents->arrangeRollups();
    connect(rollupContents, SIGNAL(widgetRolled(QWidget*,bool)), this, SLOT(onWidgetRolled(QWidget*,bool)));

    connect(this, SIGNAL(customContextMenuRequested(const QPoint &)), this, SLOT(onMenuDialogCalled(const QPoint &)));
    connect(getInputMessageQueue(), SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));

    CRightClickEnabler *audioMuteRightClickEnabler = new CRightClickEnabler(ui->audioMute);
    connect(audioMuteRightClickEnabler, SIGNAL(rightClick(const QPoint &)), this, SLOT(audioSelect(const QPoint &)));

    m_tetraDemod = (TetraDemod*) rxChannel;
    m_tetraDemod->setMessageQueueToGUI(getInputMessageQueue());

    connect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick()));

    ui->audioMute->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
    ui->deltaFrequencyLabel->setText(QString("%1f").arg(QChar(0x94, 0x03)));
    ui->deltaFrequency->setColorMapper(ColorMapper(ColorMapper::GrayGold));
    ui->deltaFrequency->setValueRange(false, 7, -9999999, 9999999);
    ui->channelPowerMeter->setColorTheme(LevelMeterSignalDB::ColorGreenAndBlue);

    ui->callsTable->setColumnCount(10);
    ui->callsTable->setHorizontalHeaderLabels({
        tr("Time"), tr("TDMA"), tr("State"), tr("Call ID"), tr("Src"), tr("Dst"),
        tr("Group"), tr("Encrypted"), tr("TS"), tr("Cause")
    });
    ui->callsTable->horizontalHeaderItem(0)->setToolTip(tr("Local time the event was received"));
    ui->callsTable->horizontalHeaderItem(1)->setToolTip(tr("TETRA TDMA time (multiframe/frame/timeslot)"));
    ui->callsTable->horizontalHeader()->setStretchLastSection(true);
    ui->callsTable->verticalHeader()->setVisible(false);
    ui->callsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->callsTable->setSelectionBehavior(QAbstractItemView::SelectRows);

    ui->logText->document()->setMaximumBlockCount(1000);
    ui->sdsLog->document()->setMaximumBlockCount(1000);

    m_channelMarker.blockSignals(true);
    m_channelMarker.setColor(Qt::cyan);
    m_channelMarker.setBandwidth(m_settings.m_rfBandwidth);
    m_channelMarker.setCenterFrequency(0);
    m_channelMarker.setTitle("TETRA Demodulator");
    m_channelMarker.blockSignals(false);
    m_channelMarker.setVisible(true); // activate signal on the last setting only

    m_deviceUISet->addChannelMarker(&m_channelMarker);

    connect(&m_channelMarker, SIGNAL(changedByCursor()), this, SLOT(channelMarkerChangedByCursor()));
    connect(&m_channelMarker, SIGNAL(highlightedByCursor()), this, SLOT(channelMarkerHighlightedByCursor()));

    m_settings.setChannelMarker(&m_channelMarker);
    m_settings.setRollupState(&m_rollupState);

    displaySettings();
    makeUIConnections();
    applySettings(QList<QString>(), true);
    DialPopup::addPopupsToChildDials(this);
    m_resizer.enableChildMouseTracking();
}

TetraDemodGUI::~TetraDemodGUI()
{
    delete ui;
}

void TetraDemodGUI::displaySettings()
{
    m_channelMarker.blockSignals(true);
    m_channelMarker.setCenterFrequency(m_settings.m_inputFrequencyOffset);
    m_channelMarker.setBandwidth(m_settings.m_rfBandwidth);
    m_channelMarker.setColor(m_settings.m_rgbColor);
    m_channelMarker.setTitle(m_settings.m_title);
    m_channelMarker.blockSignals(false);
    setTitleColor(m_settings.m_rgbColor); // activate signal on the last setting only

    setWindowTitle(m_channelMarker.getTitle());
    setTitle(m_channelMarker.getTitle());

    blockApplySettings(true);

    ui->deltaFrequency->setValue(m_channelMarker.getCenterFrequency());
    ui->rfBW->setValue(m_settings.m_rfBandwidth / 100.0);
    ui->rfBWText->setText(QString("%1k").arg(ui->rfBW->value() / 10.0, 0, 'f', 1));
    ui->volume->setValue(m_settings.m_volume * 100.0);
    ui->volumeText->setText(QString("%1").arg(ui->volume->value() / 100.0, 0, 'f', 2));
    ui->audioMute->setChecked(m_settings.m_audioMute);
    ui->modemText->setText(tr("Modem OK"));

    updateIndexLabel();

    getRollupContents()->restoreState(m_rollupState);
    updateAbsoluteCenterFrequency();
    blockApplySettings(false);
}

void TetraDemodGUI::applySettings(const QList<QString>& settingsKeys, bool force)
{
    if (m_doApplySettings)
    {
        qDebug() << "TetraDemodGUI::applySettings";

        TetraDemod::MsgConfigureTetraDemod* message = TetraDemod::MsgConfigureTetraDemod::create(m_settings, settingsKeys, force);
        m_tetraDemod->getInputMessageQueue()->push(message);
    }
}

void TetraDemodGUI::leaveEvent(QEvent* event)
{
    m_channelMarker.setHighlighted(false);
    ChannelGUI::leaveEvent(event);
}

void TetraDemodGUI::enterEvent(EnterEventType* event)
{
    m_channelMarker.setHighlighted(true);
    ChannelGUI::enterEvent(event);
}

void TetraDemodGUI::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void TetraDemodGUI::channelMarkerChangedByCursor()
{
    ui->deltaFrequency->setValue(m_channelMarker.getCenterFrequency());
    m_settings.m_inputFrequencyOffset = m_channelMarker.getCenterFrequency();
    applySettings(QList<QString>({"inputFrequencyOffset"}));
}

void TetraDemodGUI::channelMarkerHighlightedByCursor()
{
    setHighlighted(m_channelMarker.getHighlighted());
}

void TetraDemodGUI::audioSelect(const QPoint& p)
{
    AudioSelectDialog audioSelect(DSPEngine::instance()->getAudioDeviceManager(), m_settings.m_audioDeviceName);
    audioSelect.move(p);
    new DialogPositioner(&audioSelect, false);
    audioSelect.exec();

    if (audioSelect.m_selected)
    {
        m_settings.m_audioDeviceName = audioSelect.m_audioDeviceName;
        applySettings(QList<QString>({"audioDeviceName"}));
    }
}

void TetraDemodGUI::tick()
{
    double magsqAvg, magsqPeak;
    int nbMagsqSamples;
    m_tetraDemod->getMagSqLevels(magsqAvg, magsqPeak, nbMagsqSamples);
    double powDbAvg = CalcDb::dbPower(magsqAvg);
    double powDbPeak = CalcDb::dbPower(magsqPeak);

    ui->channelPowerMeter->levelChanged(
            (100.0f + powDbAvg) / 100.0f,
            (100.0f + powDbPeak) / 100.0f,
            nbMagsqSamples);

    if (m_tickCount % 4 == 0) {
        ui->channelPower->setText(tr("%1 dB").arg(powDbAvg, 0, 'f', 1));
    }

    if (m_tickCount % 8 == 0)
    {
        bool locked = m_tetraDemod->isLocked();
        bool modemUsable = m_tetraDemod->isModemUsable();
        int audioSampleRate = m_tetraDemod->getAudioSampleRate();
        int channelSampleRate = m_tetraDemod->getChannelSampleRate();

        if (locked != m_locked)
        {
            if (locked) {
                ui->lockText->setStyleSheet("QLabel { background-color : green; }");
            } else {
                ui->lockText->setStyleSheet(tr("QLabel { background-color : %1; }").arg(palette().button().color().name()));
            }
            ui->lockText->setText(locked ? tr("LOCKED") : tr("UNLOCKED"));
            m_locked = locked;
        }

        if (modemUsable != m_modemUsable)
        {
            ui->modemText->setText(modemUsable ? tr("Modem OK") : tr("Channel rate too low (need >= 36 kS/s)"));
            m_modemUsable = modemUsable;
        }

        if (audioSampleRate != m_audioSampleRate)
        {
            if (audioSampleRate < 0) {
                ui->audioMute->setStyleSheet("QToolButton { background-color : red; }");
            } else {
                ui->audioMute->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
            }
            m_audioSampleRate = audioSampleRate;
        }

        ui->crcText->setText(tr("CRC OK: %1").arg(m_tetraDemod->getCrcOk()));
        ui->framesText->setText(tr("Frames: %1 / bad: %2")
            .arg(m_tetraDemod->getFramesDecoded())
            .arg(m_tetraDemod->getFramesBad()));
        ui->ratesText->setText(tr("Channel: %1 S/s  Audio: %2 S/s").arg(channelSampleRate).arg(audioSampleRate));
    }

    m_tickCount++;
}

void TetraDemodGUI::makeUIConnections()
{
    QObject::connect(ui->deltaFrequency, &ValueDialZ::changed, this, &TetraDemodGUI::on_deltaFrequency_changed);
    QObject::connect(ui->rfBW, &QSlider::valueChanged, this, &TetraDemodGUI::on_rfBW_valueChanged);
    QObject::connect(ui->volume, &QDial::valueChanged, this, &TetraDemodGUI::on_volume_valueChanged);
    QObject::connect(ui->audioMute, &QToolButton::toggled, this, &TetraDemodGUI::on_audioMute_toggled);
    QObject::connect(ui->clearLog, &QPushButton::clicked, this, &TetraDemodGUI::on_clearLog_clicked);
    QObject::connect(ui->clearCalls, &QPushButton::clicked, this, &TetraDemodGUI::on_clearCalls_clicked);
    QObject::connect(ui->clearSds, &QPushButton::clicked, this, &TetraDemodGUI::on_clearSds_clicked);
}

void TetraDemodGUI::updateAbsoluteCenterFrequency()
{
    setStatusFrequency(m_deviceCenterFrequency + m_settings.m_inputFrequencyOffset);
}
