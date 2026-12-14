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

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

#include "device/deviceuiset.h"
#include "dsp/scopevis.h"
#include "gui/basicchannelsettingsdialog.h"
#include "gui/dialogpositioner.h"
#include "gui/glscope.h"
#include "gui/glscopegui.h"
#include "gui/rollupcontents.h"
#include "maincore.h"
#include "plugin/pluginapi.h"

#include "carriertable.h"
#include "carrierradio.h"
#include "cellularopen.h"
#include "cellularrx.h"
#include "cellularrxgui.h"

namespace
{

// carrier ids are network * 10000 + channel number
const int kIdStride = 10000;

} // namespace

CellularRxGUI* CellularRxGUI::create(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSink *rxChannel)
{
    return new CellularRxGUI(pluginAPI, deviceUISet, rxChannel);
}

void CellularRxGUI::destroy()
{
    delete this;
}

CellularRxGUI::CellularRxGUI(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSink *rxChannel, QWidget* parent) :
    ChannelGUI(parent),
    m_pluginAPI(pluginAPI),
    m_deviceUISet(deviceUISet),
    m_channelMarker(this),
    m_tickCount(0)
{
    setAttribute(Qt::WA_DeleteOnClose, true);
    m_helpURL = "plugins/channelrx/cellularrx/readme.md";
    m_cellularRx = reinterpret_cast<CellularRx*>(rxChannel);
    m_cellularRx->setMessageQueueToGUI(getInputMessageQueue());

    RollupContents *rollupContents = getRollupContents();
    QWidget *carriers = new QWidget(rollupContents);
    carriers->setObjectName("carriers");
    carriers->setWindowTitle("Carriers");
    QVBoxLayout *layout = new QVBoxLayout(carriers);
    layout->setContentsMargins(3, 3, 3, 3);
    // the button that opens the Cellular feature (as the paging channels open the Message Center), then the span
    QHBoxLayout *top = new QHBoxLayout();
    QToolButton *openCellular = new QToolButton(carriers);
    CellularOpen::setupButton(openCellular);
    top->addWidget(openCellular, 0, Qt::AlignTop);
    m_span = new QLabel(carriers);
    m_span->setWordWrap(true);
    top->addWidget(m_span, 1);
    layout->addLayout(top);
    // one row per carrier
    m_carriers = new CellularCarrierTable(carriers, true);
    layout->addWidget(m_carriers);
    carriers->setMinimumHeight(60);

    // the scope of one carrier, as the paging demodulator's: two signals to its channels; closed at
    // the start
    m_scopeWidget = new QWidget(rollupContents);
    m_scopeWidget->setObjectName("scope");
    m_scopeWidget->setWindowTitle("Scope");
    QVBoxLayout *scopeLayout = new QVBoxLayout(m_scopeWidget);
    scopeLayout->setContentsMargins(3, 3, 3, 3);
    QHBoxLayout *choice = new QHBoxLayout();
    m_scopeCarrier = new QComboBox(m_scopeWidget);
    m_scopeCarrier->setToolTip("The carrier the scope shows");
    m_scopeSignal1 = new QComboBox(m_scopeWidget);
    m_scopeSignal2 = new QComboBox(m_scopeWidget);
    for (int signal = 0; signal < CellularRxBaseband::ScopeSignalCount; signal++)
    {
        m_scopeSignal1->addItem(CellularRxBaseband::scopeSignalName(signal));
        m_scopeSignal2->addItem(CellularRxBaseband::scopeSignalName(signal));
    }
    // FM first: its level is the frequency offset (0.1 = 1 kHz), its swing the deviation
    m_scopeSignal1->setCurrentIndex(CellularRxBaseband::ScopeFm);
    m_scopeSignal2->setCurrentIndex(CellularRxBaseband::ScopeMagSq);
    const QString signalTip = "FM: the discriminator, 1 = 10 kHz deviation (where it sits: the frequency offset; "
        "its swing: the deviation). MagSq: the carrier's power. I and Q: the carrier after its channel filter "
        "(full scale 1; in XY a circle for an FM carrier of constant level)";
    m_scopeSignal1->setToolTip("Scope channel 1 (X in XY). " + signalTip);
    m_scopeSignal2->setToolTip("Scope channel 2 (Y in XY). " + signalTip);
    choice->addWidget(new QLabel("Carrier", m_scopeWidget));
    choice->addWidget(m_scopeCarrier, 1);
    choice->addWidget(new QLabel("Ch 1", m_scopeWidget));
    choice->addWidget(m_scopeSignal1, 1);
    choice->addWidget(new QLabel("Ch 2", m_scopeWidget));
    choice->addWidget(m_scopeSignal2, 1);
    scopeLayout->addLayout(choice);
    m_glScope = new GLScope(m_scopeWidget);
    m_glScope->setMinimumHeight(200);
    m_scopeGUI = new GLScopeGUI(m_scopeWidget);
    scopeLayout->addWidget(m_glScope, 1);
    scopeLayout->addWidget(m_scopeGUI);
    ScopeVis *scopeVis = m_cellularRx->getScopeSink();
    scopeVis->setGLScope(m_glScope);
    scopeVis->setLiveRate(static_cast<int>(modemcellular::CarrierRadio::kAudioRate));
    m_glScope->connectTimer(MainCore::instance()->getMasterTimer());
    m_scopeGUI->setBuddies(scopeVis->getInputMessageQueue(), scopeVis, m_glScope);
    m_scopeGUI->setSampleRate(static_cast<int>(modemcellular::CarrierRadio::kAudioRate));
    // channel 1 (real) and channel 2 (imaginary) as two traces, as the AIS demodulator sets them.
    // Shown: channel 1 in time, 10 ms, triggered on its rising edge through 0: FM first, which
    // shows the frequency offset and the deviation (the XY of I and Q is a circle for FM: little to see)
    {
        GLScopeSettings::TraceData traceX, traceY;
        traceX.m_projectionType = Projector::ProjectionReal;
        traceX.m_amp = 1.0;
        traceX.m_ofs = 0.0;
        traceY.m_projectionType = Projector::ProjectionImag;
        traceY.m_amp = 1.0;
        traceY.m_ofs = 0.0;
        m_scopeGUI->changeTrace(0, traceX);
        m_scopeGUI->addTrace(traceY);
        m_scopeGUI->setDisplayMode(GLScopeSettings::DisplayX);
        m_scopeGUI->focusOnTrace(0);
        GLScopeSettings::TriggerData trigger;
        trigger.m_projectionType = Projector::ProjectionReal;
        trigger.m_triggerLevel = 0.0;
        trigger.m_triggerLevelCoarse = 0;
        trigger.m_triggerLevelFine = 0;
        trigger.m_triggerPositiveEdge = true;
        m_scopeGUI->changeTrigger(0, trigger);
        m_scopeGUI->focusOnTrigger(0);
        m_scopeGUI->setTimeBase(10);
    }
    m_scopeWidget->hide();
    connect(m_scopeCarrier, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { applyScope(); });
    connect(m_scopeSignal1, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { applyScope(); });
    connect(m_scopeSignal2, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { applyScope(); });

    setSizePolicy(rollupContents->sizePolicy());
    rollupContents->arrangeRollups();
    connect(rollupContents, SIGNAL(widgetRolled(QWidget*,bool)), this, SLOT(onWidgetRolled(QWidget*,bool)));
    connect(this, SIGNAL(customContextMenuRequested(const QPoint &)), this, SLOT(onMenuDialogCalled(const QPoint &)));
    connect(getInputMessageQueue(), SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));
    connect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick())); // 50 ms

    m_channelMarker.blockSignals(true);
    m_channelMarker.setColor(QColor::fromRgb(m_settings.m_rgbColor));
    m_channelMarker.setBandwidth(0);
    m_channelMarker.setCenterFrequency(0);
    m_channelMarker.setTitle(m_settings.m_title);
    m_channelMarker.blockSignals(false);
    m_channelMarker.setVisible(false);
    m_settings.setRollupState(&m_rollupState);

    displaySettings();
    sizeToContents();
    m_resizer.enableChildMouseTracking();
}

CellularRxGUI::~CellularRxGUI()
{
    disconnect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick()));
    // the channel may stay: nothing taps the carrier, nothing draws into the scope that goes
    m_cellularRx->setScope(-1, 0, 0);
    m_cellularRx->getScopeSink()->setGLScope(nullptr);
}

void CellularRxGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();
}

QByteArray CellularRxGUI::serialize() const
{
    return m_settings.serialize();
}

bool CellularRxGUI::deserialize(const QByteArray& data)
{
    const bool ok = m_settings.deserialize(data);

    displaySettings();
    return ok;
}

void CellularRxGUI::displaySettings()
{
    m_channelMarker.blockSignals(true);
    m_channelMarker.setTitle(m_settings.m_title);
    m_channelMarker.blockSignals(false);
    m_channelMarker.setColor(QColor::fromRgb(m_settings.m_rgbColor));
    setTitleColor(QColor::fromRgb(m_settings.m_rgbColor));
    setWindowTitle(m_settings.m_title);
    setTitle(m_settings.m_title);
    getRollupContents()->restoreState(m_rollupState);
}

void CellularRxGUI::handleInputMessages()
{
    Message* message;

    while ((message = getInputMessageQueue()->pop())) {
        delete message;
    }
}

void CellularRxGUI::onWidgetRolled(QWidget* widget, bool rollDown)
{
    (void) widget;
    (void) rollDown;
    getRollupContents()->saveState(m_rollupState);
    applyScope();                   // the scope runs only while it is open
}

// the carriers of the stream in the scope's list; the chosen one stays while it is there
void CellularRxGUI::fillScopeCarriers(const CellularRxBaseband::Status& status)
{
    const QVariant chosen = m_scopeCarrier->currentData();
    QStringList now;
    for (const modemcellular::CarrierTuning& t : status.carriers) {
        now.append(QString::number(t.id));
    }
    QStringList shown;
    for (int i = 0; i < m_scopeCarrier->count(); i++) {
        shown.append(QString::number(m_scopeCarrier->itemData(i).toInt()));
    }
    if (now == shown) {
        return;
    }
    const std::map<int, QString> types = m_cellularRx->carrierTypes();
    m_scopeCarrier->blockSignals(true);
    m_scopeCarrier->clear();
    for (const modemcellular::CarrierTuning& t : status.carriers)
    {
        const auto type = types.find(t.id);
        m_scopeCarrier->addItem(QString("%1 %2").arg(t.id % kIdStride).arg(type != types.end() ? type->second : QString()).trimmed(), t.id);
    }
    const int at = chosen.isValid() ? m_scopeCarrier->findData(chosen) : -1;
    m_scopeCarrier->setCurrentIndex(at >= 0 ? at : 0);
    m_scopeCarrier->blockSignals(false);
    applyScope();
}

void CellularRxGUI::applyScope()
{
    const CellularRxBaseband::Status status = m_cellularRx->status();
    const int id = m_scopeCarrier->currentData().toInt();
    int carrier = -1;
    for (size_t i = 0; i < status.carriers.size(); i++)
    {
        if (status.carriers[i].id == id) {
            carrier = static_cast<int>(i);
        }
    }
    m_cellularRx->setScope(m_scopeWidget->isVisible() ? carrier : -1, m_scopeSignal1->currentIndex(), m_scopeSignal2->currentIndex());
}

void CellularRxGUI::onMenuDialogCalled(const QPoint& p)
{
    if (m_contextMenuType == ContextMenuType::ContextMenuChannelSettings)
    {
        BasicChannelSettingsDialog dialog(&m_channelMarker, this);
        dialog.setDefaultTitle(m_displayedName);
        dialog.move(p);
        new DialogPositioner(&dialog, true);
        dialog.exec();

        m_settings.m_rgbColor = m_channelMarker.getColor().rgb();
        m_settings.m_title = m_channelMarker.getTitle();
        setWindowTitle(m_settings.m_title);
        setTitle(m_settings.m_title);
        setTitleColor(m_settings.m_rgbColor);
    }

    resetContextMenuType();
}

// the table is as high as its rows: the window takes that height
// (SDRangel fits a channel window to its contents only when a section rolls up or down)
void CellularRxGUI::fitHeight()
{
    getRollupContents()->arrangeRollups();
    sizeToContents();
    if (isMaximized()) {
        return;
    }
    const int h = std::max(minimumHeight(), std::min(height(), maximumHeight()));
    if (h != height()) {
        resize(width(), h);
    }
}

void CellularRxGUI::resizeEvent(QResizeEvent *event)
{
    ChannelGUI::resizeEvent(event);
    m_carriers->setCompact(width() < CellularCarrierTable::kCompactWidth);   // its rows come with the next tick
    fitHeight();
}

void CellularRxGUI::tick()
{
    if (++m_tickCount % 10 != 0) {          // twice a second
        return;
    }

    const CellularRxBaseband::Status status = m_cellularRx->status();
    const double centre = static_cast<double>(m_cellularRx->getDeviceCenterFrequency());
    QString span = QString("%1 MHz, %2 kS/s").arg(centre / 1e6, 0, 'f', 4).arg(status.sampleRate / 1e3, 0, 'f', 1);

    if (status.sampleRate <= 0.0 || !m_cellularRx->deviceRunning()) {
        span = "The device is not running";
    } else if (!status.supported) {
        span += QString(" - not usable: the rate has to be at least %1 kS/s").arg(modemcellular::CarrierRadio::kMinRate / 1e3, 0, 'f', 0);
    } else if (status.carriers.empty()) {
        span += " - no carriers: start a network in the Cellular feature";
    }
    m_span->setText(span);
    m_span->setToolTip(QString("%1 blocks received").arg(status.batches));
    fillScopeCarriers(status);

    const std::map<int, QString> names = m_cellularRx->networkNames();
    const std::map<int, QString> types = m_cellularRx->carrierTypes();
    const std::map<int, QString> states = m_cellularRx->carrierStates();
    const std::map<int, modemcellular::WireSpeech::Carrier> speech = m_cellularRx->speech();
    std::vector<CellularCarrierView> views;
    for (size_t i = 0; i < status.carriers.size(); i++)
    {
        const modemcellular::CarrierTuning& t = status.carriers[i];
        CellularCarrierView v;
        v.frequency = centre + t.offset;
        const int network = t.id / kIdStride;
        const auto name = names.find(network);
        const auto type = types.find(t.id);
        v.id = t.id;
        v.network = name != names.end() && !name->second.isEmpty() ? name->second : QString("Network %1").arg(network);
        v.type = type != types.end() ? type->second : QString();
        v.hasLevel = i < status.levels.size();
        v.levelDb = v.hasLevel ? status.levels[i] : -100.0f;
        const auto s = speech.find(t.id);
        v.hasSpeech = s != speech.end();
        if (v.hasSpeech) {
            v.speech = s->second;
        }
        QStringList tip;
        tip << QString("%1, channel %2 %3").arg(v.network).arg(t.id % kIdStride).arg(v.type).trimmed();
        const auto state = states.find(t.id);
        v.stateText = state != states.end() ? state->second : QString();
        // a call on it: green; a channel nobody sends on now: grey; else it listens
        v.state = v.hasSpeech && v.speech.live ? CellularCarrierView::State::Call
            : v.stateText == modemcellular::WireNames::noCall() ? CellularCarrierView::State::Idle : CellularCarrierView::State::Listening;
        if (!v.stateText.isEmpty()) {
            tip << QString("Now: %1").arg(v.stateText);
        }
        tip << QString("%1 kHz from the centre").arg(t.offset / 1e3, 0, 'f', 1);
        tip << QString("Received: %1 dB").arg(v.levelDb, 0, 'f', 1);
        if (v.hasSpeech) {
            tip << cellularSpeechText(v.speech, "From the phone");
        }
        v.tooltip = tip.join("\n");
        views.push_back(v);
    }
    if (m_carriers->setViews(views)) {
        fitHeight();        // other rows: their height
    }
}
