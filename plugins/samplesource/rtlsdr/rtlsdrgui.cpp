///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014-2015 John Greb <hexameron@spam.no>                         //
// Copyright (C) 2015-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2021-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
// Copyright (C) 2021 Kacper MichajÅ‚ow <kasper93@gmail.com>                      //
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

#include <cmath>
#include <QDebug>
#include <QGroupBox>
#include <QFrame>
#include <QAbstractItemView>
#include <QHeaderView>
#include <QTableWidget>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QSlider>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QElapsedTimer>
#include <QEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QFile>
#include <QMessageBox>
#include <QFileDialog>

#include "rtlsdrgui.h"

#include "device/deviceapi.h"
#include "device/deviceuiset.h"

#include "ui_rtlsdrgui.h"
#include "gui/messagedialog.h"
#include "gui/colormapper.h"
#include "gui/glspectrum.h"
#include "mainspectrum/mainspectrumgui.h"
#include "gui/basicdevicesettingsdialog.h"
#include "gui/dialogpositioner.h"
#include "dsp/dspcommands.h"
#include "rtlsdrfields.h"
#include "rtlsdrvgain.h"

// Gain of each index, in dB, from the tuner's own measured step tables (the same numbers the
// driver uses). This is what makes a slider mean something: index 6 is a number of decibels,
// not an arbitrary notch.
static const float s_lnaGainDb[16] = {
    0.0f, 0.9f, 2.2f, 6.2f, 10.0f, 11.3f, 14.4f, 16.6f,
    19.2f, 22.3f, 24.9f, 26.3f, 28.2f, 28.7f, 32.2f, 33.5f
};
// Cumulative R820T driver slope table. The last mixer step is -0.8 dB, so index 15 really is
// 15.3 dB, below index 14's 16.1 dB (verified against the R820T gain measurements).
static const float s_mixGainDb[16] = {
    0.0f, 0.5f, 1.5f, 2.5f, 4.4f, 5.3f, 6.3f, 8.8f,
    10.5f, 11.5f, 12.3f, 13.9f, 15.2f, 15.8f, 16.1f, 15.3f
};
static const float s_vgaGainDb[16] = {
    -4.7f, -2.1f, 0.5f, 3.5f, 7.7f, 11.2f, 13.6f, 14.9f,
    16.3f, 19.5f, 23.1f, 26.5f, 30.0f, 33.7f, 37.2f, 40.8f
};

// The stock SDRangel Gain slider values map one-to-one to an (LNA index, MIX index) pair by
// the same interleaved step loop librtlsdr's r82xx_set_gain() uses, with the VGA fixed at
// code 8 (16.3 dB). Index tables are the per-step increments in tenths of dB.
static const int s_lnaGainSteps[16] = { 0, 9, 13, 40, 38, 13, 31, 22, 26, 31, 26, 14, 19, 5, 35, 13 };
static const int s_mixGainSteps[16] = { 0, 5, 10, 10, 19, 9, 10, 25, 17, 10, 8, 16, 13, 6, 3, -8 };

static void r82xxGainToIndices(int gainTenths, int *lnaIdx, int *mixIdx)
{
    int total = 0, li = 0, mi = 0;
    for (int i = 0; i < 15; i++)
    {
        if (total >= gainTenths) break;
        total += s_lnaGainSteps[++li];
        if (total >= gainTenths) break;
        total += s_mixGainSteps[++mi];
    }
    *lnaIdx = li;
    *mixIdx = mi;
}

static int rtlAgcFieldIndex(const char *key)
{
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        if (QString::fromLatin1(kRtl2832AgcFields[f].key) == QLatin1String(key)) return f;
    }
    return -1;
}

static int pinWordFromSettings(const QString &s)
{
    const QMap<QString, int> m = parseFieldString(s);
    if (!m.contains(QStringLiteral("if_agc_man_hi")) || !m.contains(QStringLiteral("if_agc_man_lo"))) {
        return 0;
    }
    int raw = ((m.value(QStringLiteral("if_agc_man_hi")) & 0x3f) << 8)
            | (m.value(QStringLiteral("if_agc_man_lo")) & 0xff);
    if (raw & 0x2000) raw -= 0x4000;
    return raw;
}

static QString pinWordString(const QString &s, int word)
{
    word = qBound(-8192, word, 8191);
    const int raw = word & 0x3fff;
    QString out = fieldStringSet(s, QStringLiteral("if_agc_man"), 1);
    out = fieldStringSet(out, QStringLiteral("if_agc_man_hi"), (raw >> 8) & 0x3f);
    out = fieldStringSet(out, QStringLiteral("if_agc_man_lo"), raw & 0xff);
    return out;
}

RTLSDRGui::RTLSDRGui(DeviceUISet *deviceUISet, QWidget* parent) :
	DeviceGUI(parent),
	ui(new Ui::RTLSDRGui),
	m_doApplySettings(true),
	m_forceSettings(true),
	m_settings(),
    m_sampleRateMode(true),
	m_sampleSource(nullptr)
{
    m_deviceUISet = deviceUISet;
    setAttribute(Qt::WA_DeleteOnClose, true);
    m_sampleSource = (RTLSDRInput*) m_deviceUISet->m_deviceAPI->getSampleSource();

    ui->setupUi(getContents());
    // Stock SDRangel pins the window size, but this panel has many sliders: the width is
    // resizable (min 360) so the sliders get the room; height follows the visible controls.
    {
        QWidget *host = getContents();
        QSizePolicy sp = host->sizePolicy();
        sp.setHorizontalPolicy(QSizePolicy::Expanding);
        sp.setVerticalPolicy(QSizePolicy::Fixed);
        host->setSizePolicy(sp);
        host->setMinimumSize(360, 240);
        host->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    }
    setupRegisterPanel();
    sizeToContents();
    getContents()->setStyleSheet("#RTLSDRGui { background-color: rgb(64, 64, 64); }");
    m_helpURL = "plugins/samplesource/rtlsdr/readme.md";
	ui->centerFrequency->setColorMapper(ColorMapper(ColorMapper::GrayGold));
	updateFrequencyLimits();

    ui->sampleRate->setColorMapper(ColorMapper(ColorMapper::GrayGreenYellow));

    ui->rfBW->setColorMapper(ColorMapper(ColorMapper::GrayYellow));
    ui->rfBW->setValueRange(4, 0, 10000);

    connect(this, SIGNAL(customContextMenuRequested(const QPoint &)), this, SLOT(openDeviceSettingsDialog(const QPoint &)));
	connect(&m_updateTimer, SIGNAL(timeout()), this, SLOT(updateHardware()));
	connect(deviceUISet->m_deviceAPI, &DeviceAPI::stateChanged, this, &RTLSDRGui::updateStatus);
	connect(&m_levelTimer, &QTimer::timeout, this, &RTLSDRGui::updateLevel);
	connect(&m_swAgcTimer, &QTimer::timeout, this, &RTLSDRGui::updateSwAgcReadback);
	m_levelTimer.start(500);
	m_swAgcTimer.start(50);
	// Progress polling while the auto-gain sweep is running: fast enough to show each step.
	m_autoTimer.setTimerType(Qt::PreciseTimer);
	m_autoTimer.setInterval(50);
	connect(&m_autoTimer, &QTimer::timeout, this, [this]() {
		if (!m_sampleSource) {
			m_autoTimer.stop();
			return;
		}
		updateRegisterReadback();
		if (!m_sampleSource->isDeRunning() && !m_deRequested) {
			m_autoTimer.stop();
		} else if (m_deRequested && !m_sampleSource->isDeRunning()
		           && !m_sampleSource->deRan() && m_sampleSource->getDeProgress() == 0
		           && m_autoClock.elapsed() > 2000) {
			// The sweep never started (device stopped or no thread): give up quietly.
			// Progress must still be zero: a sweep that has run takes longer than 2 s on weak
			// signals, and deStop briefly clears running before setting deRan.
			m_deRequested = false;
			if (m_autoButton) { m_autoButton->setText(tr("A")); }
			m_autoTimer.stop();
			updateRegisterReadback();
		}
	});
	updateStatus();

	displaySettings();
    makeUIConnections();
    m_resizer.enableChildMouseTracking();

	m_gains = m_sampleSource->getGains();
	displayGains();

    rtlsdr_tuner tunerType = m_sampleSource->getTunerType();
    // Disable widgets not relevant for this tuner
    bool offsetTuningEnabled = (tunerType != RTLSDR_TUNER_R820T) && (tunerType != RTLSDR_TUNER_R828D);
    if (!offsetTuningEnabled) {
        ui->offsetTuning->setEnabled(false);
    }
    ui->tunerType->setText("Tuner: " + m_sampleSource->getTunerName());

	connect(&m_inputMessageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()), Qt::QueuedConnection);
    m_sampleSource->setMessageQueueToGUI(&m_inputMessageQueue);
}

RTLSDRGui::~RTLSDRGui()
{
    qDebug("RTLSDRGui::~RTLSDRGui");
	delete ui;
    qDebug("RTLSDRGui::~RTLSDRGui: end");
}

void RTLSDRGui::resetToDefaults()
{
	m_settings.resetToDefaults();
	displaySettings();
    m_forceSettings = true;
	sendSettings();
}

void RTLSDRGui::on_dcOffset_toggled(bool checked)
{
	m_settings.m_dcBlock = checked;
    m_settingsKeys.append("dcBlock");
	sendSettings();
}

void RTLSDRGui::on_iqImbalance_toggled(bool checked)
{
	m_settings.m_iqImbalance = checked;
    m_settingsKeys.append("iqImbalance");
	sendSettings();
}

QByteArray RTLSDRGui::serialize() const
{
    return m_settings.serialize();
}

bool RTLSDRGui::deserialize(const QByteArray& data)
{
    if(m_settings.deserialize(data))
    {
        displayGains();
        displaySettings();
        m_forceSettings = true;
        sendSettings();
        return true;
    }
    else
    {
        resetToDefaults();
        return false;
    }
}

bool RTLSDRGui::handleMessage(const Message& message)
{
	if (RTLSDRInput::MsgConfigureRTLSDR::match(message))
	{
        auto& cfg = (const RTLSDRInput::MsgConfigureRTLSDR&) message;

        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }

        blockApplySettings(true);
        displayGains();
        displaySettings();
        blockApplySettings(false);
        return true;
	}
	else if (RTLSDRInput::MsgStartStop::match(message))
    {
        auto& notif = (const RTLSDRInput::MsgStartStop&) message;
        blockApplySettings(true);
        ui->startStop->setChecked(notif.getStartStop());
        blockApplySettings(false);

        return true;
    }
	else
	{
		return false;
	}
}

void RTLSDRGui::handleInputMessages()
{
    Message* message;

    while ((message = m_inputMessageQueue.pop()) != nullptr)
    {
        qDebug("RTLSDRGui::handleInputMessages: message: %s", message->getIdentifier());

        if (DSPSignalNotification::match(*message))
        {
            auto* notif = (const DSPSignalNotification*) message;
            m_sampleRate = notif->getSampleRate();
            m_deviceCenterFrequency = notif->getCenterFrequency();
            qDebug("RTLSDRGui::handleInputMessages: DSPSignalNotification: SampleRate:%d, CenterFrequency:%llu", notif->getSampleRate(), notif->getCenterFrequency());
            updateSampleRateAndFrequency();

            delete message;
        }
        else
        {
            if (!handleMessage(*message))
            {
                qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
            }
            delete message;
        }
    }
}

void RTLSDRGui::updateSampleRateAndFrequency()
{
    m_deviceUISet->getSpectrum()->setSampleRate(m_sampleRate);
    m_deviceUISet->getSpectrum()->setCenterFrequency(m_deviceCenterFrequency);
    displaySampleRate();
}

void RTLSDRGui::updateFrequencyLimits()
{
    // values in kHz
    qint64 deltaFrequency = m_settings.m_transverterMode ? m_settings.m_transverterDeltaFrequency/1000 : 0;
    qint64 minLimit = (m_settings.m_noModMode ? RTLSDRInput::frequencyLowRangeMin : m_sampleSource->getFrequencyHighRangeMin()) + deltaFrequency;
    qint64 maxLimit = (m_settings.m_noModMode ? RTLSDRInput::frequencyLowRangeMax : RTLSDRInput::frequencyHighRangeMax) + deltaFrequency;

    if (m_settings.m_transverterMode)
    {
        minLimit = minLimit < 0 ? 0 : minLimit > 999999999 ? 999999999 : minLimit;
        maxLimit = maxLimit < 0 ? 0 : maxLimit > 999999999 ? 999999999 : maxLimit;
        ui->centerFrequency->setValueRange(9, minLimit, maxLimit);
    }
    else
    {
        minLimit = minLimit < 0 ? 0 : minLimit > 9999999 ? 9999999 : minLimit;
        maxLimit = maxLimit < 0 ? 0 : maxLimit > 9999999 ? 9999999 : maxLimit;
        ui->centerFrequency->setValueRange(7, minLimit, maxLimit);
    }
    qDebug("RTLSDRGui::updateFrequencyLimits: delta: %lld min: %lld max: %lld", deltaFrequency, minLimit, maxLimit);
}

// 94 gain states from minimum (0,0,0 = -4.7 dB) to maximum (15,14,15 = 90.4 dB) chosen from
// the calibrated LNA/MIX/VGA gain space so every slider step is as close to 1.0 dB as the
// hardware levels allow (steps 0.7-1.3 dB, mostly 1.0 dB; no jumps). Each entry is
// {LNA, MIX, VGA}; stage moves are at most 3 index units and may include a back-step on a
// smaller-step stage while a larger-step stage advances.
static const unsigned char kGainPath[][3] = {
    {0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {1, 0, 1}, {2, 0, 1}, {1, 0, 2}, {2, 0, 2}, {0, 0, 3},
    {1, 0, 3}, {2, 0, 3}, {3, 0, 2}, {4, 0, 1}, {5, 0, 1}, {6, 1, 0}, {6, 2, 0}, {6, 3, 0},
    {7, 2, 0}, {7, 0, 1}, {6, 1, 2}, {6, 2, 2}, {6, 3, 2}, {6, 1, 3}, {6, 2, 3}, {6, 3, 3},
    {7, 4, 2}, {8, 3, 2}, {8, 1, 3}, {8, 2, 3}, {8, 3, 3}, {9, 1, 3}, {9, 2, 3}, {11, 2, 2},
    {12, 1, 2}, {12, 2, 2}, {12, 3, 2}, {12, 1, 3}, {12, 2, 3}, {12, 3, 3}, {14, 3, 2}, {14, 1, 3},
    {13, 1, 4}, {13, 2, 4}, {11, 2, 5}, {12, 1, 5}, {12, 2, 5}, {12, 0, 6}, {13, 1, 6}, {12, 1, 7},
    {12, 2, 7}, {11, 4, 7}, {11, 5, 7}, {11, 6, 7}, {12, 5, 7}, {12, 6, 7}, {13, 5, 8}, {13, 6, 8},
    {13, 7, 7}, {14, 6, 7}, {13, 6, 9}, {13, 8, 8}, {13, 9, 8}, {14, 8, 7}, {14, 9, 7}, {13, 9, 9},
    {13, 7, 10}, {12, 8, 10}, {12, 9, 10}, {12, 10, 10}, {11, 12, 10}, {13, 11, 10}, {11, 11, 11}, {11, 9, 12},
    {12, 8, 12}, {12, 9, 12}, {12, 10, 12}, {11, 12, 12}, {13, 11, 12}, {14, 9, 12}, {13, 10, 13}, {11, 10, 14},
    {12, 9, 14}, {12, 10, 14}, {11, 9, 15}, {12, 8, 15}, {12, 9, 15}, {12, 10, 15}, {11, 12, 15}, {13, 11, 15},
    {15, 11, 14}, {15, 9, 15}, {14, 11, 15}, {14, 12, 15}, {14, 14, 15}, {15, 14, 15}
};
static const int kGainPathCount = 94;

static void r82xxStaircaseState(int pos, int *lna, int *mix, int *vga)
{
    pos = qBound(0, pos, kGainPathCount - 1);
    *lna = kGainPath[pos][0];
    *mix = kGainPath[pos][1];
    *vga = kGainPath[pos][2];
}

static int r82xxNearestStaircasePos(int lna, int mix, int vga)
{
    int bestPos = 0;
    int bestDist = 1000000;
    for (int p = 0; p < kGainPathCount; p++) {
        const int d = abs(kGainPath[p][0] - lna) + abs(kGainPath[p][1] - mix)
                    + abs(kGainPath[p][2] - vga);
        if (d < bestDist) {
            bestDist = d;
            bestPos = p;
        }
    }
    return bestPos;
}

void RTLSDRGui::displayGains()
{
    if (!m_gains.empty())
    {
        const int lna = m_settings.m_lnaGain & 0x0f;
        const int mix = m_settings.m_mixGain & 0x0f;
        const int vga = m_settings.m_vgaCode & 0x0f;
        const int pos = r82xxNearestStaircasePos(lna, mix, vga);
        const int gainTenths = qRound((s_lnaGainDb[lna] + s_mixGainDb[mix]
                                     + s_vgaGainDb[vga]) * 10.0f);

        const QSignalBlocker b(ui->gain);
        ui->gainText->setText(tr("%1.%2").arg(gainTenths / 10).arg(abs(gainTenths % 10)));
        ui->gain->setMaximum(kGainPathCount - 1);
        ui->gain->setEnabled(true);
        ui->gain->setValue(pos);
    }
    else
    {
        ui->gain->setMaximum(0);
        ui->gain->setEnabled(false);
        ui->gain->setValue(0);
    }
}

void RTLSDRGui::displaySampleRate()
{
    ui->sampleRate->blockSignals(true);
    displayFcTooltip();

    if (m_sampleRateMode)
    {
        ui->sampleRateMode->setStyleSheet("QToolButton { background:rgb(60,60,60); }");
        ui->sampleRateMode->setText("SR");

        if (m_settings.m_lowSampleRate) {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateLowRangeMin, RTLSDRInput::sampleRateLowRangeMax);
        } else {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateHighRangeMin, RTLSDRInput::sampleRateHighRangeMax);
        }

        ui->sampleRate->setValue(m_settings.m_devSampleRate);
        ui->sampleRate->setToolTip("Device to host sample rate (S/s)");
        ui->deviceRateText->setToolTip("Baseband sample rate (S/s)");
        uint32_t basebandSampleRate = m_settings.m_devSampleRate/(1<<m_settings.m_log2Decim);
        ui->deviceRateText->setText(tr("%1k").arg(QString::number((float) basebandSampleRate / 1000.0f, 'g', 5)));
    }
    else
    {
        ui->sampleRateMode->setStyleSheet("QToolButton { background:rgb(50,50,50); }");
        ui->sampleRateMode->setText("BB");

        if (m_settings.m_lowSampleRate) {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateLowRangeMin/(1<<m_settings.m_log2Decim), RTLSDRInput::sampleRateLowRangeMax/(1<<m_settings.m_log2Decim));
        } else {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateHighRangeMin/(1<<m_settings.m_log2Decim), RTLSDRInput::sampleRateHighRangeMax/(1<<m_settings.m_log2Decim));
        }

        ui->sampleRate->setValue(m_settings.m_devSampleRate/(1<<m_settings.m_log2Decim));
        ui->sampleRate->setToolTip("Baseband sample rate (S/s)");
        ui->deviceRateText->setToolTip("Device to host sample rate (S/s)");
        ui->deviceRateText->setText(tr("%1k").arg(QString::number((float) m_settings.m_devSampleRate / 1000.0f, 'g', 5)));
    }

    ui->sampleRate->blockSignals(false);
}

void RTLSDRGui::displayFcTooltip()
{
    int32_t fShift = DeviceSampleSource::calculateFrequencyShift(
        m_settings.m_log2Decim,
        (DeviceSampleSource::fcPos_t) m_settings.m_fcPos,
        m_settings.m_devSampleRate,
        DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD
    );
    ui->fcPos->setToolTip(tr("Relative position of device center frequency: %1 kHz").arg(QString::number((float) fShift / 1000.0f, 'g', 5)));
}

void RTLSDRGui::displaySettings()
{
    setTitle(m_settings.m_title);
    getDeviceUISet()->m_mainSpectrumGUI->setTitle(m_settings.m_title);
    ui->transverter->setDeltaFrequency(m_settings.m_transverterDeltaFrequency);
    ui->transverter->setDeltaFrequencyActive(m_settings.m_transverterMode);
    ui->transverter->setIQOrder(m_settings.m_iqOrder);
    updateFrequencyLimits();
	ui->centerFrequency->setValue(m_settings.m_centerFrequency / 1000);
	displaySampleRate();
	ui->rfBW->setValue(m_settings.m_rfBandwidth / 1000);
	ui->dcOffset->setChecked(m_settings.m_dcBlock);
	ui->iqImbalance->setChecked(m_settings.m_iqImbalance);
	ui->ppm->setValue(m_settings.m_loPpmCorrection);
	ui->ppmText->setText(tr("%1").arg(m_settings.m_loPpmCorrection));
	ui->decim->setCurrentIndex(m_settings.m_log2Decim);
	ui->fcPos->setCurrentIndex((int) m_settings.m_fcPos);
	ui->checkBox->setChecked(m_settings.m_noModMode);
	// Stock Normal-view AGC checkbox reflects the tuner's hardware AGC loops: LNA AGC and
	// MIX AGC both on. Software AGC is deliberately not touched by it.
	{
		const QSignalBlocker b(ui->agc);
		ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode);
	}
	if (m_cAgcExt) {
		const QSignalBlocker b(m_cAgcExt);
		m_cAgcExt->setChecked(m_settings.m_agc);
	}
	ui->lowSampleRate->setChecked(m_settings.m_lowSampleRate);
	ui->offsetTuning->setChecked(m_settings.m_offsetTuning);
	ui->biasT->setChecked(m_settings.m_biasTee);
    displayReplayLength();
    displayReplayOffset();
    displayReplayStep();
    ui->replayLoop->setChecked(m_settings.m_replayLoop);
    if (m_wideToggle) {
        const QSignalBlocker b(m_wideToggle);
        m_wideToggle->setChecked(m_settings.m_showControls == RTLSDRSettings::SHOW_WIDE);
    }
    applyShowControls();
}

void RTLSDRGui::sendSettings()
{
	if (!m_updateTimer.isActive()) {
		m_updateTimer.start(100);
	}
}

void RTLSDRGui::on_centerFrequency_changed(quint64 value)
{
	m_settings.m_centerFrequency = value * 1000;
    m_settingsKeys.append("centerFrequency");
	sendSettings();
}

void RTLSDRGui::on_decim_currentIndexChanged(int index)
{
	if ((index <0) || (index > 6)) {
		return;
	}

	m_settings.m_log2Decim = index;
    displaySampleRate();

    if (m_sampleRateMode) {
        m_settings.m_devSampleRate = (int) ui->sampleRate->getValueNew();
    } else {
        m_settings.m_devSampleRate = (int) ui->sampleRate->getValueNew() * (1 << m_settings.m_log2Decim);
    }

    m_settingsKeys.append("log2Decim");
    m_settingsKeys.append("devSampleRate");
	sendSettings();
}

void RTLSDRGui::on_fcPos_currentIndexChanged(int index)
{
    m_settings.m_fcPos = (RTLSDRSettings::fcPos_t) (index < 0 ? 0 : index > 2 ? 2 : index);
    displayFcTooltip();
    m_settingsKeys.append("fcPos");
    sendSettings();
}

void RTLSDRGui::on_ppm_valueChanged(int value)
{
	if ((value > 200) || (value < -200)) {
		return;
	}

	ui->ppmText->setText(tr("%1").arg(value));
	m_settings.m_loPpmCorrection = value;
    m_settingsKeys.append("loPpmCorrection");

	sendSettings();
}

void RTLSDRGui::applyGainStaircase(int pos)
{
    int lna = 0, mix = 0, vga = 0;
    r82xxStaircaseState(pos, &lna, &mix, &vga);
    {
        const QSignalBlocker b1(m_sLnaGain);
        const QSignalBlocker b2(m_sMixGain);
        const QSignalBlocker b3(m_sVgaCode);
        const QSignalBlocker b4(m_cLnaMode);
        const QSignalBlocker b5(m_cMixMode);
        const QSignalBlocker b6(m_cVgaMode);
        const QSignalBlocker b7(ui->agc);
        if (m_sLnaGain) m_sLnaGain->setValue(lna);
        if (m_sMixGain) m_sMixGain->setValue(mix);
        if (m_sVgaCode) m_sVgaCode->setValue(vga);
        if (m_cLnaMode) m_cLnaMode->setChecked(false);
        if (m_cMixMode) m_cMixMode->setChecked(false);
        if (m_cVgaMode) m_cVgaMode->setChecked(false);
        if (ui->agc) ui->agc->setChecked(false);
    }
    const int totalTenths = qRound((s_lnaGainDb[lna] + s_mixGainDb[mix] + s_vgaGainDb[vga]) * 10.0f);
    ui->gainText->setText(tr("%1.%2").arg(totalTenths / 10).arg(abs(totalTenths % 10)));
    m_settings.m_gain = totalTenths;
    m_settings.m_lnaGain = lna;
    m_settings.m_lnaGainMode = true;    // manual
    m_settings.m_mixGain = mix;
    m_settings.m_mixGainMode = false;   // manual
    m_settings.m_vgaCode = vga;
    m_settings.m_vgaMode = false;       // VGA pin off
    m_regEditHold.restart();
    m_settingsKeys.append("gain");
    m_settingsKeys.append("lnaGain");
    m_settingsKeys.append("lnaGainMode");
    m_settingsKeys.append("mixGain");
    m_settingsKeys.append("mixGainMode");
    m_settingsKeys.append("vgaCode");
    m_settingsKeys.append("vgaMode");
    sendSettings();
}

void RTLSDRGui::on_gain_valueChanged(int value)
{
    if (value < 0 || value >= kGainPathCount) {
        return;
    }
    applyGainStaircase(value);
}


void RTLSDRGui::on_startStop_toggled(bool checked)
{
    if (m_doApplySettings)
    {
        RTLSDRInput::MsgStartStop *message = RTLSDRInput::MsgStartStop::create(checked);
        m_sampleSource->getInputMessageQueue()->push(message);
    }
}

void RTLSDRGui::on_transverter_clicked()
{
    m_settings.m_transverterMode = ui->transverter->getDeltaFrequencyAcive();
    m_settings.m_transverterDeltaFrequency = ui->transverter->getDeltaFrequency();
    m_settings.m_iqOrder = ui->transverter->getIQOrder();
    qDebug("RTLSDRGui::on_transverter_clicked: %lld Hz %s", m_settings.m_transverterDeltaFrequency, m_settings.m_transverterMode ? "on" : "off");
    updateFrequencyLimits();
    m_settings.m_centerFrequency = ui->centerFrequency->getValueNew()*1000;
    m_settingsKeys.append("transverterMode");
    m_settingsKeys.append("transverterDeltaFrequency");
    m_settingsKeys.append("iqOrder");
    m_settingsKeys.append("centerFrequency");
    sendSettings();
}

void RTLSDRGui::on_sampleRateMode_toggled(bool checked)
{
    m_sampleRateMode = checked;
    displaySampleRate();
}

void RTLSDRGui::on_biasT_stateChanged(int state)
{
	m_settings.m_biasTee = (state == Qt::Checked);
    m_settingsKeys.append("biasTee");
	sendSettings();
}

void RTLSDRGui::updateHardware()
{
    if (m_doApplySettings)
    {
        RTLSDRInput::MsgConfigureRTLSDR* message = RTLSDRInput::MsgConfigureRTLSDR::create(m_settings, m_settingsKeys, m_forceSettings);
        m_sampleSource->getInputMessageQueue()->push(message);
        m_forceSettings = false;
        m_settingsKeys.clear();
        m_updateTimer.stop();
    }
}

void RTLSDRGui::updateStatus()
{
    int state = m_deviceUISet->m_deviceAPI->state();

    switch(state)
    {
        case DeviceAPI::StNotStarted:
            ui->startStop->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
            break;
        case DeviceAPI::StIdle:
            ui->startStop->setStyleSheet("QToolButton { background-color : blue; }");
            break;
        case DeviceAPI::StRunning:
            ui->startStop->setStyleSheet("QToolButton { background-color : green; }");
            break;
        case DeviceAPI::StError:
            ui->startStop->setStyleSheet("QToolButton { background-color : red; }");
            MessageDialog::information(this, tr("Message"), m_deviceUISet->m_deviceAPI->errorMessage());
            break;
        default:
            break;
    }
}

void RTLSDRGui::updateLevel()
{
    updateRegisterReadback();

    const int state = m_deviceUISet->m_deviceAPI->state();

    // StReady is a running engine that has not yet been started from the API/UI; the samples
    // are flowing in both cases, so both are worth showing a level for
    if ((state != DeviceAPI::StRunning) && (state != DeviceAPI::StReady)) {
        if (m_levelTable) {
            const QColor normalColor(225, 225, 225);
            const QColor mutedColor(170, 170, 170);
            auto resetCell = [&](int row, int col, const QString &text, const QColor &color) {
                QTableWidgetItem *it = m_levelTable->item(row, col);
                if (!it) return;
                it->setText(text);
                it->setForeground(QBrush(color));
                QFont f = it->font();
                f.setBold(false);
                it->setFont(f);
            };
            resetCell(0, 1, QStringLiteral("--"), normalColor);
            resetCell(0, 2, QStringLiteral("--"), normalColor);
            resetCell(0, 3, QStringLiteral("--"), normalColor);
            resetCell(1, 1, QStringLiteral("--"), normalColor);
            resetCell(1, 2, QStringLiteral("--"), normalColor);
            resetCell(1, 3, QStringLiteral("--"), normalColor);
        }
        return;
    }

    const float peak = m_sampleSource->getPeakDbfs();
    const float rms = m_sampleSource->getRmsDbfs();
    const float clip = m_sampleSource->getClipPercent();
    const bool overload = clip >= 0.1f;

    if (m_levelTable) {
        const QColor normalColor(225, 225, 225);
        const QColor warnColor(255, 90, 90);
        auto setCell = [&](int row, int col, const QString &text, bool warning) {
            QTableWidgetItem *it = m_levelTable->item(row, col);
            if (!it) return;
            it->setText(text);
            it->setForeground(QBrush(warning ? warnColor : normalColor));
            QFont f = it->font();
            f.setBold(warning);
            it->setFont(f);
        };

        setCell(0, 1, QString::number(peak, 'f', 1), false);
        setCell(0, 2, QString::number(rms, 'f', 1), false);
        setCell(0, 3, QString::number(clip, 'f', 2), overload);

        const float latchedPeak = m_sampleSource->getLatchedPeakDbfs();
        const float latchedRms = m_sampleSource->getLatchedRmsDbfs();
        const float latchedClip = m_sampleSource->getLatchedClipPercent();
        setCell(1, 1, QString::number(latchedPeak, 'f', 1), latchedPeak >= -0.5f);
        setCell(1, 2, QString::number(latchedRms, 'f', 1), false);
        setCell(1, 3, QString::number(latchedClip, 'f', 2), latchedClip > 0.0f);
    }
}

void RTLSDRGui::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void RTLSDRGui::on_checkBox_stateChanged(int state)
{
	if (state == Qt::Checked)
	{
        ui->offsetTuning->setEnabled(false);
        m_settings.m_noModMode = true;
	    updateFrequencyLimits();
		ui->centerFrequency->setValue(7000);
		m_settings.m_centerFrequency = 7000 * 1000;
	}
	else
	{
        ui->offsetTuning->setEnabled(true);
        m_settings.m_noModMode = false;
	    updateFrequencyLimits();
		ui->centerFrequency->setValue(435000);
		m_settings.m_centerFrequency = 435000 * 1000;
	}

    m_settingsKeys.append("noModMode");
    m_settingsKeys.append("centerFrequency");
	sendSettings();
}

void RTLSDRGui::on_agc_stateChanged(int state)
{
    // The stock Normal-view "AGC" checkbox switches the tuner's own hardware AGC loops:
    // LNA AGC (R05[4] = 0) and MIX AGC (R07[4] = 1) together. Software AGC and RTL2832U DAGC
    // are independent and not touched here.
    const bool on = (state == Qt::Checked);
    m_settings.m_lnaGainMode = !on;   // bit 4 = 1 means manual
    m_settings.m_mixGainMode = on;    // bit 4 = 1 means AGC
    if (m_cLnaMode) {
        const QSignalBlocker b(m_cLnaMode);
        m_cLnaMode->setChecked(on);
    }
    if (m_cMixMode) {
        const QSignalBlocker b(m_cMixMode);
        m_cMixMode->setChecked(on);
    }
    m_settingsKeys.append("lnaGainMode");
    m_settingsKeys.append("mixGainMode");
    sendSettings();
}

void RTLSDRGui::on_sampleRate_changed(quint64 value)
{
    if (m_sampleRateMode) {
        m_settings.m_devSampleRate = (int) value;
    } else {
        m_settings.m_devSampleRate = (int) (value * (1 << m_settings.m_log2Decim));
    }

    displayFcTooltip();
    m_settingsKeys.append("devSampleRate");
    sendSettings();
}

void RTLSDRGui::on_offsetTuning_toggled(bool checked)
{
    m_settings.m_offsetTuning = checked;
    m_settingsKeys.append("offsetTuning");
    sendSettings();
}

void RTLSDRGui::on_rfBW_changed(quint64 value)
{
    m_settings.m_rfBandwidth = (quint32) (value * 1000);
    m_settingsKeys.append("rfBandwidth");
    sendSettings();
}

void RTLSDRGui::on_lowSampleRate_toggled(bool checked)
{
    m_settings.m_lowSampleRate = checked;

    displaySampleRate();

    if (m_sampleRateMode) {
        m_settings.m_devSampleRate = (int) ui->sampleRate->getValueNew();
    } else {
        m_settings.m_devSampleRate = (int) (ui->sampleRate->getValueNew() * (1 << m_settings.m_log2Decim));
    }

    qDebug("RTLSDRGui::on_lowSampleRate_toggled: %d S/s", m_settings.m_devSampleRate);

    m_settingsKeys.append("lowSampleRate");
    m_settingsKeys.append("devSampleRate");
    sendSettings();
}

void RTLSDRGui::openDeviceSettingsDialog(const QPoint& p)
{
    if (m_contextMenuType == ContextMenuDeviceSettings)
    {
        BasicDeviceSettingsDialog dialog(this);
        dialog.setReplayBytesPerSecond(m_settings.m_devSampleRate * 2);
        dialog.setReplayLength(m_settings.m_replayLength);
        dialog.setReplayStep(m_settings.m_replayStep);
        dialog.setUseReverseAPI(m_settings.m_useReverseAPI);
        dialog.setReverseAPIAddress(m_settings.m_reverseAPIAddress);
        dialog.setReverseAPIPort(m_settings.m_reverseAPIPort);
        dialog.setReverseAPIDeviceIndex(m_settings.m_reverseAPIDeviceIndex);
        dialog.setDefaultTitle(getDefaultTitle());
        dialog.setTitle(m_settings.m_title);

        dialog.move(p);
        new DialogPositioner(&dialog, false);
        dialog.exec();

        if (dialog.result() == QDialog::Accepted)
        {
            m_settings.m_useReverseAPI = dialog.useReverseAPI();
            m_settings.m_reverseAPIAddress = dialog.getReverseAPIAddress();
            m_settings.m_reverseAPIPort = dialog.getReverseAPIPort();
            m_settings.m_reverseAPIDeviceIndex = dialog.getReverseAPIDeviceIndex();
            m_settings.m_replayLength = dialog.getReplayLength();
            m_settings.m_replayStep = dialog.getReplayStep();
            m_settings.m_title = dialog.getTitle();
            setTitle(m_settings.m_title);
            getDeviceUISet()->m_mainSpectrumGUI->setTitle(m_settings.m_title);
            displayReplayLength();
            displayReplayOffset();
            displayReplayStep();
            m_settingsKeys.append("useReverseAPI");
            m_settingsKeys.append("reverseAPIAddress");
            m_settingsKeys.append("reverseAPIPort");
            m_settingsKeys.append("reverseAPIDeviceIndex");
            m_settingsKeys.append("replayLength");
            m_settingsKeys.append("replayStep");
            m_settingsKeys.append("title");

            sendSettings();
        }
    }

    resetContextMenuType();
}

void RTLSDRGui::displayReplayLength()
{
    bool replayEnabled = m_settings.m_replayLength > 0.0f;
    if (!replayEnabled) {
        ui->replayOffset->setMaximum(0);
    } else {
        ui->replayOffset->setMaximum((int) (m_settings.m_replayLength * 10 - 1));
    }
    ui->replayLabel->setEnabled(replayEnabled);
    ui->replayOffset->setEnabled(replayEnabled);
    ui->replayOffsetText->setEnabled(replayEnabled);
    ui->replaySave->setEnabled(replayEnabled);
}

void RTLSDRGui::displayReplayOffset()
{
    bool replayEnabled = m_settings.m_replayLength > 0.0f;
    ui->replayOffset->setValue((int) (m_settings.m_replayOffset * 10));
    ui->replayOffsetText->setText(QString("%1s").arg(m_settings.m_replayOffset, 0, 'f', 1));
    ui->replayNow->setEnabled(replayEnabled && (m_settings.m_replayOffset > 0.0f));
    ui->replayPlus->setEnabled(replayEnabled && (std::round(m_settings.m_replayOffset * 10) < (float) ui->replayOffset->maximum()));
    ui->replayMinus->setEnabled(replayEnabled && (m_settings.m_replayOffset > 0.0f));
}

void RTLSDRGui::displayReplayStep()
{
    QString step;
    float intpart;
    float frac = modf(m_settings.m_replayStep, &intpart);
    if (frac == 0.0f) {
        step = QString::number((int)intpart);
    } else {
        step = QString::number(m_settings.m_replayStep, 'f', 1);
    }
    ui->replayPlus->setText(QString("+%1s").arg(step));
    ui->replayPlus->setToolTip(QString("Add %1 seconds to time delay").arg(step));
    ui->replayMinus->setText(QString("-%1s").arg(step));
    ui->replayMinus->setToolTip(QString("Remove %1 seconds from time delay").arg(step));
}

void RTLSDRGui::on_replayOffset_valueChanged(int value)
{
    m_settings.m_replayOffset = (float) value / 10.0f;
    displayReplayOffset();
    m_settingsKeys.append("replayOffset");
    sendSettings();
}

void RTLSDRGui::on_replayNow_clicked()
{
    ui->replayOffset->setValue(0);
}

void RTLSDRGui::on_replayPlus_clicked()
{
    ui->replayOffset->setValue((int) ((float) ui->replayOffset->value() + m_settings.m_replayStep * 10));
}

void RTLSDRGui::on_replayMinus_clicked()
{
    ui->replayOffset->setValue((int) ((float) ui->replayOffset->value() - m_settings.m_replayStep * 10));
}

void RTLSDRGui::on_replaySave_clicked()
{
    QFileDialog fileDialog(nullptr, "Select file to save IQ data to", "", "*.wav");
    fileDialog.setAcceptMode(QFileDialog::AcceptSave);
    if (fileDialog.exec())
    {
        QStringList fileNames = fileDialog.selectedFiles();
        if (!fileNames.empty())
        {
            RTLSDRInput::MsgSaveReplay *message = RTLSDRInput::MsgSaveReplay::create(fileNames[0]);
            m_sampleSource->getInputMessageQueue()->push(message);
        }
    }
}

void RTLSDRGui::on_replayLoop_toggled(bool checked)
{
    m_settings.m_replayLoop = checked;
    m_settingsKeys.append("replayLoop");
    sendSettings();
}

void RTLSDRGui::setReplayTime(float time)
{
    ui->replayOffset->setValue((int) std::ceil(time * 10.0f));
}

void RTLSDRGui::makeUIConnections() const
{
    QObject::connect(ui->centerFrequency, &ValueDial::changed, this, &RTLSDRGui::on_centerFrequency_changed);
    QObject::connect(ui->sampleRate, &ValueDial::changed, this, &RTLSDRGui::on_sampleRate_changed);
    QObject::connect(ui->offsetTuning, &QCheckBox::toggled, this, &RTLSDRGui::on_offsetTuning_toggled);
    QObject::connect(ui->rfBW, &ValueDial::changed, this, &RTLSDRGui::on_rfBW_changed);
    QObject::connect(ui->lowSampleRate, &ButtonSwitch::toggled, this, &RTLSDRGui::on_lowSampleRate_toggled);
    QObject::connect(ui->dcOffset, &ButtonSwitch::toggled, this, &RTLSDRGui::on_dcOffset_toggled);
    QObject::connect(ui->iqImbalance, &ButtonSwitch::toggled, this, &RTLSDRGui::on_iqImbalance_toggled);
    QObject::connect(ui->decim, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RTLSDRGui::on_decim_currentIndexChanged);
    QObject::connect(ui->fcPos, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RTLSDRGui::on_fcPos_currentIndexChanged);
    QObject::connect(ui->ppm, &QSlider::valueChanged, this, &RTLSDRGui::on_ppm_valueChanged);
    QObject::connect(ui->gain, &QSlider::valueChanged, this, &RTLSDRGui::on_gain_valueChanged);
    QObject::connect(ui->checkBox, &QCheckBox::stateChanged, this, &RTLSDRGui::on_checkBox_stateChanged);
    QObject::connect(ui->agc, &QCheckBox::stateChanged, this, &RTLSDRGui::on_agc_stateChanged);
    QObject::connect(ui->startStop, &ButtonSwitch::toggled, this, &RTLSDRGui::on_startStop_toggled);
    QObject::connect(ui->transverter, &TransverterButton::clicked, this, &RTLSDRGui::on_transverter_clicked);
    QObject::connect(ui->sampleRateMode, &QToolButton::toggled, this, &RTLSDRGui::on_sampleRateMode_toggled);
    QObject::connect(ui->biasT, &QCheckBox::stateChanged, this, &RTLSDRGui::on_biasT_stateChanged);
    QObject::connect(ui->replayOffset, &QSlider::valueChanged, this, &RTLSDRGui::on_replayOffset_valueChanged);
    QObject::connect(ui->replayNow, &QToolButton::clicked, this, &RTLSDRGui::on_replayNow_clicked);
    QObject::connect(ui->replayPlus, &QToolButton::clicked, this, &RTLSDRGui::on_replayPlus_clicked);
    QObject::connect(ui->replayMinus, &QToolButton::clicked, this, &RTLSDRGui::on_replayMinus_clicked);
    QObject::connect(ui->replaySave, &QToolButton::clicked, this, &RTLSDRGui::on_replaySave_clicked);
    QObject::connect(ui->replayLoop, &ButtonSwitch::toggled, this, &RTLSDRGui::on_replayLoop_toggled);
}


void RTLSDRGui::setupRegisterPanel()
{
    // The real UI lives on the child widget from setupUi(getContents()), not on this widget:
    // adding the panel to this->layout() put it on top of everything, which is what made the
    // device UI overlap.
    QWidget *host = getContents();
    QVBoxLayout *root = qobject_cast<QVBoxLayout *>(ui->verticalLayout);

    if (!root) {
        return;
    }

    m_wideWidgets.clear();

    // View toggle at the end of the last (replay) row, after the save icon: off = Normal
    // (stock UI), on = Wide (all added controls). A tooltip explains it.
    m_wideToggle = new QToolButton(host);
    m_wideToggle->setCheckable(true);
    m_wideToggle->setFixedSize(22, 22);
    m_wideToggle->setText(tr("W"));
    m_wideToggle->setToolTip(tr("Wide controls: off = Normal (stock UI), on = Wide (added gain and AGC controls)"));
    // Clear on/off look: same orange highlight the other active toggle buttons use.
    m_wideToggle->setStyleSheet(
        "QToolButton { background-color: rgb(64,64,64); color: rgb(210,210,210); border: 1px solid rgb(35,35,35); }"
        "QToolButton:checked { background-color: rgb(255,150,50); color: black; border: 1px solid rgb(180,100,20); }");
    ui->replayLayout->addWidget(m_wideToggle);
    connect(m_wideToggle, &QToolButton::toggled, this, [this](bool on) {
        m_settings.m_showControls = on ? RTLSDRSettings::SHOW_WIDE : RTLSDRSettings::SHOW_NORMAL;
        m_settingsKeys.append("showControls");
        applyShowControls();
        sendSettings();
    });

    QWidget *wideArea = new QWidget(host);
    QVBoxLayout *wideAreaLayout = new QVBoxLayout(wideArea);
    wideAreaLayout->setContentsMargins(0, 0, 0, 0);
    wideAreaLayout->setSpacing(2);

    // ---- Front end rows: shown at every level. RF filter bypass and Software AGC are the
    // controls a listener actually touches; no box title, it would waste a whole line. ----
    QWidget *feBox = new QWidget(wideArea);
    QGridLayout *feGrid = new QGridLayout(feBox);
    feGrid->setContentsMargins(0, 0, 0, 0);
    feGrid->setVerticalSpacing(2);
    feGrid->setHorizontalSpacing(6);
    feGrid->setColumnStretch(0, 0);
    feGrid->setColumnStretch(1, 1);
    feGrid->setColumnStretch(2, 0);
    feGrid->setRowMinimumHeight(0, 21);
    feGrid->setRowMinimumHeight(1, 21);

    // R26[7:6] RFMUX : tracking filter in circuit (00) or bypassed (01), write-only. The
    // RTL2832U +18 dB control shares this row.
    feGrid->addWidget(new QLabel(tr("RF filter bypass"), feBox), 0, 0);
    QWidget *rfRow = new QWidget(feBox);
    QHBoxLayout *rfRowLayout = new QHBoxLayout(rfRow);
    rfRowLayout->setContentsMargins(0, 0, 0, 0);
    rfRowLayout->setSpacing(4);
    m_cRfFilt = new QCheckBox(rfRow);
    m_cRfFilt->setChecked(m_settings.m_rfFiltBypass);
    m_cRfFilt->setToolTip(tr("Bypass the RF tracking filter (R26[7:6]). Write-only: shows what was written."));
    rfRowLayout->addWidget(m_cRfFilt);
    m_rbRfFilt = new QLabel(QStringLiteral("--"), rfRow);
    m_rbRfFilt->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbRfFilt->setFixedWidth(48);
    m_rbRfFilt->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    rfRowLayout->addWidget(m_rbRfFilt);
    // Effective RTL2832U digital AGC: page 0 0x19 bit 5 via rtlsdr_set_agc_mode().
    // Its +18 dB weak-signal boost is DAGC action, not a fixed gain stage.
    m_cAgcExt = new QCheckBox(tr("DAGC"), rfRow);
    m_cAgcExt->setChecked(m_settings.m_agc);
    m_cAgcExt->setToolTip(tr("RTL2832U page 0 0x19 bit 5: Digital AGC (DAGC). On: digital loop boosts weak signals up to +18 dB and rescales samples after the ADC. Off: raw sample level. The page 1 0x11 en_dagc bit had no observable effect and remains API-only."));
    rfRowLayout->addStretch(1);
    rfRowLayout->addWidget(m_cAgcExt);
    feGrid->addWidget(rfRow, 0, 1, 1, 2);
    connect(m_cRfFilt, &QCheckBox::stateChanged, this, [this](int state) {
        m_settings.m_rfFiltBypass = (state == Qt::Checked);
        m_settingsKeys.append("rfFiltBypass"); sendSettings();
    });
    connect(m_cAgcExt, &QCheckBox::stateChanged, this, [this](int state) {
        m_settings.m_agc = (state == Qt::Checked);
        m_regEditHold.restart();
        m_settingsKeys.append("agc");
        sendSettings();
    });
    ui->agc->setToolTip(tr("Hardware AGC: switches LNA AGC (R05[4]=0) and MIX AGC (R07[4]=1) on/off together."));

    // AGC mode selector: every working algorithm stays available side by side. Selecting a
    // mode switches only the AGC algorithm; the manual gain controls and signal path are not
    // otherwise changed.
    feGrid->addWidget(new QLabel(tr("AGC mode"), feBox), 1, 0);
    m_agcModeCombo = new QComboBox(feBox);
    m_agcModeCombo->addItem(tr("Off (manual)"));                    // 0
    m_agcModeCombo->addItem(tr("Software AGC -15 dB"));             // 1
    m_agcModeCombo->addItem(tr("Software AGC 50% VGA"));            // 2
    m_agcModeCombo->addItem(tr("Auto sweep (peak/headroom)"));      // 3
    m_agcModeCombo->addItem(tr("ADS-B slow VGA"));                  // 4
    m_agcModeCombo->addItem(tr("Software AGC VGA pin (LNA+MIX AGC)")); // 5
    m_agcModeCombo->setCurrentIndex(qBound(0, m_settings.m_agcMode, 5));
    m_agcModeCombo->setToolTip(tr(
        "AGC algorithm selector:\n"
        "Off - manual gain.\n"
        "Software AGC - adjusts only the main gain slider to hold ADC peak headroom (-3 dBFS); no switches or pin modes changed.\n"
        "Software AGC 50% VGA - same gain-slider-only action.\n"
        "Auto sweep (peak/headroom) - one-shot sweep of LNA, mixer and VGA for the highest level below clipping; A repeats it.\n"
        "ADS-B slow VGA - slow VGA-code loop: steps down on clipping or peak >= -3 dBFS, up only after 12 s of quiet, 30 s hold-off.\n"
        "Software AGC VGA pin (LNA+MIX AGC) - LNA and MIX hardware AGC loops on; Software AGC drives only the R820T VGA pin."));
    m_agcModeCombo->setFixedHeight(22);
    feGrid->addWidget(m_agcModeCombo, 1, 1);
    m_rbSwAgc = new QLabel(QStringLiteral("--"), feBox);
    m_rbSwAgc->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbSwAgc->setFixedWidth(104);
    m_rbSwAgc->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbSwAgc->setToolTip(tr("Active AGC readout: nearest manual VGA code, loop gain in dB and control position for the Software AGC modes."));
    feGrid->addWidget(m_rbSwAgc, 1, 2);
    connect(m_agcModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx < 0) return;
        m_settings.m_agcMode = idx;
        m_settings.m_swAgc = (idx == RTLSDRSettings::AGC_MODE_SOFTWARE
                           || idx == RTLSDRSettings::AGC_MODE_SOFTWARE_CENTER
                           || idx == RTLSDRSettings::AGC_MODE_SOFTWARE_PIN);
        m_settingsKeys.append("agcMode");
        m_settingsKeys.append("swAgc");
        if (idx == RTLSDRSettings::AGC_MODE_SOFTWARE_PIN) {
            m_settings.m_lnaGainMode = false;   // LNA hardware AGC on
            m_settings.m_mixGainMode = true;    // MIX hardware AGC on
            m_settings.m_vgaMode = true;        // VGA from VAGC pin
            m_settingsKeys.append("lnaGainMode");
            m_settingsKeys.append("mixGainMode");
            m_settingsKeys.append("vgaMode");
            if (m_cLnaMode) { const QSignalBlocker b(m_cLnaMode); m_cLnaMode->setChecked(true); }
            if (m_cMixMode) { const QSignalBlocker b(m_cMixMode); m_cMixMode->setChecked(true); }
            if (m_cVgaMode) { const QSignalBlocker b(m_cVgaMode); m_cVgaMode->setChecked(true); }
            if (ui->agc) { const QSignalBlocker b(ui->agc); ui->agc->setChecked(true); }
        }
        if (idx == RTLSDRSettings::AGC_MODE_AUTO_SWEEP) {
            m_deRequested = true;
            m_autoClock.restart();
            m_autoTimer.start();
            if (m_autoButton) m_autoButton->setText(tr("..."));
        }
        sendSettings();
    });

    wideAreaLayout->addWidget(feBox);

    // ---- Register panel: Standard shows the tuner controls that do something, All adds the
    // detector thresholds and the DE search, Min hides the panel entirely. ----
    QWidget *box = new QWidget(wideArea);
    QGridLayout *grid = new QGridLayout(box);
    grid->setContentsMargins(6, 0, 6, 0);
    grid->setVerticalSpacing(2);
    grid->setHorizontalSpacing(6);
    grid->setColumnStretch(0, 0);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 0);
    grid->setColumnStretch(3, 0);
    grid->setColumnStretch(4, 0);

    int row = 0;
    QVector<QWidget*> *bucket = nullptr;   // controls created next go into this visibility bucket

    auto name = [&](const QString &text) {
        QLabel *lbl = new QLabel(text, box);
        grid->addWidget(lbl, row, 0);
        if (bucket) bucket->append(lbl);
    };

    auto readback = [&](QLabel **rb) {
        *rb = new QLabel(QStringLiteral("--"), box);
        (*rb)->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
        (*rb)->setFixedWidth(84);            // constant, so the slider cannot change width as the text does
        (*rb)->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(*rb, row, 4);
        if (bucket) bucket->append(*rb);
    };

    auto slider = [&](QSlider **sl, int max, int value, int colSpan = 1) {
        *sl = new QSlider(Qt::Horizontal, box);
        (*sl)->setRange(0, max);
        (*sl)->setValue(value);
        (*sl)->setMinimumWidth(100);
        (*sl)->setSingleStep(1);
        (*sl)->setPageStep(1);
        grid->addWidget(*sl, row, 1, 1, colSpan);
        if (bucket) bucket->append(*sl);
    };

    auto check = [&](QCheckBox **cb, const QString &label, bool on, const QString &tip) {
        QLabel *lbl = new QLabel(label, box);
        grid->addWidget(lbl, row, 2, Qt::AlignLeft | Qt::AlignVCenter);
        if (bucket) bucket->append(lbl);
        *cb = new QCheckBox(box);
        (*cb)->setChecked(on);
        (*cb)->setToolTip(tip);
        grid->addWidget(*cb, row, 3, Qt::AlignLeft | Qt::AlignVCenter);
        if (bucket) bucket->append(*cb);
    };

    // One row per gain stage: gain slider, its AGC/pin mode checkbox and value readback.
    // R05[3:0] LNA_GAIN, R05[4] LNA_GAIN_MODE (0 = AGC, 1 = manual)
    bucket = nullptr;
    name(tr("LNA"));
    slider(&m_sLnaGain, 15, m_settings.m_lnaGain);
    check(&m_cLnaMode, tr("AGC"), !m_settings.m_lnaGainMode, tr("Checked = LNA AGC on (R05[4] = 0)"));
    readback(&m_rbLnaGain);
    row++;
    connect(m_sLnaGain, &QSlider::valueChanged, this, [this](int v) {
        m_settings.m_lnaGain = v; m_regEditHold.restart(); m_settingsKeys.append("lnaGain"); sendSettings();
    });
    connect(m_cLnaMode, &QCheckBox::stateChanged, this, [this](int state) {
        m_settings.m_lnaGainMode = (state != Qt::Checked);   // bit 4 = 1 means manual
        { const QSignalBlocker b(ui->agc); ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode); }
        m_regEditHold.restart(); m_settingsKeys.append("lnaGainMode"); sendSettings();
    });

    // R07[3:0] MIX_GAIN, R07[4] MIXGAIN_MODE (1 = AGC)
    name(tr("MIX"));
    slider(&m_sMixGain, 15, m_settings.m_mixGain);
    check(&m_cMixMode, tr("AGC"), m_settings.m_mixGainMode, tr("Checked = mixer AGC on (R07[4] = 1)"));
    readback(&m_rbMixGain);
    row++;
    connect(m_sMixGain, &QSlider::valueChanged, this, [this](int v) {
        m_settings.m_mixGain = v; m_regEditHold.restart(); m_settingsKeys.append("mixGain"); sendSettings();
    });
    connect(m_cMixMode, &QCheckBox::stateChanged, this, [this](int state) {
        m_settings.m_mixGainMode = (state == Qt::Checked);
        { const QSignalBlocker b(ui->agc); ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode); }
        m_regEditHold.restart(); m_settingsKeys.append("mixGainMode"); sendSettings();
    });

    // R0C[3:0] VGA_CODE, R0C[4] VGA_MODE (1 = IF gain from the VAGC pin). With the pin on, the
    // effective VGA gain control is the 14-bit RTL2832U IF_AGC_MAN_VAL word (page 1 0x0C/0x0D).
    name(tr("VGA"));
    slider(&m_sVgaCode, 15, m_settings.m_vgaCode);
    if (m_settings.m_vgaMode) {
        m_sVgaCode->setRange(-8192, 8191);
        m_sVgaCode->setValue(pinWordFromSettings(m_settings.m_rtlAgc));
    }
    check(&m_cVgaMode, tr("pin"), m_settings.m_vgaMode, tr("Checked = IF VGA driven by the VAGC pin (R0C[4] = 1)"));
    readback(&m_rbVgaCode);
    row++;
    connect(m_sVgaCode, &QSlider::valueChanged, this, [this](int v) {
        if (m_settings.m_vgaMode) {
            m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, v);
            m_regEditHold.restart();
            m_settingsKeys.append("rtlAgc");
            sendSettings();
        } else {
            m_settings.m_vgaCode = v;
            m_regEditHold.restart();
            m_settingsKeys.append("vgaCode");
            sendSettings();
        }
    });
    connect(m_cVgaMode, &QCheckBox::stateChanged, this, [this](int state) {
        const bool pin = (state == Qt::Checked);
        {
            const QSignalBlocker b(m_sVgaCode);
            if (pin) {
                const int word = pinWordFromSettings(m_settings.m_rtlAgc);
                m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, word);
                m_sVgaCode->setRange(-8192, 8191);
                m_sVgaCode->setValue(word);
                m_settingsKeys.append("rtlAgc");
            } else {
                m_sVgaCode->setRange(0, 15);
                m_sVgaCode->setValue(m_settings.m_vgaCode);
            }
        }
        m_settings.m_vgaMode = pin;
        m_regEditHold.restart(); m_settingsKeys.append("vgaMode"); sendSettings();
    });

    // Actual R820T IF filter bandwidth decoded from registers 0x0A/0x0B; the RF bandwidth
    // dial above only sends a request and the driver quantises it to these filter settings.
    bucket = nullptr;
    name(tr("IF filter BW"));
    m_rbIfBw = new QLabel(QStringLiteral("--"), box);
    m_rbIfBw->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbIfBw->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_rbIfBw->setToolTip(tr("Actual R820T IF low-pass + high-pass bandwidth decoded from registers 0x0A/0x0B. The RF bandwidth control is the requested value and the driver quantises it."));
    grid->addWidget(m_rbIfBw, row, 1, 1, 4);
    row++;

    // RTL2832U 32-tap IF FIR profiles (page 1 registers 0x1C..0x2F): default DAB/FM taps or
    // a wide flat set for 2.4 MS/s. Readback is the sum of the 16 half-taps read from the chip
    // (2119 for default, 2048 for wide flat).
    bucket = nullptr;
    name(tr("IF FIR"));
    m_firCombo = new QComboBox(box);
    m_firCombo->addItem(tr("Default DAB/FM"));
    m_firCombo->addItem(tr("Wide flat 2.4 MS/s"));
    m_firCombo->setCurrentIndex(m_settings.m_firProfile == 1 ? 1 : 0);
    m_firCombo->setFixedHeight(21);
    m_firCombo->setToolTip(tr("RTL2832U 32-tap IF FIR at 28.8 MHz (page 1 0x1C..0x2F). Default is the stock DAB/FM taps; Wide flat is flatter to ~1.05 MHz for 2.4 MS/s and about -50 dB at 2.4 MHz."));
    grid->addWidget(m_firCombo, row, 1, 1, 3);
    m_rbFir = new QLabel(QStringLiteral("--"), box);
    m_rbFir->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbFir->setFixedWidth(84);
    m_rbFir->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbFir->setToolTip(tr("Sum of the 16 half-taps read back from the chip: default 2119, Wide flat 2048."));
    grid->addWidget(m_rbFir, row, 4);
    row++;
    connect(m_firCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        const int profile = (idx == 1) ? 1 : 0;
        if (m_settings.m_firProfile != profile) {
            m_settings.m_firProfile = profile;
            m_settingsKeys.append("firProfile");
            sendSettings();
        }
    });

    // Detector thresholds: hi and lo on one row per stage, each with its own slider and readback.
    // R0D LNA threshold nibbles, R0E mixer threshold nibbles.
    bucket = nullptr;

    auto thresholdRow = [&](const QString &label, QSlider **hiSlider, int hiVal, QLabel **hiRb,
                            QSlider **loSlider, int loVal, QLabel **loRb) {
        QLabel *lbl = new QLabel(label, box);
        grid->addWidget(lbl, row, 0);

        QWidget *rowWidget = new QWidget(box);
        QHBoxLayout *hl = new QHBoxLayout(rowWidget);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(4);
        auto cap = [&](const QString &t) {
            QLabel *l = new QLabel(t, rowWidget);
            l->setStyleSheet(QStringLiteral("QLabel { color: rgb(170, 170, 170); }"));
            return l;
        };
        auto makeSlider = [&](QSlider **sl, int val) {
            *sl = new QSlider(Qt::Horizontal, rowWidget);
            (*sl)->setRange(0, 15);
            (*sl)->setValue(val);
            (*sl)->setMinimumWidth(40);
            (*sl)->setSingleStep(1);
            (*sl)->setPageStep(1);
            return *sl;
        };
        auto makeRb = [&](QLabel **rb, int val) {
            *rb = new QLabel(QString::number(val), rowWidget);
            (*rb)->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
            (*rb)->setFixedWidth(18);
            (*rb)->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            return *rb;
        };

        hl->addWidget(cap(tr("lo")));
        hl->addWidget(makeSlider(loSlider, loVal), 1);
        hl->addWidget(makeRb(loRb, loVal));
        hl->addSpacing(4);
        hl->addWidget(cap(tr("hi")));
        hl->addWidget(makeSlider(hiSlider, hiVal), 1);
        hl->addWidget(makeRb(hiRb, hiVal));

        grid->addWidget(rowWidget, row, 1, 1, 4);
        row++;
    };

    thresholdRow(tr("LNA Vth"), &m_sLnaVthHigh, m_settings.m_lnaVthHigh, &m_rbLnaVth,
                 &m_sLnaVthLow, m_settings.m_lnaVthLow, &m_rbLnaVthLow);
    connect(m_sLnaVthHigh, &QSlider::valueChanged, this, [this](int v) {
        int hi = v;
        int lo = m_settings.m_lnaVthLow;
        if (hi <= lo) {
            if (hi > 0) lo = hi - 1;
            else { hi = 1; lo = 0; }
        }
        m_settings.m_lnaVthHigh = hi;
        m_settings.m_lnaVthLow = lo;
        { const QSignalBlocker b(m_sLnaVthHigh); m_sLnaVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sLnaVthLow); m_sLnaVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("lnaVthHigh");
        m_settingsKeys.append("lnaVthLow");
        sendSettings();
    });
    connect(m_sLnaVthLow, &QSlider::valueChanged, this, [this](int v) {
        int lo = v;
        int hi = m_settings.m_lnaVthHigh;
        if (lo >= hi) {
            if (lo < 15) hi = lo + 1;
            else { hi = 15; lo = 14; }
        }
        m_settings.m_lnaVthHigh = hi;
        m_settings.m_lnaVthLow = lo;
        { const QSignalBlocker b(m_sLnaVthHigh); m_sLnaVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sLnaVthLow); m_sLnaVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("lnaVthHigh");
        m_settingsKeys.append("lnaVthLow");
        sendSettings();
    });

    thresholdRow(tr("MIX Vth"), &m_sMixVthHigh, m_settings.m_mixVthHigh, &m_rbMixVth,
                 &m_sMixVthLow, m_settings.m_mixVthLow, &m_rbMixVthLow);
    connect(m_sMixVthHigh, &QSlider::valueChanged, this, [this](int v) {
        int hi = v;
        int lo = m_settings.m_mixVthLow;
        if (hi <= lo) {
            if (hi > 0) lo = hi - 1;
            else { hi = 1; lo = 0; }
        }
        m_settings.m_mixVthHigh = hi;
        m_settings.m_mixVthLow = lo;
        { const QSignalBlocker b(m_sMixVthHigh); m_sMixVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sMixVthLow); m_sMixVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("mixVthHigh");
        m_settingsKeys.append("mixVthLow");
        sendSettings();
    });
    connect(m_sMixVthLow, &QSlider::valueChanged, this, [this](int v) {
        int lo = v;
        int hi = m_settings.m_mixVthHigh;
        if (lo >= hi) {
            if (lo < 15) hi = lo + 1;
            else { hi = 15; lo = 14; }
        }
        m_settings.m_mixVthHigh = hi;
        m_settings.m_mixVthLow = lo;
        { const QSignalBlocker b(m_sMixVthHigh); m_sMixVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sMixVthLow); m_sMixVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("mixVthHigh");
        m_settingsKeys.append("mixVthLow");
        sendSettings();
    });

    // The outcome of the three gain controls, so the sliders are not a puzzle
    bucket = nullptr;
    name(tr("Total gain"));
    m_rbTotal = new QLabel(QStringLiteral("--"), box);
    m_rbTotal->setFont(QFont(QStringLiteral("Liberation Mono"), 9, QFont::Bold));
    grid->addWidget(m_rbTotal, row, 1, 1, 3);
    bucket = nullptr;
    m_autoButton = new QPushButton(tr("A"), box);
    m_autoButton->setFixedSize(24, 21);
    m_autoButton->setToolTip(tr("Auto gain: scans LNA, mixer then VGA for the highest level below clipping. Software AGC is paused during the sweep and restored afterwards if enabled. Press again to stop."));
    grid->addWidget(m_autoButton, row, 4, Qt::AlignRight);
    connect(m_autoButton, &QPushButton::clicked, this, &RTLSDRGui::autoGainStart);
    row++;
    bucket = nullptr;

    for (int r = 0; r < row; r++) {
        grid->setRowMinimumHeight(r, 21);
    }

    // Short tooltips: what each register field is.
    if (m_sLnaGain) {
        m_sLnaGain->setToolTip(tr("LNA gain index (register 05 bits 3:0). With LNA AGC on the loop controls the gain."));
    }
    if (m_cLnaMode) {
        m_cLnaMode->setToolTip(tr("LNA AGC (register 05 bit 4)."));
    }
    if (m_sMixGain) {
        m_sMixGain->setToolTip(tr("Mixer gain index (register 07 bits 3:0). Index 14 is the maximum; 15 is 0.8 dB lower on the R820T."));
    }
    if (m_cMixMode) {
        m_cMixMode->setToolTip(tr("Mixer AGC (register 07 bit 4)."));
    }
    if (m_sVgaCode) {
        m_sVgaCode->setToolTip(tr("IF VGA gain code (register 0C bits 3:0). Ignored while VGA pin is checked."));
    }
    if (m_cVgaMode) {
        m_cVgaMode->setToolTip(tr("Drive the IF VGA from the VAGC pin (register 0C bit 4)."));
    }
    if (m_sLnaVthHigh) {
        m_sLnaVthHigh->setToolTip(tr("LNA AGC detector threshold, high nibble (register 0D)."));
    }
    if (m_sLnaVthLow) {
        m_sLnaVthLow->setToolTip(tr("LNA AGC detector threshold, low nibble (register 0D)."));
    }
    if (m_sMixVthHigh) {
        m_sMixVthHigh->setToolTip(tr("Mixer AGC detector threshold, high nibble (register 0E)."));
    }
    if (m_sMixVthLow) {
        m_sMixVthLow->setToolTip(tr("Mixer AGC detector threshold, low nibble (register 0E)."));
    }
    if (m_rbTotal) {
        m_rbTotal->setToolTip(tr("LNA + mixer + VGA manual gains. DAGC is a digital loop after the ADC and is not counted as fixed gain. A stage on AGC or the VGA pin has no readable gain and is left out."));
    }

    // The RTL2832U's own AAGC loop registers and state are API-only diagnostics: those loops
    // are disabled and bypassed in SDR mode, so there is nothing about them a GUI control could
    // honestly show. The tuner register panel sits in a scroll area so it keeps its natural row
    // height and font size whatever the device window height is.
    QScrollArea *scroll = new QScrollArea(wideArea);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setMinimumHeight(140);
    QWidget *panel = new QWidget(scroll);
    QVBoxLayout *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(6);
    panelLayout->addWidget(box);
    panelLayout->addStretch(1);
    scroll->setWidget(panel);
    m_regScroll = scroll;
    m_regPanel = panel;
    wideAreaLayout->addWidget(scroll);

    // Level readout: same font as the rest of the panel, on the line just above the stock
    // bottom icon row (second to last line), with the full window width. It used to share the
    // top row with a checkbox in a monospace font and was often too wide for its space.
    QWidget *wideBottom = new QWidget(wideArea);
    QVBoxLayout *wideBottomLayout = new QVBoxLayout(wideBottom);
    wideBottomLayout->setContentsMargins(4, 0, 4, 0);
    wideBottomLayout->setSpacing(2);
    m_rawNotice = new QLabel(
        tr("librtlsdr has no raw register access: added controls disabled; stock Gain and AGC use the standard API."),
        wideBottom);
    m_rawNotice->setWordWrap(true);
    m_rawNotice->setStyleSheet(QStringLiteral("QLabel { color: rgb(255,180,60); }"));
    m_rawNotice->setVisible(false);
    wideBottomLayout->addWidget(m_rawNotice);
    // Compact level table with a header row: one row for live values, one for the 10 s worst
    // values. Units live in the column headers; only the offending value turns red.
    m_levelTable = new QTableWidget(2, 4, wideBottom);
    m_levelTable->setHorizontalHeaderLabels(QStringList{
        tr("Window"), tr("Pk dBFS"), tr("RMS dBFS"), tr("Clip %")});
    m_levelTable->verticalHeader()->setVisible(false);
    m_levelTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_levelTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_levelTable->setFocusPolicy(Qt::NoFocus);
    m_levelTable->setShowGrid(false);
    m_levelTable->setAlternatingRowColors(false);
    m_levelTable->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_levelTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_levelTable->setFrameShape(QFrame::NoFrame);
    m_levelTable->setToolTip(tr("Level of the device samples in dBFS (0 dBFS = full scale). "
                                "max 10 s latches the worst peak sample, highest block RMS and highest block clip percentage "
                                "over the current 10 s window, so a brief pulse clip is not missed between live updates."));
    m_levelTable->horizontalHeader()->setHighlightSections(false);
    m_levelTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_levelTable->setColumnWidth(0, 72);
    m_levelTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_levelTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_levelTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_levelTable->horizontalHeader()->setFixedHeight(21);
    m_levelTable->verticalHeader()->setDefaultSectionSize(19);
    m_levelTable->setFixedHeight(21 + 2 * 19 + 4);
    m_levelTable->setStyleSheet(
        "QTableWidget { background-color: rgb(52, 52, 52); color: rgb(225, 225, 225);"
        " border: 1px solid rgb(82, 82, 82); gridline-color: rgb(68, 68, 68); }"
        "QTableWidget::item { padding: 1px 8px; border: none; }"
        "QHeaderView::section { background-color: rgb(58, 58, 58); color: rgb(185, 185, 185);"
        " border: none; border-bottom: 1px solid rgb(92, 92, 92); padding: 1px 8px; font-weight: normal; }");

    const QColor normalColor(225, 225, 225);
    const QColor mutedColor(170, 170, 170);
    auto makeItem = [&](int row, int col, const QString &text, Qt::Alignment align, const QColor &color) {
        QTableWidgetItem *it = new QTableWidgetItem(text);
        it->setFlags(Qt::ItemIsEnabled);
        it->setTextAlignment((int) align);
        it->setForeground(QBrush(color));
        m_levelTable->setItem(row, col, it);
    };
    makeItem(0, 0, tr("live"), Qt::AlignLeft | Qt::AlignVCenter, mutedColor);
    makeItem(0, 1, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(0, 2, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(0, 3, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(1, 0, tr("max 10 s"), Qt::AlignLeft | Qt::AlignVCenter, mutedColor);
    makeItem(1, 1, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(1, 2, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(1, 3, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);

    if (QTableWidgetItem *h0 = m_levelTable->horizontalHeaderItem(0)) {
        h0->setTextAlignment((int) (Qt::AlignLeft | Qt::AlignVCenter));
    }
    for (int c = 1; c < 4; c++) {
        if (QTableWidgetItem *h = m_levelTable->horizontalHeaderItem(c)) {
            h->setTextAlignment((int) (Qt::AlignRight | Qt::AlignVCenter));
        }
    }

    wideBottomLayout->addWidget(m_levelTable);
    wideAreaLayout->addWidget(wideBottom);
    root->addWidget(wideArea);
    m_wideWidgets << wideArea;

    // Stock librtlsdr lacks the raw R82xx/RTL2832U exports. The standard tuning path and the
    // stock Normal gain/AGC controls still work through the driver API (see rtlsdrthread.cpp),
    // but the added register controls would only be silent no-ops, so disable them clearly.
    m_rawAccess = m_sampleSource && m_sampleSource->hasRawRegisterAccess();
    if (!m_rawAccess) {
        if (box) box->setEnabled(false);
        if (m_cRfFilt) m_cRfFilt->setEnabled(false);
        if (m_agcModeCombo) m_agcModeCombo->setEnabled(false);
        if (m_rawNotice) m_rawNotice->setVisible(true);
    }
}

// Normal shows the stock SDRangel RTL-SDR panel unchanged (original Gain slider row and AGC
// checkbox, original window footprint). Wide keeps every stock control exactly as it is and
// only adds the plugin's extra panels below them. Persisted as showControls (0/1).
// Always size the window height to the controls that are visible at the current width.
// Width is never touched here: the user's chosen width persists, so the W button keeps the
// same x position, and because the added rows are below the replay row, same y as well.
void RTLSDRGui::fitWindowHeight()
{
    QWidget *host = getContents();
    if (!host) {
        return;
    }
    QLayout *lay = host->layout();
    if (!lay) {
        return;
    }

    if (m_settings.m_showControls == RTLSDRSettings::SHOW_WIDE && m_regScroll && m_regPanel)
    {
        m_regScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_regScroll->setMinimumHeight(0);
        m_regScroll->setMaximumHeight(QWIDGETSIZE_MAX);
        if (QLayout *pl = m_regPanel->layout()) {
            pl->activate();
        }
        const int ph = m_regPanel->sizeHint().height();
        if (ph > 0) {
            m_regScroll->setFixedHeight(ph);
        }
    }

    lay->activate();
    const int h = qMax(lay->sizeHint().height(), lay->minimumSize().height());
    host->setMinimumHeight(h);
    host->setMaximumHeight(h);
    // Height is set only when the view changes (never on width drags, never user-dragged).
    // Just the contents height plus the device window's own top/bottom bars (the bottom bar
    // is the two-icon row). No extra margin: it only padded that last row above and below.
    const int targetH = h + getAdditionalHeight();
    setFixedHeight(targetH);
}

void RTLSDRGui::applyShowControls()
{
    const int level = qBound((int) RTLSDRSettings::SHOW_NORMAL, m_settings.m_showControls, (int) RTLSDRSettings::SHOW_WIDE);
    const bool showWide = level == (int) RTLSDRSettings::SHOW_WIDE;

    for (int i = 0; i < m_wideWidgets.size(); i++) {
        if (m_wideWidgets[i]) m_wideWidgets[i]->setVisible(showWide);
    }

    if (level == m_appliedShowLevel) {
        return;
    }
    m_appliedShowLevel = level;
    fitWindowHeight();
}


// Software AGC: only moves the main gain slider. No pin, mode, switch, or register write of
// its own; the slider's own action steps LNA/MIX/VGA one stage at a time and turns the VGA pin
// off. Control uses ADC peak/clip headroom (nominal -3 dBFS peak, 0 clipped samples), not
// full-band RMS. The measured peak passes through a 1/5 Hz (0.2 Hz) first-order low-pass
// (tau = 1/(2*pi*0.2) = 0.7958 s) sampled at 20 Hz. The hold band is 5 dB wide (-5.5 to
// -0.5 dBFS), wider than the largest single-stage step (~4.2 dB), so the discrete staircase
// cannot limit-cycle across the band; clipping still acts immediately from the clip count.
void RTLSDRGui::updateSwAgcReadback()
{
    if (!m_rbSwAgc) return;
    // Software AGC output is always shown, engaged or not, so it can be compared with the
    // actual VGA-pin input value.
    {
        const int output = m_sampleSource->getSwAgcOutput();
        m_rbSwAgc->setText(output >= -8192
            ? tr("out %1 %2dB").arg(output).arg(r82xxIfAgcRawToGainDb(output), 0, 'f', 1)
            : tr("out --"));
        m_rbSwAgc->setToolTip(tr("Software AGC output word (out); the VGA row shows the actual value driven into the RTL2832U IF_AGC_MAN input / VGA pin."));
    }
    if (m_settings.m_agcMode == RTLSDRSettings::AGC_MODE_SOFTWARE_PIN) {
        const int driven = m_sampleSource->getSwAgcDriven();
        if (driven >= -8192) {
            const float gainDb = r82xxIfAgcRawToGainDb(driven);
            if (m_rbVgaCode) m_rbVgaCode->setText(tr("%1 %2dB").arg(driven).arg(gainDb, 0, 'f', 1));
            if (m_sVgaCode) {
                const QSignalBlocker b(m_sVgaCode);
                m_sVgaCode->setRange(-8192, 8191);
                m_sVgaCode->setValue(driven);
            }
        }
        m_softAgcClock.invalidate();
        m_softAgcStepClock.invalidate();
        m_softAgcFilterInit = false;
        return;
    }
    const bool soft = (m_settings.m_agcMode == RTLSDRSettings::AGC_MODE_SOFTWARE
                    || m_settings.m_agcMode == RTLSDRSettings::AGC_MODE_SOFTWARE_CENTER);
    if (!soft) {
        m_softAgcClock.invalidate();
        m_softAgcStepClock.invalidate();
        m_softAgcFilterInit = false;
        return;
    }
    const float peakRaw = m_sampleSource->getWindowPeakDbfs();
    const float clip = m_sampleSource->getWindowClipPercent();
    if (!m_softAgcClock.isValid()) {
        // First-order low-pass on the measured peak level, cutoff 1/5 Hz (0.2 Hz):
        // tau = 1/(2*pi*fc) = 0.7958 s, alpha = 1 - exp(-dt/tau) at the 100 ms timer rate.
        // Clipping is still handled immediately from the unfiltered clip count.
        m_softAgcClock.start();
        m_softAgcStepClock.start();
        m_softAgcFilterInit = (peakRaw > -110.0f);
        if (m_softAgcFilterInit) m_softAgcLevelDb = peakRaw;
    } else {
        const qint64 dtMs = m_softAgcClock.restart();
        if (peakRaw > -110.0f) {
            if (!m_softAgcFilterInit) {
                m_softAgcLevelDb = peakRaw;
                m_softAgcFilterInit = true;
            } else {
                const float dt = (float) qMax<qint64>(1, dtMs) / 1000.0f;
                const float tau = 1.0f / (2.0f * 3.14159265358979f * 0.2f);
                const float alpha = 1.0f - std::exp(-dt / tau);
                m_softAgcLevelDb += alpha * (peakRaw - m_softAgcLevelDb);
            }
        }
    }
    if (m_softAgcStepClock.isValid() && m_softAgcStepClock.elapsed() >= 500) {
        m_softAgcStepClock.restart();
        if (m_softAgcFilterInit && ui->gain && ui->gain->maximum() > 0) {
            const int cur = ui->gain->value();
            int next = cur;
            if (clip > 0.0f || m_softAgcLevelDb > -0.5f) {
                next = qMax(0, cur - 1);
            } else if (m_softAgcLevelDb < -5.5f && clip <= 0.0f) {
                next = qMin(ui->gain->maximum(), cur + 1);
            }
            if (next != cur) {
                ui->gain->setValue(next);   // same path as dragging the gain slider
            }
        }
    }
}

void RTLSDRGui::updateRegisterReadback()
{
    const int r05 = m_sampleSource->getReg05();
    const int r07 = m_sampleSource->getReg07();
    const int r0c = m_sampleSource->getReg0c();
    const int r0d = m_sampleSource->getReg0d();
    const int r0e = m_sampleSource->getReg0e();

    // While the user is moving a control, and briefly after, the readback must not adopt chip
    // values into the controls: the chip can still hold an intermediate value from a message
    // sent a moment ago, and following it would drag sliders back or flip an AGC checkbox.
    // After the hold the chip is expected to match the controls; a mismatch then is a real
    // external change (API edit, preset, search) and is adopted as before.
    // While the auto-gain sweep is stepping through candidate gains, the chip registers hold
    // intermediate test values. Do not let those transient registers drive the controls.
    const bool deSweeping = m_deRequested || m_sampleSource->isDeRunning();
    const bool followChip = !deSweeping && (!m_regEditHold.isValid() || (m_regEditHold.elapsed() >= 600));

    // The controls follow the chip whenever it changes on its own - a search stepping through
    // candidates, an API write, a loaded preset - and stay put when it changed because you moved
    // them. Keying on "this register changed since the last refresh" is what makes that
    // distinction: a value still travelling back from your own change is not a change, so nothing
    // snaps back under your finger, and an outside change is adopted within one refresh.
    if (r05 >= 0)
    {
        const int idx = r05 & 0x0f;
        const bool agc = (r05 & 0x10) == 0;
        if (followChip && r05 != m_lastR05 && (idx != m_sLnaGain->value() || agc != m_cLnaMode->isChecked()))
        {
            const QSignalBlocker b1(m_sLnaGain); const QSignalBlocker b2(m_cLnaMode);
            m_sLnaGain->setValue(idx);
            m_cLnaMode->setChecked(agc);
            m_settings.m_lnaGain = idx;
            m_settings.m_lnaGainMode = !agc;
        }
        if (followChip) m_lastR05 = r05;
    }
    if (r07 >= 0)
    {
        const int idx = r07 & 0x0f;
        const bool agc = (r07 & 0x10) != 0;
        if (followChip && r07 != m_lastR07 && (idx != m_sMixGain->value() || agc != m_cMixMode->isChecked()))
        {
            const QSignalBlocker b1(m_sMixGain); const QSignalBlocker b2(m_cMixMode);
            m_sMixGain->setValue(idx);
            m_cMixMode->setChecked(agc);
            m_settings.m_mixGain = idx;
            m_settings.m_mixGainMode = agc;
        }
        if (followChip) m_lastR07 = r07;
    }
    if (r0c >= 0)
    {
        const int idx = r0c & 0x0f;
        const bool pin = (r0c & 0x10) != 0;
        if (followChip && r0c != m_lastR0c)
        {
            const QSignalBlocker b1(m_sVgaCode); const QSignalBlocker b2(m_cVgaMode);
            if (pin != m_cVgaMode->isChecked()) {
                m_cVgaMode->setChecked(pin);
                if (!m_settings.m_swAgc) m_settings.m_vgaMode = pin;
            }
            if (pin) {
                m_sVgaCode->setRange(-8192, 8191);
            } else {
                m_sVgaCode->setRange(0, 15);
                m_sVgaCode->setValue(idx);
                m_settings.m_vgaCode = idx;
            }
        }
        if (followChip) m_lastR0c = r0c;
    }
    if (r0d >= 0)
    {
        if (followChip && r0d != m_lastR0d)
        {
            const QSignalBlocker b1(m_sLnaVthHigh); const QSignalBlocker b2(m_sLnaVthLow);
            m_sLnaVthHigh->setValue((r0d >> 4) & 0x0f);
            m_sLnaVthLow->setValue(r0d & 0x0f);
        }
        if (followChip) m_lastR0d = r0d;
    }
    // R26 is write-only: the label shows what was last written, not a reading.
    if (m_cRfFilt)
    {
        const QSignalBlocker b1(m_cRfFilt);
        m_cRfFilt->setChecked(m_settings.m_rfFiltBypass);
        if (m_rbRfFilt) {
            m_rbRfFilt->setText(m_settings.m_rfFiltBypass ? tr("bypass") : tr("in path"));
        }
    }
    if (r0e >= 0)
    {
        if (followChip && r0e != m_lastR0e)
        {
            const QSignalBlocker b1(m_sMixVthHigh); const QSignalBlocker b2(m_sMixVthLow);
            m_sMixVthHigh->setValue((r0e >> 4) & 0x0f);
            m_sMixVthLow->setValue(r0e & 0x0f);
        }
        if (followChip) m_lastR0e = r0e;
    }

    // A search in progress reports every step on the total line (the button shows it can be
    // stopped by pressing again).
    const bool deRunning = m_sampleSource->isDeRunning();
    if (deRunning)
    {
        if (m_autoButton) { m_autoButton->setText(tr("...")); }
        if (m_rbTotal) {
            const int done = m_sampleSource->getDeProgress();
            const int total = m_sampleSource->getDeTotal();
            const int stage = m_sampleSource->getDeStage();
            const int best = m_sampleSource->getDeStageBest();
            const QString label = stage == 1 ? tr("MIX") : (stage == 2 ? tr("VGA") : tr("LNA"));
            m_rbTotal->setText(best >= 0
                ? tr("%1 %2/%3 best %4").arg(label).arg(done).arg(total).arg(best)
                : tr("%1 %2/%3").arg(label).arg(done).arg(total));
        }
    }

    // When it ends, adopt the value the thread published - not whatever the registers happen to
    // hold - and send it through the settings path so the device's own copy matches the chip.
    if (m_deRequested && !m_sampleSource->isDeRunning() && m_sampleSource->deRan())
    {
        const int resVga = m_sampleSource->deResultVga();
        const int resMix = m_sampleSource->deResultMix();
        const int resLna = m_sampleSource->deResultLna();

        if (resVga >= 0 && resMix >= 0 && resLna >= 0)
        {
            const QSignalBlocker b1(m_sLnaGain);  const QSignalBlocker b2(m_sMixGain);
            const QSignalBlocker b3(m_sVgaCode);  const QSignalBlocker b4(m_cLnaMode);
            const QSignalBlocker b5(m_cMixMode);  const QSignalBlocker b6(m_cVgaMode);

            m_settings.m_lnaGain = resLna;
            m_settings.m_lnaGainMode = true;
            m_settings.m_mixGain = resMix;
            m_settings.m_mixGainMode = false;

            m_sLnaGain->setValue(resLna);
            m_sMixGain->setValue(resMix);
            m_cLnaMode->setChecked(false);
            m_cMixMode->setChecked(false);

            m_settingsKeys.append("lnaGain");
            m_settingsKeys.append("lnaGainMode");
            m_settingsKeys.append("mixGain");
            m_settingsKeys.append("mixGainMode");

            m_settings.m_vgaCode = resVga;
            m_sVgaCode->setValue(resVga);
            m_settingsKeys.append("vgaCode");
            if (!m_settings.m_swAgc) {
                m_settings.m_vgaMode = false;
                m_cVgaMode->setChecked(false);
                m_settingsKeys.append("vgaMode");
            } else {
                // AGC mode stays selected; the swept (or fixed trim) VGA code remains behind
                // the pin for when the mode is changed back to manual.
            }

            m_regEditHold.restart();
            sendSettings();

            m_sampleSource->clearDeResult();
            m_deRequested = false;
            m_autoTimer.stop();

            if (m_autoButton) { m_autoButton->setText(tr("A")); }
        }
    }

    // Text beside each control: the index and its real gain, straight from the registers
    const bool lnaAgc = (r05 >= 0) && ((r05 & 0x10) == 0);
    const bool mixAgc = (r07 >= 0) && ((r07 & 0x10) != 0);
    const bool vgaPin = (r0c >= 0) && ((r0c & 0x10) != 0);

    // The register index is the last value written to the gain field. When a stage is on its
    // AGC loop or on the VGA pin the actual gain in use is not readable, so no dB figure is
    // derived for it; only the manual stages show their gain.
    if (r05 >= 0) {
        const int idx = r05 & 0x0f;
        const int pct = (idx * 100 + 7) / 15;
        m_rbLnaGain->setText(lnaAgc ? tr("%1 AGC %2%").arg(idx).arg(pct)
                                    : tr("%1 %2dB %3%").arg(idx).arg(s_lnaGainDb[idx], 0, 'f', 1).arg(pct));
    }
    if (r07 >= 0) {
        const int idx = r07 & 0x0f;
        const int pct = (idx * 100 + 7) / 15;
        m_rbMixGain->setText(mixAgc ? tr("%1 AGC %2%").arg(idx).arg(pct)
                                    : tr("%1 %2dB %3%").arg(idx).arg(s_mixGainDb[idx], 0, 'f', 1).arg(pct));
    }
    if (r0c >= 0) {
        if (vgaPin) {
            int word = 0;
            int hiIdx = rtlAgcFieldIndex("if_agc_man_hi");
            int loIdx = rtlAgcFieldIndex("if_agc_man_lo");
            const int hi = hiIdx >= 0 ? m_sampleSource->getRtlAgcField(hiIdx) : -1;
            const int lo = loIdx >= 0 ? m_sampleSource->getRtlAgcField(loIdx) : -1;
            if (hi >= 0 && lo >= 0) {
                word = ((hi & 0x3f) << 8) | (lo & 0xff);
                if (word & 0x2000) word -= 0x4000;
            }
            if (m_settings.m_agcMode == RTLSDRSettings::AGC_MODE_SOFTWARE_PIN) {
                const int driven = m_sampleSource->getSwAgcDriven();
                if (driven >= -8192) word = driven;
            }
            if (followChip) {
                const QSignalBlocker b(m_sVgaCode);
                m_sVgaCode->setRange(-8192, 8191);
                m_sVgaCode->setValue(word);
            }
            m_rbVgaCode->setText(tr("%1 %2dB").arg(word).arg(r82xxIfAgcRawToGainDb(word), 0, 'f', 1));
            m_sVgaCode->setToolTip(tr("14-bit signed IF_AGC_MAN word (-8192..8191) on RTL2832U page 1 0x0C/0x0D driving the VAGC pin; dB from datasheet VAGC spline."));
            m_sVgaCode->setEnabled(m_settings.m_agcMode != RTLSDRSettings::AGC_MODE_SOFTWARE_PIN);
        } else {
            const int idx = r0c & 0x0f;
            const int pct = (idx * 100 + 7) / 15;
            m_rbVgaCode->setText(tr("%1 %2dB %3%").arg(idx).arg(s_vgaGainDb[idx], 0, 'f', 1).arg(pct));
            m_sVgaCode->setToolTip(tr("IF VGA gain code (register 0C bits 3:0). Ignored while VGA pin is checked."));
            m_sVgaCode->setEnabled(true);
        }
    }

    // Sum of the readable analog stages only. DAGC is a digital loop after the ADC, not a
    // fixed stage gain. A stage on AGC or the VGA pin has an unreadable gain and is left out.
    if (r05 >= 0 && r07 >= 0 && r0c >= 0 && m_rbTotal && !deRunning) {
        if (lnaAgc || mixAgc || vgaPin) {
            m_rbTotal->setText(tr("%1 dB + AGC stages").arg(
                (lnaAgc ? 0.0f : s_lnaGainDb[r05 & 0x0f]) +
                (mixAgc ? 0.0f : s_mixGainDb[r07 & 0x0f]) +
                (vgaPin ? 0.0f : s_vgaGainDb[r0c & 0x0f]), 0, 'f', 1));
        } else {
            const float total = s_lnaGainDb[r05 & 0x0f] + s_mixGainDb[r07 & 0x0f]
                + s_vgaGainDb[r0c & 0x0f];
            m_rbTotal->setText(tr("%1 dB").arg(total, 0, 'f', 1));
        }
    }
    if (r0d >= 0) {
        m_rbLnaVth->setText(QString::number((r0d >> 4) & 0x0f));
        m_rbLnaVthLow->setText(QString::number(r0d & 0x0f));
    }
    if (r0e >= 0) {
        m_rbMixVth->setText(QString::number((r0e >> 4) & 0x0f));
        m_rbMixVthLow->setText(QString::number(r0e & 0x0f));
    }
    if (m_rbIfBw) {
        const int bw = m_sampleSource->getIfBandwidthHz();
        if (bw > 0) {
            m_rbIfBw->setText(bw >= 1000000 ? tr("%1 MHz").arg(bw / 1e6, 0, 'f', 2)
                                            : tr("%1 kHz").arg(bw / 1000));
        } else {
            m_rbIfBw->setText(QStringLiteral("--"));
        }
    }
    if (m_firCombo) {
        const QSignalBlocker b(m_firCombo);
        m_firCombo->setCurrentIndex(m_settings.m_firProfile == 1 ? 1 : 0);
    }
    if (m_rbFir) {
        const int sum = m_sampleSource->getFirSumHalf();
        m_rbFir->setText(sum >= 0 ? tr("sum %1").arg(sum) : QStringLiteral("--"));
    }

    // AGC mode selector follows the settings (preset load, API change), not the chip.
    if (m_agcModeCombo) {
        const QSignalBlocker b(m_agcModeCombo);
        m_agcModeCombo->setCurrentIndex(qBound(0, m_settings.m_agcMode, 5));
    }
    // The A button belongs to the Auto sweep mode; in the Software AGC modes the loop owns
    // the VGA and pressing A must not pause it.
    if (m_autoButton) {
        m_autoButton->setEnabled(m_settings.m_agcMode == RTLSDRSettings::AGC_MODE_AUTO_SWEEP
                                 || m_sampleSource->isDeRunning());
    }
    // An API/preset switch to Auto sweep starts in the thread; pick up its progress here.
    if (m_settings.m_agcMode == RTLSDRSettings::AGC_MODE_AUTO_SWEEP
        && m_sampleSource->isDeRunning() && !m_deRequested) {
        m_deRequested = true;
        m_autoClock.restart();
        m_autoTimer.start();
    }
    // The stock Normal-view AGC checkbox reflects both tuner AGC loops being on.
    if (ui->agc) {
        const QSignalBlocker b(ui->agc);
        ui->agc->setChecked(lnaAgc && mixAgc);
    }

    // Keep the stock Gain slider (Normal view) in step with the LNA/MIX fields (Wide view).
    if (followChip) {
        displayGains();
    }
}

// ---- auto gain -------------------------------------------------------------------------
// Raises one stage at a time until the ADC starts clipping, then leaves that stage one step
// below the first clipping index. It measures what the panel measures (the clip counter), so
// it needs no extra instrumentation, and it never touches a stage it is not testing.

void RTLSDRGui::autoGainStart()
{
    if (!m_rawAccess) {
        if (m_rbTotal) m_rbTotal->setText(tr("librtlsdr: no register access"));
        return;
    }
    // Call the device directly: this action is not a setting, and sending it through the
    // settings queue was where the request kept getting lost. A second press stops the run and
    // keeps the best candidate measured so far, instead of restarting it and losing progress.
    if (m_sampleSource->isDeRunning()) {
        m_sampleSource->requestDeStop();
        if (m_autoButton) { m_autoButton->setText(tr("A")); }
        if (m_rbTotal)   { m_rbTotal->setText(tr("stopping")); }
    } else {
        // Auto gain sets manual LNA/MIX/VGA codes. Software AGC owns the VGA pin, so the
        // thread pauses the loop for the sweep (and restores it afterwards if it was on) and
        // runs the same full LNA/VGA/MIX sweep regardless of the loop state. The user's
        // Software AGC setting is preserved.
        m_deRequested = true;
        m_autoClock.restart();
        m_sampleSource->requestDeStart();
        // answer the press immediately; the progress timer reports each candidate
        if (m_autoButton) { m_autoButton->setText(tr("...")); }
        if (m_rbTotal)   { m_rbTotal->setText(tr("LNA 0/%1").arg(m_sampleSource->getDeTotal())); }
        m_autoTimer.start();
    }
}
