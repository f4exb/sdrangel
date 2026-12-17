///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2020-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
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

#include <QMessageBox>
#include <QFileDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include "feature/featureuiset.h"
#include "dsp/spectrumvis.h"
#include "gui/basicfeaturesettingsdialog.h"
#include "gui/glspectrum.h"
#include "gui/glscope.h"
#include "gui/dialpopup.h"
#include "gui/dialogpositioner.h"
#include "util/db.h"
#include "maincore.h"

#include "ui_demodanalyzergui.h"
#include "audioscopecanvas.h"
#include "demodanalyzer.h"
#include "demodanalyzergui.h"

DemodAnalyzerGUI* DemodAnalyzerGUI::create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature)
{
	DemodAnalyzerGUI* gui = new DemodAnalyzerGUI(pluginAPI, featureUISet, feature);
	return gui;
}

void DemodAnalyzerGUI::destroy()
{
	delete this;
}

void DemodAnalyzerGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();
	applySettings(true);
}

QByteArray DemodAnalyzerGUI::serialize() const
{
    return m_settings.serialize();
}

bool DemodAnalyzerGUI::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data))
    {
        m_feature->setWorkspaceIndex(m_settings.m_workspaceIndex);
        displaySettings();
        applySettings(true);
        return true;
    }
    else
    {
        resetToDefaults();
        return false;
    }
}

bool DemodAnalyzerGUI::handleMessage(const Message& message)
{
    if (DemodAnalyzer::MsgConfigureDemodAnalyzer::match(message))
    {
        qDebug("DemodAnalyzerGUI::handleMessage: DemodAnalyzer::MsgConfigureDemodAnalyzer");
        const DemodAnalyzer::MsgConfigureDemodAnalyzer& cfg = (DemodAnalyzer::MsgConfigureDemodAnalyzer&) message;

        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }

        blockApplySettings(true);
        ui->spectrumGUI->updateSettings();
        ui->scopeGUI->updateSettings();
        displaySettings();
        blockApplySettings(false);
        applyRealSpectrum();

        return true;
    }
    else if (DemodAnalyzer::MsgReportChannels::match(message))
    {
        qDebug("DemodAnalyzerGUI::handleMessage: DemodAnalyzer::MsgReportChannels");
        DemodAnalyzer::MsgReportChannels& report = (DemodAnalyzer::MsgReportChannels&) message;
        m_availableChannels = report.getAvailableChannels();
        updateChannelList();

        return true;
    }
    else if (DemodAnalyzer::MsgReportSampleRate::match(message))
    {
        DemodAnalyzer::MsgReportSampleRate& report = (DemodAnalyzer::MsgReportSampleRate&) message;
        int sampleRate = report.getSampleRate();
        qDebug("DemodAnalyzerGUI::handleMessage: DemodAnalyzer::MsgReportSampleRate: %d", sampleRate);
        ui->glSpectrum->setSampleRate(sampleRate/(1<<m_settings.m_log2Decim));
        m_scopeVis->setLiveRate(sampleRate/(1<<m_settings.m_log2Decim));
        displaySampleRate(sampleRate/(1<<m_settings.m_log2Decim));
        m_sampleRate = sampleRate;

        return true;
    }

	return false;
}

void DemodAnalyzerGUI::handleInputMessages()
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

void DemodAnalyzerGUI::onWidgetRolled(QWidget* widget, bool rollDown)
{
    (void) widget;
    (void) rollDown;

    RollupContents *rollupContents = getRollupContents();

    rollupContents->saveState(m_rollupState);
    applySettings();
}

DemodAnalyzerGUI::DemodAnalyzerGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent) :
	FeatureGUI(parent),
	ui(new Ui::DemodAnalyzerGUI),
	m_pluginAPI(pluginAPI),
    m_featureUISet(featureUISet),
    m_sampleRate(48000),
	m_doApplySettings(true),
    m_audioScopeCanvas(nullptr),
    m_audioScopeMode(nullptr),
    m_audioScopeZoom(nullptr),
    m_audioScopeDecay(nullptr),
    m_audioScopeDecayLabel(nullptr),
    m_audioScopeSegmentMs(nullptr),
    m_audioScopeGranularity(nullptr),
    m_audioScopeSmooth(nullptr),
    m_audioScopeTimer(nullptr),
    m_selectedChannel(nullptr)
{
    m_feature = feature;
	setAttribute(Qt::WA_DeleteOnClose, true);
    m_helpURL = "plugins/feature/demodanalyzer/readme.md";
    RollupContents *rollupContents = getRollupContents();
	ui->setupUi(rollupContents);
    rollupContents->arrangeRollups();
	connect(rollupContents, SIGNAL(widgetRolled(QWidget*,bool)), this, SLOT(onWidgetRolled(QWidget*,bool)));

    m_demodAnalyzer = reinterpret_cast<DemodAnalyzer*>(feature);
    m_demodAnalyzer->setMessageQueueToGUI(&m_inputMessageQueue);
    m_scopeVis = m_demodAnalyzer->getScopeVis();
    m_scopeVis->setGLScope(ui->glScope);
    m_spectrumVis = m_demodAnalyzer->getSpectrumVis();
	m_spectrumVis->setGLSpectrum(ui->glSpectrum);
    m_scopeVis->setSpectrumVis(m_spectrumVis);

    setupAudioScope();

    connect(this, SIGNAL(customContextMenuRequested(const QPoint &)), this, SLOT(onMenuDialogCalled(const QPoint &)));
    connect(getInputMessageQueue(), SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));

	connect(m_demodAnalyzer, &Feature::stateChanged, this, &DemodAnalyzerGUI::updateFeatureState);
	updateFeatureState();

	ui->spectrumGUI->setBuddies(m_spectrumVis, ui->glSpectrum);
	ui->scopeGUI->setBuddies(m_scopeVis->getInputMessageQueue(), m_scopeVis, ui->glScope);
    ui->glSpectrum->setCenterFrequency(0);
    ui->glSpectrum->setSampleRate(m_sampleRate/(1<<m_settings.m_log2Decim));
    m_scopeVis->setLiveRate(m_sampleRate/(1<<m_settings.m_log2Decim));
    displaySampleRate(m_sampleRate/(1<<m_settings.m_log2Decim));

	ui->glScope->connectTimer(MainCore::instance()->getMasterTimer());
	connect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick()));

    m_settings.setSpectrumGUI(ui->spectrumGUI);
    m_settings.setScopeGUI(ui->scopeGUI);
    m_settings.setRollupState(&m_rollupState);

    displaySettings();
    applyRealSpectrum();
	applySettings(true);
    makeUIConnections();
    DialPopup::addPopupsToChildDials(this);
    m_resizer.enableChildMouseTracking();
    m_demodAnalyzer->getAvailableChannelsReport();
}

DemodAnalyzerGUI::~DemodAnalyzerGUI()
{
	if (m_audioScopeTimer) {
		m_audioScopeTimer->stop();
	}
	delete ui;
}

void DemodAnalyzerGUI::setupAudioScope()
{
    RollupContents *rollupContents = getRollupContents();
    QWidget *audioScopeContainer = new QWidget(rollupContents);
    audioScopeContainer->setObjectName("audioScopeContainer");
    audioScopeContainer->setWindowTitle(tr("Audio Scope"));
    audioScopeContainer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    QVBoxLayout *layout = new QVBoxLayout(audioScopeContainer);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(3);

    QHBoxLayout *row1 = new QHBoxLayout();
    row1->setContentsMargins(0, 0, 0, 0);
    row1->setSpacing(4);
    row1->addWidget(new QLabel(tr("Mode"), audioScopeContainer));
    m_audioScopeMode = new QComboBox(audioScopeContainer);
    m_audioScopeMode->addItem(tr("L / R"));
    m_audioScopeMode->addItem(tr("90° Hilbert"));
    m_audioScopeMode->setToolTip(tr("L/R: X=left, Y=right. 90°: X=mid (L+R)/2, Y=90° phase-shifted mid via a constant-phase Hilbert FIR over the audio band."));
    row1->addWidget(m_audioScopeMode);
    row1->addSpacing(6);
    row1->addWidget(new QLabel(tr("Zoom"), audioScopeContainer));
    m_audioScopeZoom = new QDoubleSpinBox(audioScopeContainer);
    m_audioScopeZoom->setRange(0.25, 8.0);
    m_audioScopeZoom->setSingleStep(0.25);
    m_audioScopeZoom->setDecimals(2);
    m_audioScopeZoom->setFixedWidth(64);
    m_audioScopeZoom->setToolTip(tr("Trace magnification (mouse wheel / two-finger drag on the scope also zooms)"));
    row1->addWidget(m_audioScopeZoom);
    row1->addSpacing(6);
    row1->addWidget(new QLabel(tr("Decay"), audioScopeContainer));
    m_audioScopeDecay = new QSlider(Qt::Horizontal, audioScopeContainer);
    m_audioScopeDecay->setRange(2, 98);
    m_audioScopeDecay->setSingleStep(1);
    m_audioScopeDecay->setPageStep(10);
    m_audioScopeDecay->setMinimumWidth(60);
    m_audioScopeDecay->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_audioScopeDecay->setToolTip(tr("Brightness decay rate in s^-1: segments fade exponentially to zero. 50 s^-1 = 20 ms time constant."));
    row1->addWidget(m_audioScopeDecay, 1);
    m_audioScopeDecayLabel = new QLabel("50 /s", audioScopeContainer);
    m_audioScopeDecayLabel->setMinimumWidth(44);
    m_audioScopeDecayLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row1->addWidget(m_audioScopeDecayLabel);
    layout->addLayout(row1);

    QHBoxLayout *row2 = new QHBoxLayout();
    row2->setContentsMargins(0, 0, 0, 0);
    row2->setSpacing(4);
    row2->addWidget(new QLabel(tr("Length"), audioScopeContainer));
    m_audioScopeSegmentMs = new QSpinBox(audioScopeContainer);
    m_audioScopeSegmentMs->setRange(3, 85);
    m_audioScopeSegmentMs->setSingleStep(1);
    m_audioScopeSegmentMs->setSuffix(" ms");
    m_audioScopeSegmentMs->setFixedWidth(86);
    m_audioScopeSegmentMs->setToolTip(tr("How much audio each trace segment spans, in milliseconds (3..85 ms; default 21 ms)"));
    row2->addWidget(m_audioScopeSegmentMs);
    row2->addSpacing(6);
    row2->addWidget(new QLabel(tr("Granularity"), audioScopeContainer));
    m_audioScopeGranularity = new QSpinBox(audioScopeContainer);
    m_audioScopeGranularity->setRange(1, 32);
    m_audioScopeGranularity->setSingleStep(1);
    m_audioScopeGranularity->setSuffix(" smp");
    m_audioScopeGranularity->setFixedWidth(78);
    m_audioScopeGranularity->setToolTip(tr("Draw one point every N audio samples (1 = every sample; higher = coarser with fewer segments)"));
    row2->addWidget(m_audioScopeGranularity);
    row2->addSpacing(6);
    m_audioScopeSmooth = new QCheckBox(tr("Smooth"), audioScopeContainer);
    m_audioScopeSmooth->setChecked(true);
    m_audioScopeSmooth->setToolTip(tr("Cubic interpolation between samples (Catmull-Rom spline) for a smoother trace"));
    row2->addWidget(m_audioScopeSmooth);
    row2->addStretch(1);
    layout->addLayout(row2);

    m_audioScopeCanvas = new AudioScopeCanvas(audioScopeContainer);
    layout->addWidget(m_audioScopeCanvas, 1);
    rollupContents->arrangeRollups();

    auto setKey = [this](const char *key) {
        m_settingsKeys.append(key);
        applySettings();
    };
    connect(m_audioScopeMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, setKey](int index) {
        if (!m_doApplySettings) return;
        m_settings.m_audioScopeMode = (index == 1) ? 1 : 0;
        m_audioScopeCanvas->clearTrace();
        setKey("audioScopeMode");
    });
    connect(m_audioScopeZoom, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, setKey](double value) {
        if (!m_doApplySettings) return;
        m_settings.m_audioScopeZoom = value;
        m_audioScopeCanvas->clearTrace();
        setKey("audioScopeZoom");
    });
    connect(m_audioScopeDecay, &QSlider::valueChanged, this, [this, setKey](int value) {
        if (!m_doApplySettings) return;
        m_settings.m_audioScopeDecay = value;
        m_audioScopeDecayLabel->setText(QString("%1 /s").arg(value));
        setKey("audioScopeDecay");
    });
    connect(m_audioScopeSegmentMs, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, setKey](int value) {
        if (!m_doApplySettings) return;
        m_settings.m_audioScopeSegmentMs = value;
        m_audioScopeCanvas->clearTrace();
        setKey("audioScopeSegmentMs");
    });
    connect(m_audioScopeGranularity, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, setKey](int value) {
        if (!m_doApplySettings) return;
        m_settings.m_audioScopeGranularity = value;
        m_audioScopeCanvas->clearTrace();
        setKey("audioScopeGranularity");
    });
    connect(m_audioScopeSmooth, &QCheckBox::toggled, this, [this, setKey](bool checked) {
        if (!m_doApplySettings) return;
        m_settings.m_audioScopeSmooth = checked;
        m_audioScopeCanvas->clearTrace();
        setKey("audioScopeSmooth");
    });
    connect(m_audioScopeCanvas, &AudioScopeCanvas::zoomRequested, m_audioScopeZoom, &QDoubleSpinBox::setValue);

    displayAudioScopeSettings();
    m_audioScopeTimer = new QTimer(this);
    connect(m_audioScopeTimer, &QTimer::timeout, this, &DemodAnalyzerGUI::updateAudioScope);
    m_audioScopeTimer->start(33);
}

void DemodAnalyzerGUI::displayAudioScopeSettings()
{
    if (!m_audioScopeCanvas) {
        return;
    }
    const QSignalBlocker bm(m_audioScopeMode);
    const QSignalBlocker bz(m_audioScopeZoom);
    const QSignalBlocker bd(m_audioScopeDecay);
    const QSignalBlocker bl(m_audioScopeSegmentMs);
    const QSignalBlocker bg(m_audioScopeGranularity);
    const QSignalBlocker bs(m_audioScopeSmooth);
    m_audioScopeMode->setCurrentIndex(qBound(0, m_settings.m_audioScopeMode, 1));
    m_audioScopeZoom->setValue(qBound(0.25, m_settings.m_audioScopeZoom, 8.0));
    const int decay = qBound(2, m_settings.m_audioScopeDecay, 98);
    m_audioScopeDecay->setValue(decay);
    m_audioScopeDecayLabel->setText(QString("%1 /s").arg(decay));
    m_audioScopeSegmentMs->setValue(qBound(3, m_settings.m_audioScopeSegmentMs, 85));
    m_audioScopeGranularity->setValue(qBound(1, m_settings.m_audioScopeGranularity, 32));
    m_audioScopeSmooth->setChecked(m_settings.m_audioScopeSmooth);
    m_audioScopeCanvas->setView(m_settings.m_audioScopeZoom, m_settings.m_audioScopeMode, decay, m_settings.m_audioScopeSmooth);
}

void DemodAnalyzerGUI::updateAudioScope()
{
    if (!m_audioScopeCanvas || !m_demodAnalyzer) {
        return;
    }
    AudioScopeProcessor *processor = m_demodAnalyzer->getAudioScopeProcessor();
    processor->advanceTrace();
    QVector<QVector<QPointF>> segments;
    processor->takeSegments(segments);
    if (!segments.isEmpty()) {
        m_audioScopeCanvas->addSegments(segments);
    }
    m_audioScopeCanvas->setView(m_settings.m_audioScopeZoom, m_settings.m_audioScopeMode, m_settings.m_audioScopeDecay, m_settings.m_audioScopeSmooth);
}

void DemodAnalyzerGUI::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void DemodAnalyzerGUI::setWorkspaceIndex(int index)
{
    m_settings.m_workspaceIndex = index;
    m_feature->setWorkspaceIndex(index);
}

void DemodAnalyzerGUI::displaySettings()
{
    setTitleColor(m_settings.m_rgbColor);
    setWindowTitle(m_settings.m_title);
    setTitle(m_settings.m_title);
    blockApplySettings(true);
    ui->log2Decim->setCurrentIndex(m_settings.m_log2Decim);
    ui->realSpectrum->setChecked(m_settings.m_realSpectrum);
    ui->record->setChecked(m_settings.m_recordToFile);
    ui->fileNameText->setText(m_settings.m_fileRecordName);
    ui->showFileDialog->setEnabled(!m_settings.m_recordToFile);
    ui->recordSilenceTime->setValue(m_settings.m_recordSilenceTime);
    ui->recordSilenceText->setText(tr("%1").arg(m_settings.m_recordSilenceTime / 10.0, 0, 'f', 1));
    displayAudioScopeSettings();
    getRollupContents()->restoreState(m_rollupState);
    blockApplySettings(false);
}

void DemodAnalyzerGUI::displaySampleRate(int sampleRate)
{
	QString s = QString::number(sampleRate/1000.0, 'f', 1);
	ui->sinkSampleRateText->setText(tr("%1 kS/s").arg(s));
}

void DemodAnalyzerGUI::updateChannelList()
{
    ui->channels->blockSignals(true);
    ui->channels->clear();

    AvailableChannelOrFeatureList::const_iterator it = m_availableChannels.begin();
    int selectedItem = -1;

    for (int i = 0; it != m_availableChannels.end(); ++it, i++)
    {
        ui->channels->addItem(it->getLongId());

        if (it->m_object == m_selectedChannel) {
            selectedItem = i;
        }
    }

    ui->channels->blockSignals(false);

    if (m_availableChannels.size() > 0)
    {
        if (selectedItem >= 0) {
            ui->channels->setCurrentIndex(selectedItem);
        } else {
            ui->channels->setCurrentIndex(0);
        }
    }
}

void DemodAnalyzerGUI::onMenuDialogCalled(const QPoint &p)
{
    if (m_contextMenuType == ContextMenuType::ContextMenuChannelSettings)
    {
        BasicFeatureSettingsDialog dialog(this);
        dialog.setTitle(m_settings.m_title);
        dialog.setUseReverseAPI(m_settings.m_useReverseAPI);
        dialog.setReverseAPIAddress(m_settings.m_reverseAPIAddress);
        dialog.setReverseAPIPort(m_settings.m_reverseAPIPort);
        dialog.setReverseAPIFeatureSetIndex(m_settings.m_reverseAPIFeatureSetIndex);
        dialog.setReverseAPIFeatureIndex(m_settings.m_reverseAPIFeatureIndex);
        dialog.setDefaultTitle(m_displayedName);

        dialog.move(p);
        new DialogPositioner(&dialog, false);
        dialog.exec();

        m_settings.m_title = dialog.getTitle();
        m_settings.m_useReverseAPI = dialog.useReverseAPI();
        m_settings.m_reverseAPIAddress = dialog.getReverseAPIAddress();
        m_settings.m_reverseAPIPort = dialog.getReverseAPIPort();
        m_settings.m_reverseAPIFeatureSetIndex = dialog.getReverseAPIFeatureSetIndex();
        m_settings.m_reverseAPIFeatureIndex = dialog.getReverseAPIFeatureIndex();

        setTitle(m_settings.m_title);
        setTitleColor(m_settings.m_rgbColor);

        m_settingsKeys.append("title");
        m_settingsKeys.append("rgbColor");
        m_settingsKeys.append("useReverseAPI");
        m_settingsKeys.append("reverseAPIAddress");
        m_settingsKeys.append("reverseAPIPort");
        m_settingsKeys.append("reverseAPIFeatureSetIndex");
        m_settingsKeys.append("reverseAPIFeatureIndex");

        applySettings();
    }

    resetContextMenuType();
}

void DemodAnalyzerGUI::on_startStop_toggled(bool checked)
{
    if (m_doApplySettings)
    {
        if (m_audioScopeCanvas) {
            m_audioScopeCanvas->clearTrace();
        }
        DemodAnalyzer::MsgStartStop *message = DemodAnalyzer::MsgStartStop::create(checked);
        m_demodAnalyzer->getInputMessageQueue()->push(message);
    }
}

void DemodAnalyzerGUI::on_channels_currentIndexChanged(int index)
{
    if ((index >= 0) && (index < m_availableChannels.size()))
    {
        m_selectedChannel = m_availableChannels[index].m_object;
        if (m_audioScopeCanvas) {
            m_audioScopeCanvas->clearTrace();
        }
        DemodAnalyzer::MsgSelectChannel *msg = DemodAnalyzer::MsgSelectChannel::create(m_selectedChannel);
        m_demodAnalyzer->getInputMessageQueue()->push(msg);
    }
}

void DemodAnalyzerGUI::on_channelApply_clicked()
{
    if (ui->channels->count() > 0) {
        on_channels_currentIndexChanged(ui->channels->currentIndex());
    }
}

void DemodAnalyzerGUI::applyRealSpectrum()
{
    // A real signal's spectrum is symmetric: show its positive half, 0 to half the sample rate, as
    // the SSB demodulator does: the scope feeds the spectrum its positive frequencies only, the
    // spectrum settings carry the flag (for the web socket spectrum) and the view sets its scale
    m_scopeVis->setSSBSpectrum(m_settings.m_realSpectrum);
    SpectrumSettings spectrumSettings = m_spectrumVis->getSettings();
    spectrumSettings.m_ssb = m_settings.m_realSpectrum;
    m_spectrumVis->getInputMessageQueue()->push(SpectrumVis::MsgConfigureSpectrumVis::create(spectrumSettings, false));
    ui->glSpectrum->setLsbDisplay(false);
    ui->glSpectrum->setSsbSpectrum(m_settings.m_realSpectrum);
}

void DemodAnalyzerGUI::on_realSpectrum_toggled(bool checked)
{
    m_settings.m_realSpectrum = checked;
    applyRealSpectrum();
    m_settingsKeys.append("realSpectrum");
    applySettings();
}

void DemodAnalyzerGUI::on_log2Decim_currentIndexChanged(int index)
{
    if ((index < 0) || (index > 6)) {
        return;
    }

    m_settings.m_log2Decim = index;
    ui->glSpectrum->setSampleRate(m_sampleRate/(1<<m_settings.m_log2Decim));
    m_scopeVis->setLiveRate(m_sampleRate/(1<<m_settings.m_log2Decim));
    displaySampleRate(m_sampleRate/(1<<m_settings.m_log2Decim));
    m_settingsKeys.append("log2Decim");
    applySettings();
}

void DemodAnalyzerGUI::on_record_toggled(bool checked)
{
    ui->showFileDialog->setEnabled(!checked);
    m_settings.m_recordToFile = checked;
    m_settingsKeys.append("recordToFile");
    applySettings();
}

void DemodAnalyzerGUI::on_showFileDialog_clicked(bool checked)
{
    (void) checked;
    QFileDialog fileDialog(
        this,
        tr("Save record file"),
        m_settings.m_fileRecordName,
        tr("WAV Files (*.wav)")
    );

    fileDialog.setOptions(QFileDialog::DontUseNativeDialog);
    fileDialog.setFileMode(QFileDialog::AnyFile);
    QStringList fileNames;

    if (fileDialog.exec())
    {
        fileNames = fileDialog.selectedFiles();

        if (fileNames.size() > 0)
        {
            m_settings.m_fileRecordName = fileNames.at(0);
		    ui->fileNameText->setText(m_settings.m_fileRecordName);
            m_settingsKeys.append("fileRecordName");
            applySettings();
        }
    }
}

void DemodAnalyzerGUI::on_recordSilenceTime_valueChanged(int value)
{
    m_settings.m_recordSilenceTime = value;
    ui->recordSilenceText->setText(tr("%1").arg(value / 10.0, 0, 'f', 1));
    m_settingsKeys.append("recordSilenceTime");
    applySettings();
}

void DemodAnalyzerGUI::tick()
{
	m_channelPowerAvg(m_demodAnalyzer->getMagSqAvg());
	double powDb = CalcDb::dbPower((double) m_channelPowerAvg);
	ui->channelPower->setText(tr("%1 dB").arg(powDb, 0, 'f', 1));
}

void DemodAnalyzerGUI::updateFeatureState()
{
    updateStartStopButton(ui->startStop);
}

void DemodAnalyzerGUI::applySettings(bool force)
{
	if (m_doApplySettings)
	{
	    DemodAnalyzer::MsgConfigureDemodAnalyzer* message = DemodAnalyzer::MsgConfigureDemodAnalyzer::create( m_settings, m_settingsKeys, force);
	    m_demodAnalyzer->getInputMessageQueue()->push(message);
	}

    m_settingsKeys.clear();
}

void DemodAnalyzerGUI::makeUIConnections()
{
	QObject::connect(ui->startStop, &ButtonSwitch::toggled, this, &DemodAnalyzerGUI::on_startStop_toggled);
	QObject::connect(ui->channels, qOverload<int>(&QComboBox::currentIndexChanged), this, &DemodAnalyzerGUI::on_channels_currentIndexChanged);
	QObject::connect(ui->channelApply, &QPushButton::clicked, this, &DemodAnalyzerGUI::on_channelApply_clicked);
	QObject::connect(ui->log2Decim, qOverload<int>(&QComboBox::currentIndexChanged), this, &DemodAnalyzerGUI::on_log2Decim_currentIndexChanged);
	QObject::connect(ui->realSpectrum, &ButtonSwitch::toggled, this, &DemodAnalyzerGUI::on_realSpectrum_toggled);
    QObject::connect(ui->record, &ButtonSwitch::toggled, this, &DemodAnalyzerGUI::on_record_toggled);
    QObject::connect(ui->showFileDialog, &QPushButton::clicked, this, &DemodAnalyzerGUI::on_showFileDialog_clicked);
    QObject::connect(ui->recordSilenceTime, &QSlider::valueChanged, this, &DemodAnalyzerGUI::on_recordSilenceTime_valueChanged);
}
