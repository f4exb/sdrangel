///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2023 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2018 beta-tester <alpha-beta-release@gmx.net>                   //
// Copyright (C) 2018 Jason Gerecke <killertofu@gmail.com>                       //
// Copyright (C) 2021-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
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

#include "bfmdemodgui.h"
#include "util/rds.h"

#include "device/deviceuiset.h"
#include <QDockWidget>
#include <QMainWindow>
#include <QMenu>
#include <QDebug>
#include "boost/format.hpp"
#include <sstream>
#include <iostream>
#include <iomanip>

#include "dsp/dspengine.h"
#include "dsp/spectrumvis.h"
#include "dsp/dspcommands.h"
#include "gui/glspectrum.h"
#include "plugin/pluginapi.h"
#include "util/db.h"
#include "gui/basicchannelsettingsdialog.h"
#include "gui/crightclickenabler.h"
#include "gui/audioselectdialog.h"
#include "gui/dialogpositioner.h"
#include "maincore.h"

#include "bfmdemodblenddialog.h"
#include "bfmdemodscadialog.h"
#include "gui/buttonswitch.h"
#include "bfmdemodreport.h"
#include "bfmdemodsettings.h"
#include "bfmdemod.h"
#include "rdstmc.h"
#include "ui_bfmdemodgui.h"

BFMDemodGUI* BFMDemodGUI::create(PluginAPI* pluginAPI, DeviceUISet *deviceUIset, BasebandSampleSink *rxChannel)
{
	BFMDemodGUI* gui = new BFMDemodGUI(pluginAPI, deviceUIset, rxChannel);
	return gui;
}

void BFMDemodGUI::destroy()
{
	delete this;
}

void BFMDemodGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();

    blockApplySettings(true);
    ui->g00AltFrequenciesBox->setEnabled(false);
    ui->g14MappedFrequencies->setEnabled(false);
    ui->g14AltFrequencies->setEnabled(false);
	blockApplySettings(false);

	applySettings(QStringList(), true);
}

QByteArray BFMDemodGUI::serialize() const
{
    return m_settings.serialize();
}

bool BFMDemodGUI::deserialize(const QByteArray& data)
{
    if(m_settings.deserialize(data)) {
        displaySettings();
        applySettings(QStringList(), true);
        return true;
    } else {
        resetToDefaults();
        return false;
    }
}

bool BFMDemodGUI::handleMessage(const Message& message)
{
    if (BFMDemodReport::MsgReportChannelSampleRateChanged::match(message))
    {
        BFMDemodReport::MsgReportChannelSampleRateChanged& report = (BFMDemodReport::MsgReportChannelSampleRateChanged&) message;
        m_rate = report.getSampleRate();
        qDebug("BFMDemodGUI::handleMessage: BFMDemodReport::MsgReportChannelSampleRateChanged: %d S/s", m_rate);
        ui->glSpectrum->setCenterFrequency(m_rate / 4);
        ui->glSpectrum->setSampleRate(m_rate / 2);
        return true;
    }
    else if (BFMDemod::MsgConfigureBFMDemod::match(message))
    {
        qDebug("BFMDemodGUI::handleMessage: BFMDemod::MsgConfigureBFMDemod");
        const BFMDemod::MsgConfigureBFMDemod& cfg = (BFMDemod::MsgConfigureBFMDemod&) message;
        m_settings = cfg.getSettings();
        blockApplySettings(true);
		ui->spectrumGUI->updateSettings();
		m_channelMarker.updateSettings(static_cast<const ChannelMarker*>(m_settings.m_channelMarker));
        displaySettings();

        if (m_scaDialog) {
            m_scaDialog->reload();
        }

        blockApplySettings(false);
        return true;
    }
    else if (DSPSignalNotification::match(message))
    {
        DSPSignalNotification& notif = (DSPSignalNotification&) message;
        m_deviceCenterFrequency = notif.getCenterFrequency();
        m_basebandSampleRate = notif.getSampleRate();
        ui->deltaFrequency->setValueRange(false, 8, -m_basebandSampleRate/2, m_basebandSampleRate/2);
        ui->deltaFrequencyLabel->setToolTip(tr("Range %1 %L2 Hz").arg(QChar(0xB1)).arg(m_basebandSampleRate/2));
        updateAbsoluteCenterFrequency();
        return true;
    }
    else
    {
        return false;
    }
}

void BFMDemodGUI::handleInputMessages()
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

void BFMDemodGUI::channelMarkerChangedByCursor()
{
    ui->deltaFrequency->setValue(m_channelMarker.getCenterFrequency());
    m_settings.m_inputFrequencyOffset = m_channelMarker.getCenterFrequency();
    applySettings(QStringList({"inputFrequencyOffset"}));
}

void BFMDemodGUI::channelMarkerHighlightedByCursor()
{
    setHighlighted(m_channelMarker.getHighlighted());
}

void BFMDemodGUI::on_deltaFrequency_changed(qint64 value)
{
    m_channelMarker.setCenterFrequency(value);
    m_settings.m_inputFrequencyOffset = m_channelMarker.getCenterFrequency();
    updateAbsoluteCenterFrequency();
    applySettings(QStringList({"inputFrequencyOffset"}));
}

void BFMDemodGUI::on_rfBW_valueChanged(int value)
{
	ui->rfBWText->setText(QString("%1 kHz").arg(BFMDemodSettings::getRFBW(value) / 1000.0));
	m_channelMarker.setBandwidth(BFMDemodSettings::getRFBW(value));
	m_settings.m_rfBandwidth = BFMDemodSettings::getRFBW(value);
	applySettings(QStringList({"rfBandwidth"}));
}

void BFMDemodGUI::on_afBW_valueChanged(int value)
{
	ui->afBWText->setText(QString("%1 kHz").arg(value));
	m_settings.m_afBandwidth = value * 1000.0;
	applySettings(QStringList({"afBandwidth"}));
}

void BFMDemodGUI::on_deEmphasis_currentIndexChanged(int index)
{
	m_settings.m_deEmphasis = static_cast<BFMDemodSettings::DeEmphasis>(index);
	applySettings(QStringList({"deEmphasis"}));
}

void BFMDemodGUI::on_volume_valueChanged(int value)
{
	ui->volumeText->setText(QString("%1").arg(value / 10.0, 0, 'f', 1));
	m_settings.m_volume = value / 10.0;
	applySettings(QStringList({"volume"}));
}

void BFMDemodGUI::on_squelch_valueChanged(int value)
{
	ui->squelchText->setText(QString("%1 dB").arg(value));
	m_settings.m_squelch = value;
	applySettings(QStringList({"squelch"}));
}

void BFMDemodGUI::on_audioMute_toggled(bool mute)
{
	m_settings.m_audioMute = mute;
	applySettings(QStringList({"audioMute"}));
}

void BFMDemodGUI::on_audioStereo_toggled(bool stereo)
{
	if (!stereo)
	{
		ui->audioStereo->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
	}

	m_settings.m_audioStereo = stereo;
	applySettings(QStringList({"audioStereo"}));
}

void BFMDemodGUI::on_lsbStereo_toggled(bool lsb)
{
    m_settings.m_lsbStereo = lsb;
	applySettings(QStringList({"lsbStereo"}));
}

void BFMDemodGUI::on_stereoBlend_toggled(bool blend)
{
    m_settings.m_stereoBlend = blend;
    applySettings(QStringList({"stereoBlend"}));

    if (!blend) {
        ui->stereoBlend->setToolTip("Stereo blend from the measured carrier-to-noise ratio (off: full stereo with pilot lock). Right click: high blend, soft mute");
    }
}

void BFMDemodGUI::on_showPilot_clicked()
{
    m_settings.m_showPilot = ui->showPilot->isChecked();
	applySettings(QStringList({"showPilot"}));
}

void BFMDemodGUI::on_rds_clicked()
{
    m_settings.m_rdsActive = ui->rds->isChecked();
	applySettings(QStringList({"rdsActive"}));
}

void BFMDemodGUI::on_clearData_clicked(bool checked)
{
    (void) checked;
	if (ui->rds->isChecked())
	{
		m_bfmDemod->clearRDSParser();

		ui->g00ProgServiceName->clear();
		ui->go2Text->clear();
		ui->go2PrevText->clear();
		ui->g14ProgServiceNames->clear();
		ui->g14MappedFrequencies->clear();
		ui->g14AltFrequencies->clear();

		ui->g00AltFrequenciesBox->setEnabled(false);
		ui->g14MappedFrequencies->setEnabled(false);
		ui->g14AltFrequencies->setEnabled(false);

		rdsUpdate(true);
	}
}

void BFMDemodGUI::on_g14ProgServiceNames_currentIndexChanged(int _index)
{
	RDSParser parser;

	if (!m_bfmDemod->copyRDSParser(parser)) {
		return;
	}

    uint32_t index = _index & 0x7FFFFFF;

	if (index < m_g14ComboIndex.size())
	{
		unsigned int piKey = m_g14ComboIndex[index];
		RDSParser::freqs_map_t::const_iterator mIt = parser.m_g14_mapped_freqs.find(piKey);

		if (mIt != parser.m_g14_mapped_freqs.end())
		{
			ui->g14MappedFrequencies->clear();
			RDSParser::freqs_set_t::iterator sIt = (mIt->second).begin();
			const RDSParser::freqs_set_t::iterator sItEnd = (mIt->second).end();

			for (; sIt != sItEnd; ++sIt)
			{
				std::ostringstream os;
				os << std::fixed << std::showpoint << std::setprecision(2) << *sIt;
				ui->g14MappedFrequencies->addItem(os.str().c_str());
			}

			ui->g14MappedFrequencies->setEnabled(ui->g14MappedFrequencies->count() > 0);
		}

		mIt = parser.m_g14_alt_freqs.find(piKey);

		if (mIt != parser.m_g14_alt_freqs.end())
		{
			ui->g14AltFrequencies->clear();
			RDSParser::freqs_set_t::iterator sIt = (mIt->second).begin();
			const RDSParser::freqs_set_t::iterator sItEnd = (mIt->second).end();

			for (; sIt != sItEnd; ++sIt)
			{
				std::ostringstream os;
				os << std::fixed << std::showpoint << std::setprecision(2) << *sIt;
				ui->g14AltFrequencies->addItem(os.str().c_str());
			}

			ui->g14AltFrequencies->setEnabled(ui->g14AltFrequencies->count() > 0);
		}
	}
}

void BFMDemodGUI::on_g00AltFrequenciesBox_activated(int index)
{
    (void) index;
	qint64 f = (qint64) ((ui->g00AltFrequenciesBox->currentText()).toDouble() * 1e6);
	changeFrequency(f);
}

void BFMDemodGUI::on_go2ClearPrevText_clicked()
{
	ui->go2PrevText->clear();
}

void BFMDemodGUI::on_g14MappedFrequencies_activated(int index)
{
    (void) index;
	qint64 f = (qint64) ((ui->g14MappedFrequencies->currentText()).toDouble() * 1e6);
	changeFrequency(f);
}

void BFMDemodGUI::on_g14AltFrequencies_activated(int index)
{
    (void) index;
	qint64 f = (qint64) ((ui->g14AltFrequencies->currentText()).toDouble() * 1e6);
	changeFrequency(f);
}

void BFMDemodGUI::onWidgetRolled(QWidget* widget, bool rollDown)
{
    (void) widget;
    (void) rollDown;

    getRollupContents()->saveState(m_rollupState);
    applySettings(QStringList());
}

void BFMDemodGUI::onMenuDialogCalled(const QPoint &p)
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
            dialog.setNumberOfStreams(m_bfmDemod->getNumberOfDeviceStreams());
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

        if (m_deviceUISet->m_deviceMIMOEngine)
        {
            m_settings.m_streamIndex = dialog.getSelectedStreamIndex();
            m_channelMarker.clearStreamIndexes();
            m_channelMarker.addStreamIndex(m_settings.m_streamIndex);
            updateIndexLabel();
        }

        applySettings(QStringList({"title", "rgbColor", "useReverseAPI",
			"reverseAPIAddress", "reverseAPIPort", "reverseAPIDeviceIndex",
			"reverseAPIChannelIndex", "streamIndex"}));
    }

    resetContextMenuType();
}

BFMDemodGUI::BFMDemodGUI(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSink *rxChannel, QWidget* parent) :
	ChannelGUI(parent),
	ui(new Ui::BFMDemodGUI),
	m_pluginAPI(pluginAPI),
	m_deviceUISet(deviceUISet),
	m_channelMarker(this),
    m_deviceCenterFrequency(0),
    m_basebandSampleRate(1),
	m_rdsTimerCount(0),
    m_radiotext_AB_flag(false),
	m_squelchOpen(false),
    m_audioSampleRate(-1),
	m_blendDialog(nullptr),
	m_scaDialog(nullptr),
	m_scaDialogIndex(-1),
	m_rate(625000)
{
	setAttribute(Qt::WA_DeleteOnClose, true);
	m_helpURL = "plugins/channelrx/demodbfm/readme.md";
    RollupContents *rollupContents = getRollupContents();
	ui->setupUi(rollupContents);
    setSizePolicy(rollupContents->sizePolicy());
    rollupContents->arrangeRollups();
	connect(rollupContents, SIGNAL(widgetRolled(QWidget*,bool)), this, SLOT(onWidgetRolled(QWidget*,bool)));

    ui->deltaFrequencyLabel->setText(QString("%1f").arg(QChar(0x94, 0x03)));
    ui->deltaFrequency->setColorMapper(ColorMapper(ColorMapper::GrayGold));
    ui->deltaFrequency->setValueRange(false, 8, -99999999, 99999999);
    ui->channelPowerMeter->setColorTheme(LevelMeterSignalDB::ColorGreenAndBlue);

    CRightClickEnabler *audioMuteRightClickEnabler = new CRightClickEnabler(ui->audioStereo);
    connect(audioMuteRightClickEnabler, SIGNAL(rightClick(const QPoint &)), this, SLOT(audioSelect(const QPoint &)));

    CRightClickEnabler *stereoBlendRightClickEnabler = new CRightClickEnabler(ui->stereoBlend);
    connect(stereoBlendRightClickEnabler, SIGNAL(rightClick(const QPoint &)), this, SLOT(blendOptions(const QPoint &)));

    // SCA section: one row per receiver with its switch, its audio, its measurements and its options
    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        QHBoxLayout *row = new QHBoxLayout();
        row->setSpacing(3);
        m_scaButton[i] = new ButtonSwitch(ui->scaContainer);
        m_scaButton[i]->setMinimumWidth(44);
        m_scaButton[i]->setToolTip("Decode the subcarrier or not");
        m_scaState[i] = -1;
        connect(m_scaButton[i], &ButtonSwitch::toggled, this, [this, i](bool checked) {
            m_settings.m_sca[i].m_subcarrier.m_enabled = checked;
            applySettings(QStringList({BFMDemodSettings::scaKey(i)}));
        });
        row->addWidget(m_scaButton[i]);

        m_scaMute[i] = new ButtonSwitch(ui->scaContainer);
        QIcon speaker;
        speaker.addFile(":/sound_on.png", QSize(), QIcon::Normal, QIcon::Off);
        speaker.addFile(":/sound_off.png", QSize(), QIcon::Normal, QIcon::On);
        m_scaMute[i]->setIcon(speaker);
        m_scaMute[i]->setToolTip("Left click: mute or not. Right click: audio output device.");
        connect(m_scaMute[i], &ButtonSwitch::toggled, this, [this, i](bool checked) {
            m_settings.m_sca[i].m_audioMute = checked;
            applySettings(QStringList({BFMDemodSettings::scaKey(i)}));
        });
        CRightClickEnabler *muteRightClickEnabler = new CRightClickEnabler(m_scaMute[i]);
        connect(muteRightClickEnabler, &CRightClickEnabler::rightClick, this, [this, i](const QPoint& p) { scaAudioSelect(i, p); });
        row->addWidget(m_scaMute[i]);

        m_scaInjection[i] = new QLabel(ui->scaContainer);
        m_scaInjection[i]->setMinimumWidth(50);
        m_scaInjection[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_scaInjection[i]->setToolTip("Injection of the subcarrier over the last second, in percent of a 75 kHz deviation");
        row->addWidget(m_scaInjection[i]);
        row->addStretch(1);

        QToolButton *options = new QToolButton(ui->scaContainer);
        options->setIcon(QIcon(":/gear.png"));
        options->setToolTip("Subcarrier frequency, deviation, audio bandwidth, de-emphasis and audio channel");
        connect(options, &QToolButton::clicked, this, [this, i, options]() { scaOptions(i, options->mapToGlobal(QPoint(0, options->height()))); });
        row->addWidget(options);
        ui->scaLayout->addLayout(row);
    }

    connect(this, SIGNAL(customContextMenuRequested(const QPoint &)), this, SLOT(onMenuDialogCalled(const QPoint &)));
    connect(getInputMessageQueue(), SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));

	m_bfmDemod = (BFMDemod*) rxChannel;
    m_spectrumVis = m_bfmDemod->getSpectrumVis();
	m_spectrumVis->setGLSpectrum(ui->glSpectrum);
	m_bfmDemod->setMessageQueueToGUI(getInputMessageQueue());

	ui->spectrumGUI->setBuddies(m_spectrumVis, ui->glSpectrum);

    ui->glSpectrum->setCenterFrequency(m_rate / 4);
	ui->glSpectrum->setSampleRate(m_rate / 2);

    SpectrumSettings spectrumSettings = m_spectrumVis->getSettings();
    spectrumSettings.m_displayWaterfall = false;
    spectrumSettings.m_displayMaxHold = false;
    spectrumSettings.m_ssb = true;
    SpectrumVis::MsgConfigureSpectrumVis *msg = SpectrumVis::MsgConfigureSpectrumVis::create(spectrumSettings, false);
    m_spectrumVis->getInputMessageQueue()->push(msg);

	connect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick()));

	m_channelMarker.blockSignals(true);
	m_channelMarker.setColor(m_settings.m_rgbColor);
	m_channelMarker.setBandwidth(12500);
	m_channelMarker.setCenterFrequency(0);
	m_channelMarker.setTitle("Broadcast FM Demod");
	m_channelMarker.blockSignals(false);
	m_channelMarker.setVisible(true); // activate signal on the last setting only

	setTitleColor(m_channelMarker.getColor());

	m_settings.setChannelMarker(&m_channelMarker);
	m_settings.setSpectrumGUI(ui->spectrumGUI);
	m_settings.setRollupState(&m_rollupState);

	m_deviceUISet->addChannelMarker(&m_channelMarker);

	connect(&m_channelMarker, SIGNAL(changedByCursor()), this, SLOT(channelMarkerChangedByCursor()));
    connect(&m_channelMarker, SIGNAL(highlightedByCursor()), this, SLOT(channelMarkerHighlightedByCursor()));

	ui->g00AltFrequenciesBox->setEnabled(false);
	ui->g14MappedFrequencies->setEnabled(false);
	ui->g14AltFrequencies->setEnabled(false);

#ifdef ANDROID
    // Currently a bit too wide for most Android screens
    ui->rdsContainer->setVisible(false);
#endif

	rdsUpdateFixedFields();
	rdsUpdate(true);
	displaySettings();
    makeUIConnections();
	applySettings(QStringList(), true);
    m_resizer.enableChildMouseTracking();
}

BFMDemodGUI::~BFMDemodGUI()
{
	delete ui;
}

void BFMDemodGUI::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void BFMDemodGUI::applySettings(const QStringList& channelSettingsKeys, bool force)
{
	if (m_doApplySettings)
	{
        BFMDemod::MsgConfigureBFMDemod* msgConfig = BFMDemod::MsgConfigureBFMDemod::create(channelSettingsKeys, m_settings, force);
        m_bfmDemod->getInputMessageQueue()->push(msgConfig);
	}
}

void BFMDemodGUI::displaySettings()
{
    m_channelMarker.blockSignals(true);
    m_channelMarker.setCenterFrequency(m_settings.m_inputFrequencyOffset);
    m_channelMarker.setBandwidth(m_settings.m_rfBandwidth);
    m_channelMarker.setTitle(m_settings.m_title);
    m_channelMarker.blockSignals(false);
    m_channelMarker.setColor(m_settings.m_rgbColor); // activate signal on the last setting only

    setTitleColor(m_settings.m_rgbColor);
    setWindowTitle(m_channelMarker.getTitle());
    setTitle(m_channelMarker.getTitle());

    blockApplySettings(true);

    ui->deltaFrequency->setValue(m_channelMarker.getCenterFrequency());

    ui->rfBW->setValue(BFMDemodSettings::getRFBWIndex(m_settings.m_rfBandwidth));
    ui->rfBWText->setText(QString("%1 kHz").arg(m_settings.m_rfBandwidth / 1000.0));

    ui->afBW->setValue(m_settings.m_afBandwidth/1000.0);
    ui->afBWText->setText(QString("%1 kHz").arg(m_settings.m_afBandwidth/1000.0));

	ui->deEmphasis->setCurrentIndex((int) m_settings.m_deEmphasis);

    ui->volume->setValue(m_settings.m_volume * 10.0);
    ui->volumeText->setText(QString("%1").arg(m_settings.m_volume, 0, 'f', 1));

    ui->squelch->setValue(m_settings.m_squelch);
    ui->squelchText->setText(QString("%1 dB").arg(m_settings.m_squelch));

	ui->audioMute->setChecked(m_settings.m_audioMute);
    ui->audioStereo->setChecked(m_settings.m_audioStereo);
    ui->lsbStereo->setChecked(m_settings.m_lsbStereo);
    ui->stereoBlend->setChecked(m_settings.m_stereoBlend);
    ui->showPilot->setChecked(m_settings.m_showPilot);
    ui->rds->setChecked(m_settings.m_rdsActive);

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        const BFMDemodSCASettings& sca = m_settings.m_sca[i];
        m_scaButton[i]->setChecked(sca.m_subcarrier.m_enabled);
        m_scaButton[i]->setText(scaLabel(sca.m_subcarrier.m_frequency));
        m_scaMute[i]->setChecked(sca.m_audioMute);
        m_scaState[i] = -1; // The next tick sets the colour
    }

    updateIndexLabel();

    getRollupContents()->restoreState(m_rollupState);
    updateAbsoluteCenterFrequency();
    blockApplySettings(false);
}

void BFMDemodGUI::leaveEvent(QEvent* event)
{
	m_channelMarker.setHighlighted(false);
    ChannelGUI::leaveEvent(event);
}

void BFMDemodGUI::enterEvent(EnterEventType* event)
{
	m_channelMarker.setHighlighted(true);
    ChannelGUI::enterEvent(event);
}

void BFMDemodGUI::blendOptions(const QPoint& p)
{
    BFMDemodBlendDialog dialog(m_settings, this);
    connect(&dialog, &BFMDemodBlendDialog::settingsChanged, this, [this](const QStringList& keys) {
        applySettings(keys);
    });
    dialog.move(p);
    new DialogPositioner(&dialog, false);
    m_blendDialog = &dialog;
    updateBlendDialog();
    dialog.exec();
    m_blendDialog = nullptr;
}

void BFMDemodGUI::updateBlendDialog()
{
    if (m_blendDialog) {
        m_blendDialog->setStatus(m_bfmDemod->getCNR(), m_bfmDemod->getStereoBlend(),
            m_bfmDemod->getCNRAvailable() && (m_bfmDemod->getCNR() >= 0.0));
    }
}

void BFMDemodGUI::scaOptions(int i, const QPoint& p)
{
    BFMDemodSCADialog dialog(m_settings, i, this);
    connect(&dialog, &BFMDemodSCADialog::settingsChanged, this, [this, i](const QStringList& keys) {
        m_scaButton[i]->setText(scaLabel(m_settings.m_sca[i].m_subcarrier.m_frequency));
        m_scaState[i] = -1;
        applySettings(keys);
    });
    dialog.move(p);
    new DialogPositioner(&dialog, false);
    m_scaDialog = &dialog;
    m_scaDialogIndex = i;
    updateSCAButtons();
    dialog.exec();
    m_scaDialog = nullptr;
    m_scaDialogIndex = -1;
}

// Button text: the subcarrier frequency in kHz, with a decimal only when it is not a whole number
QString BFMDemodGUI::scaLabel(float frequency)
{
    double kHz = frequency / 1000.0;
    return QString("%1k").arg(kHz, 0, 'f', std::fabs(kHz - std::round(kHz)) < 0.05 ? 0 : 1);
}

void BFMDemodGUI::scaAudioSelect(int i, const QPoint& p)
{
    BFMDemodSCASettings& sca = m_settings.m_sca[i];
    AudioSelectDialog audioSelect(DSPEngine::instance()->getAudioDeviceManager(), sca.m_audioDeviceName);
    audioSelect.move(p);
    new DialogPositioner(&audioSelect, false);
    audioSelect.exec();

    if (audioSelect.m_selected)
    {
        sca.m_audioDeviceName = audioSelect.m_audioDeviceName;
        applySettings(QStringList({BFMDemodSettings::scaKey(i)}));
    }
}

// SCA rows. While the channel is stopped the switches look like the other buttons. While it runs a switch is
// green when the receiver decodes and red when it cannot run.
void BFMDemodGUI::updateSCAButtons()
{
    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        BFMDemod::SCAStatus st = m_bfmDemod->getSCAStatus(i);
        const FMSubcarrierSettings& sca = m_settings.m_sca[i].m_subcarrier;
        int state = !sca.m_enabled ? 0 : !st.running ? 3 : !st.decoding ? 2 : 1;

        if (state != m_scaState[i])
        {
            static const QColor colors[4] = {
                QColor(), QColor(Qt::darkGreen), QColor(Qt::red), QColor()
            };

            static const char *states[4] = {
                "off",
                "decoding",
                "cannot decode: the device sample rate or the audio output sample rate is too low",
                "on, the channel is stopped"
            };

            if (colors[state].isValid()) {
                m_scaButton[i]->setColor(colors[state]);
            } else {
                m_scaButton[i]->resetColor();
            }

            m_scaButton[i]->setToolTip(QString("SCA %1 at %2 kHz: %3. Click to decode the subcarrier or not.")
                .arg(i + 1).arg(sca.m_frequency / 1000.0, 0, 'f', 1).arg(states[state]));
            m_scaState[i] = state;
        }

        m_scaInjection[i]->setText(state == 1 ? QString("%1 %").arg(st.injection, 0, 'f', 1) : QString("-"));

        if (m_scaDialog && (m_scaDialogIndex == i)) {
            m_scaDialog->setStatus(st.running, st.decoding, st.injection, st.offset, st.deviationRms);
        }
    }
}

void BFMDemodGUI::audioSelect(const QPoint& p)
{
    qDebug("BFMDemodGUI::audioSelect");
    AudioSelectDialog audioSelect(DSPEngine::instance()->getAudioDeviceManager(), m_settings.m_audioDeviceName);
    audioSelect.move(p);
    new DialogPositioner(&audioSelect, false);
    audioSelect.exec();

    if (audioSelect.m_selected)
    {
        m_settings.m_audioDeviceName = audioSelect.m_audioDeviceName;
        applySettings(QStringList({"audioDeviceName"}));
    }
}

void BFMDemodGUI::tick()
{
    double magsqAvg, magsqPeak;
    int nbMagsqSamples;
    m_bfmDemod->getMagSqLevels(magsqAvg, magsqPeak, nbMagsqSamples);
    Real powDbAvg = CalcDb::dbPower(magsqAvg);
    Real powDbPeak = CalcDb::dbPower(magsqPeak);

    ui->channelPowerMeter->levelChanged(
            (100.0f + powDbAvg) / 100.0f,
            (100.0f + powDbPeak) / 100.0f,
            nbMagsqSamples);

    ui->channelPower->setText(QString::number(powDbAvg, 'f', 1));

	Real pilotPowDb =  CalcDb::dbPower(m_bfmDemod->getPilotLevel());
    ui->pilotPower->setText(QString::number(pilotPowDb, 'f', 1));
    updateSCAButtons();

    int audioSampleRate = m_bfmDemod->getAudioSampleRate();
    bool squelchOpen = m_bfmDemod->getSquelchOpen();

    if ((audioSampleRate != m_audioSampleRate) || (squelchOpen != m_squelchOpen))
    {
        if (audioSampleRate < 0) {
            ui->audioMute->setStyleSheet("QToolButton { background-color : red; }");
        } else if (squelchOpen) {
            ui->audioMute->setStyleSheet("QToolButton { background-color : green; }");
        } else {
            ui->audioMute->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
        }

        m_audioSampleRate = audioSampleRate;
        m_squelchOpen = squelchOpen;
    }

    if (audioSampleRate < 0)
    {
        ui->audioStereo->setStyleSheet("QToolButton { background-color : red; }");
    }
    else
    {
        // green: full stereo, yellow: pilot locked, blending toward mono (low CNR), grey: no pilot
        if (ui->audioStereo->isChecked())
        {
            Real blend = m_bfmDemod->getStereoBlend();
            Real highBlend = m_bfmDemod->getHighBlend();

            if (!m_bfmDemod->getPilotLock()) {
                ui->audioStereo->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
            } else if ((blend < 0.99f) || (highBlend < 0.99f)) {
                ui->audioStereo->setStyleSheet("QToolButton { background-color : rgb(160,140,0); }");
            } else {
                ui->audioStereo->setStyleSheet("QToolButton { background-color : green; }");
            }
        }

        updateBlendDialog();

        if (m_settings.m_stereoBlend)
        {
            double cnr = m_bfmDemod->getCNR();
            QString cnrText = !m_bfmDemod->getCNRAvailable() ? QString("not measured at this RF bandwidth (full stereo)")
                : cnr < 0 ? QString("-") : QString("%1 dB").arg(cnr, 0, 'f', 1);
            ui->stereoBlend->setToolTip(QString("Stereo blend from the CNR (right click: options)\nCNR: %1\nStereo: %2 %, above 3 kHz %3 %\nSoft mute: %4 dB")
                .arg(cnrText)
                .arg(m_bfmDemod->getStereoBlend() * 100.0, 0, 'f', 0)
                .arg(m_bfmDemod->getHighBlend() * 100.0, 0, 'f', 0)
                .arg(m_bfmDemod->getSoftMuteDB(), 0, 'f', 1));
        }
    }

	if (ui->rds->isChecked() && (m_rdsTimerCount == 0))
	{
		rdsUpdate(false);
	}

	m_rdsTimerCount = (m_rdsTimerCount + 1) % 25;

	//qDebug() << "Pilot lock: " << m_bfmDemod->getPilotLock() << ":" << m_bfmDemod->getPilotLevel(); TODO: update a GUI item with status
}

void BFMDemodGUI::rdsUpdateFixedFields()
{
	RDSParser parser;

	if (!m_bfmDemod->copyRDSParser(parser)) {
		return;
	}

	ui->g00Label->setText(parser.rds_group_acronym_tags[0].c_str());
	ui->g01Label->setText(parser.rds_group_acronym_tags[1].c_str());
	ui->g02Label->setText(parser.rds_group_acronym_tags[2].c_str());
	ui->g03Label->setText(parser.rds_group_acronym_tags[3].c_str());
	ui->g04Label->setText(parser.rds_group_acronym_tags[4].c_str());
	//ui->g05Label->setText(parser.rds_group_acronym_tags[5].c_str());
	//ui->g06Label->setText(parser.rds_group_acronym_tags[6].c_str());
	//ui->g07Label->setText(parser.rds_group_acronym_tags[7].c_str());
	ui->g08Label->setText(parser.rds_group_acronym_tags[8].c_str());
	ui->g09Label->setText(parser.rds_group_acronym_tags[9].c_str());
	ui->g14Label->setText(parser.rds_group_acronym_tags[14].c_str());

	ui->g00CountLabel->setText(parser.rds_group_acronym_tags[0].c_str());
	ui->g01CountLabel->setText(parser.rds_group_acronym_tags[1].c_str());
	ui->g02CountLabel->setText(parser.rds_group_acronym_tags[2].c_str());
	ui->g03CountLabel->setText(parser.rds_group_acronym_tags[3].c_str());
	ui->g04CountLabel->setText(parser.rds_group_acronym_tags[4].c_str());
	ui->g05CountLabel->setText(parser.rds_group_acronym_tags[5].c_str());
	ui->g06CountLabel->setText(parser.rds_group_acronym_tags[6].c_str());
	ui->g07CountLabel->setText(parser.rds_group_acronym_tags[7].c_str());
	ui->g08CountLabel->setText(parser.rds_group_acronym_tags[8].c_str());
	ui->g09CountLabel->setText(parser.rds_group_acronym_tags[9].c_str());
	ui->g14CountLabel->setText(parser.rds_group_acronym_tags[14].c_str());
}

void BFMDemodGUI::rdsUpdate(bool force)
{
	if (m_bfmDemod->takeRDSStationChanged()) // another station: as the Clear button
	{
		on_clearData_clicked(false);
		return; // on_clearData_clicked updates
	}

	RDSParser parserCopy;

	if (!m_bfmDemod->copyRDSParser(parserCopy)) {
		return;
	}

	RDSParser *parser = &parserCopy;

	// Quality metrics
	ui->demodQText->setText(QString("%1 %").arg(m_bfmDemod->getDemodQua(), 0, 'f', 0));
	ui->decoderQText->setText(QString("%1 %").arg(m_bfmDemod->getDecoderQua(), 0, 'f', 0));
	Real accDb = CalcDb::dbPower(std::fabs(m_bfmDemod->getDemodAcc()));
	ui->accumText->setText(QString("%1 dB").arg(accDb, 0, 'f', 1));
	ui->fclkText->setText(QString("%1 Hz").arg(m_bfmDemod->getDemodFclk(), 0, 'f', 2));

	// last 50 blocks: green at most 2 lost, yellow up to 10, red more, grey no sync
	int corrected = m_bfmDemod->getDecoderCorrectedBlocks();
	int bad = m_bfmDemod->getDecoderBadBlocks();

	if (!m_bfmDemod->getDecoderSynced()) {
		ui->decoderQLabel->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	} else if (bad > 10) {
		ui->decoderQLabel->setStyleSheet("QLabel { background-color : rgb(170,40,40); }");
	} else if (bad > 2) {
		ui->decoderQLabel->setStyleSheet("QLabel { background-color : rgb(160,140,0); }");
	} else {
		ui->decoderQLabel->setStyleSheet("QLabel { background-color : green; }");
	}

	ui->decoderQLabel->setToolTip(QString("RDS blocks (last 50): %1 corrected, %2 bad\nBER %3 %")
		.arg(corrected).arg(bad).arg(m_bfmDemod->getDecoderBER() * 100.0, 0, 'f', 2));

	// PI group
	if (parser->m_pi_updated || force)
	{
		ui->piLabel->setStyleSheet("QLabel { background-color : green; }");
		ui->piCountText->setNum((int) parser->m_pi_count);
		QString pistring(str(boost::format("%04X") % parser->m_pi_program_identification).c_str());
		ui->piText->setText(pistring);

		if (parser->m_pi_traffic_program) {
			ui->piTPIndicator->setStyleSheet("QLabel { background-color : green; }");
		} else {
			ui->piTPIndicator->setStyleSheet("QLabel { background:rgb(79,79,79); }");
		}

		ui->piType->setText(QString(RDS::m_programmeTypes[parser->m_pi_program_type]));
		ui->piCoverage->setText(QString(parser->coverage_area_codes[parser->m_pi_area_coverage_index].c_str()));
	}
	else
	{
		ui->piLabel->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G0 group
	if (parser->m_g0_updated || force)
	{
		ui->g00Label->setStyleSheet("QLabel { background-color : green; }");
		ui->g00CountText->setNum((int) parser->m_g0_count);

		ui->g00ProgServiceName->setText(RDS::toQString(parser->m_g0_program_service_name_complete, 8));

		if (parser->m_g0_traffic_announcement) {
			ui->g00TrafficAnnouncement->setStyleSheet("QLabel { background-color : green; }");
		} else {
			ui->g00TrafficAnnouncement->setStyleSheet("QLabel { background:rgb(79,79,79); }");
		}

		ui->g00MusicSpeech->setText(QString((parser->m_g0_music_speech ? "Music" : "Speech")));
		ui->g00MonoStereo->setText(QString((parser->m_g0_mono_stereo ? "Stereo" : "Mono")));

		if (parser->m_g0_af_updated)
		{
			ui->g00AltFrequenciesBox->clear();

			for (std::set<double>::iterator it = parser->m_g0_alt_freq.begin(); it != parser->m_g0_alt_freq.end(); ++it)
			{
				if (*it > 76.0)
				{
					std::ostringstream os;
					os << std::fixed << std::showpoint << std::setprecision(2) << *it;
					ui->g00AltFrequenciesBox->addItem(QString(os.str().c_str()));
				}
			}

			ui->g00AltFrequenciesBox->setEnabled(ui->g00AltFrequenciesBox->count() > 0);
		}
	}
	else
	{
		ui->g00Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G1 group
	if (parser->m_g1_updated || force)
	{
		ui->g01Label->setStyleSheet("QLabel { background-color : green; }");
		ui->g01CountText->setNum((int) parser->m_g1_count);

		if ((parser->m_g1_country_page_index >= 0) && (parser->m_g1_country_index >= 0)) {
			ui->g01CountryCode->setText(QString((parser->pi_country_codes[parser->m_g1_country_page_index][parser->m_g1_country_index]).c_str()));
		}

		if (parser->m_g1_language_index >= 0) {
			ui->g01Language->setText(QString(parser->language_codes[parser->m_g1_language_index].c_str()));
		}

		if (parser->m_g1_pin_day) { // day 0: no PIN
			ui->g01DHM->setText(QString(str(boost::format("%id:%02i:%02i") % parser->m_g1_pin_day % parser->m_g1_pin_hour % parser->m_g1_pin_minute).c_str()));
		}
	}
	else
	{
		ui->g01Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G2 group
	if (parser->m_g2_updated || force)
	{
		ui->g02Label->setStyleSheet("QLabel { background-color : green; }");
		ui->g02CountText->setNum((int) parser->m_g2_count);
        bool radiotext_AB_flag = parser->m_radiotext_AB_flag;

        if (m_radiotext_AB_flag != radiotext_AB_flag)
        {
            QString oldText = ui->go2Text->text();
            ui->go2PrevText->setText(oldText);
        }

		ui->go2Text->setText(RDS::toQString(parser->m_g2_radiotext, 64, true).trimmed());
        m_radiotext_AB_flag = radiotext_AB_flag;
	}
	else
	{
		ui->g02Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G3 group
	if (parser->m_g3_updated || force)
	{
		ui->g03Label->setStyleSheet("QLabel { background-color : green; }");
		ui->g03CountText->setNum((int) parser->m_g3_count);
		std::string g3str = str(boost::format("%02X%c %04X %04X") % parser->m_g3_appGroup % (parser->m_g3_groupB ? 'B' : 'A') % parser->m_g3_message % parser->m_g3_aid);
		ui->g03Data->setText(QString(g3str.c_str()));
	}
	else
	{
		ui->g03Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G4 group
	if (parser->m_g4_updated || force)
	{
		ui->g04Label->setStyleSheet("QLabel { background-color : green; }");
		ui->g04CountText->setNum((int) parser->m_g4_count);
		std::string time = str(boost::format("%4i-%02i-%02i %02i:%02i (UTC%+.1fh)")\
			% (1900 + parser->m_g4_year) % parser->m_g4_month % parser->m_g4_day % parser->m_g4_hours % parser->m_g4_minutes % parser->m_g4_local_time_offset);
	    ui->g04Time->setText(QString(time.c_str()));
	}
	else
	{
		ui->g04Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G5 group
	if (parser->m_g5_updated || force)
	{
		ui->g05CountText->setNum((int) parser->m_g5_count);
	}

	// G6 group
	if (parser->m_g6_updated || force)
	{
		ui->g06CountText->setNum((int) parser->m_g6_count);
	}

	// G7 group
	if (parser->m_g7_updated || force)
	{
		ui->g07CountText->setNum((int) parser->m_g7_count);
	}

	// G8 group
	if (parser->m_g8_updated || force)
	{
		ui->g08Label->setStyleSheet("QLabel { background-color : green; }");
		ui->g08CountText->setNum((int) parser->m_g8_count);

		std::ostringstream os;
		os << (parser->m_g8_sign ? "-" : "+") << parser->m_g8_extent + 1;
		ui->g08Extent->setText(QString(os.str().c_str()));
		int event_line = RDSTMC::get_tmc_event_code_index(parser->m_g8_event, 1);
		ui->g08TMCEvent->setText(QString(RDSTMC::get_tmc_events(event_line, 1).c_str()));
		QString pistring(str(boost::format("%04X") % parser->m_g8_location).c_str());
		ui->g08Location->setText(pistring);

		if (parser->m_g8_label_index >= 0) {
			ui->g08Description->setText(QString(parser->label_descriptions[parser->m_g8_label_index].c_str()));
		}

		ui->g08Content->setNum(parser->m_g8_content);
	}
	else
	{
		ui->g08Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G9 group
	if (parser->m_g9_updated || force)
	{
		ui->g09Label->setStyleSheet("QLabel { background-color : green; }");
		ui->g09CountText->setNum((int) parser->m_g9_count);
		std::string g9str = str(boost::format("%02X %04X %04X %02X %04X") % parser->m_g9_varA % parser->m_g9_cA % parser->m_g9_dA % parser->m_g9_varB % parser->m_g9_dB);
		ui->g09Data->setText(QString(g9str.c_str()));
	}
	else
	{
		ui->g09Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
	}

	// G14 group
	if (parser->m_g14_updated || force)
	{
		ui->g14CountText->setNum((int) parser->m_g14_count);

		if (parser->m_g14_data_available)
		{
			ui->g14Label->setStyleSheet("QLabel { background-color : green; }");
			m_g14ComboIndex.clear();
			ui->g14ProgServiceNames->clear();

			RDSParser::psns_map_t::iterator it = parser->m_g14_program_service_names.begin();
			const RDSParser::psns_map_t::iterator itEnd = parser->m_g14_program_service_names.end();

			for (; it != itEnd; ++it)
			{
				m_g14ComboIndex.push_back(it->first);
				QString pistring(str(boost::format("%04X:%s") % it->first % it->second).c_str());
				ui->g14ProgServiceNames->addItem(pistring);
			}
		}
		else
		{
			ui->g14Label->setStyleSheet("QLabel { background:rgb(79,79,79); }");
		}
	}

	parser->clearUpdateFlags();
}

void BFMDemodGUI::changeFrequency(qint64 f)
{
	qint64 df = m_channelMarker.getCenterFrequency();
	qDebug() << "BFMDemodGUI::changeFrequency: " << f - df;
}

void BFMDemodGUI::makeUIConnections()
{
    QObject::connect(ui->deltaFrequency, &ValueDialZ::changed, this, &BFMDemodGUI::on_deltaFrequency_changed);
    QObject::connect(ui->rfBW, &QSlider::valueChanged, this, &BFMDemodGUI::on_rfBW_valueChanged);
    QObject::connect(ui->afBW, &QSlider::valueChanged, this, &BFMDemodGUI::on_afBW_valueChanged);
    QObject::connect(ui->deEmphasis, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BFMDemodGUI::on_deEmphasis_currentIndexChanged);
    QObject::connect(ui->volume, &QSlider::valueChanged, this, &BFMDemodGUI::on_volume_valueChanged);
    QObject::connect(ui->squelch, &QSlider::valueChanged, this, &BFMDemodGUI::on_squelch_valueChanged);
	QObject::connect(ui->audioMute, &QToolButton::toggled, this, &BFMDemodGUI::on_audioMute_toggled);
    QObject::connect(ui->audioStereo, &QToolButton::toggled, this, &BFMDemodGUI::on_audioStereo_toggled);
    QObject::connect(ui->lsbStereo, &ButtonSwitch::toggled, this, &BFMDemodGUI::on_lsbStereo_toggled);
    QObject::connect(ui->stereoBlend, &ButtonSwitch::toggled, this, &BFMDemodGUI::on_stereoBlend_toggled);
    QObject::connect(ui->showPilot, &ButtonSwitch::clicked, this, &BFMDemodGUI::on_showPilot_clicked);
    QObject::connect(ui->rds, &ButtonSwitch::clicked, this, &BFMDemodGUI::on_rds_clicked);
    QObject::connect(ui->clearData, &QPushButton::clicked, this, &BFMDemodGUI::on_clearData_clicked);
    QObject::connect(ui->go2ClearPrevText, &QPushButton::clicked, this, &BFMDemodGUI::on_go2ClearPrevText_clicked);
}

void BFMDemodGUI::updateAbsoluteCenterFrequency()
{
    setStatusFrequency(m_deviceCenterFrequency + m_settings.m_inputFrequencyOffset);
}
