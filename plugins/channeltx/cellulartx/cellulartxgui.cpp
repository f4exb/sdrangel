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

#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

#include "device/deviceuiset.h"
#include "gui/basicchannelsettingsdialog.h"
#include "gui/dialogpositioner.h"
#include "gui/rollupcontents.h"
#include "maincore.h"
#include "plugin/pluginapi.h"

#include "carriertable.h"
#include "carrierradio.h"
#include "cellularopen.h"
#include "cellulartx.h"
#include "cellulartxgui.h"

namespace
{

// carrier ids are network * 10000 + channel number
const int kIdStride = 10000;
const double kAudioRate = 48000.0;

} // namespace

CellularTxGUI* CellularTxGUI::create(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSource *txChannel)
{
    return new CellularTxGUI(pluginAPI, deviceUISet, txChannel);
}

void CellularTxGUI::destroy()
{
    delete this;
}

CellularTxGUI::CellularTxGUI(PluginAPI* pluginAPI, DeviceUISet *deviceUISet, BasebandSampleSource *txChannel, QWidget* parent) :
    ChannelGUI(parent),
    m_pluginAPI(pluginAPI),
    m_deviceUISet(deviceUISet),
    m_channelMarker(this),
    m_tickCount(0)
{
    setAttribute(Qt::WA_DeleteOnClose, true);
    m_helpURL = "plugins/channeltx/cellulartx/readme.md";
    m_cellularTx = reinterpret_cast<CellularTx*>(txChannel);
    m_cellularTx->setMessageQueueToGUI(getInputMessageQueue());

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
    m_carriers = new CellularCarrierTable(carriers, false);
    layout->addWidget(m_carriers);
    carriers->setMinimumHeight(60);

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

CellularTxGUI::~CellularTxGUI()
{
    disconnect(&MainCore::instance()->getMasterTimer(), SIGNAL(timeout()), this, SLOT(tick()));
}

void CellularTxGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();
}

QByteArray CellularTxGUI::serialize() const
{
    return m_settings.serialize();
}

bool CellularTxGUI::deserialize(const QByteArray& data)
{
    const bool ok = m_settings.deserialize(data);

    displaySettings();
    return ok;
}

void CellularTxGUI::displaySettings()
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

void CellularTxGUI::handleInputMessages()
{
    Message* message;

    while ((message = getInputMessageQueue()->pop())) {
        delete message;
    }
}

void CellularTxGUI::onWidgetRolled(QWidget* widget, bool rollDown)
{
    (void) widget;
    (void) rollDown;
    getRollupContents()->saveState(m_rollupState);
}

void CellularTxGUI::onMenuDialogCalled(const QPoint& p)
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
void CellularTxGUI::fitHeight()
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

void CellularTxGUI::resizeEvent(QResizeEvent *event)
{
    ChannelGUI::resizeEvent(event);
    m_carriers->setCompact(width() < CellularCarrierTable::kCompactWidth);   // its rows come with the next tick
    fitHeight();
}

void CellularTxGUI::tick()
{
    if (++m_tickCount % 10 != 0) {          // twice a second
        return;
    }

    const CellularTx::Status status = m_cellularTx->status();
    const double centre = static_cast<double>(m_cellularTx->getDeviceCenterFrequency());
    QString span = QString("%1 MHz, %2 kS/s").arg(centre / 1e6, 0, 'f', 4).arg(status.sampleRate / 1e3, 0, 'f', 1);

    if (status.sampleRate <= 0.0 || !status.running) {
        span = "The device is not running";
    } else if (!status.supported) {
        span += QString(" - not usable: the rate has to be at least %1 kS/s").arg(modemcellular::CarrierRadio::kMinRate / 1e3, 0, 'f', 0);
    } else if (status.carriers.empty() && status.idle.empty()) {
        span += " - no carriers: start a network in the Cellular feature";
    } else {
        span += QString(", lead %1 ms").arg(status.lead / kAudioRate * 1e3, 0, 'f', 0);
    }
    // the queues ran over while transmitting: only then
    if (status.resets > 0) {
        span += QString(", %1 restarts").arg(status.resets);
    }
    m_span->setText(span);
    m_span->setToolTip(QString("%1 blocks of the network's audio, %2 queue restarts (more than 0.5 s over the lead)")
        .arg(status.batches).arg(status.resets));

    const std::map<int, QString> names = m_cellularTx->networkNames();
    const std::map<int, QString> types = m_cellularTx->carrierTypes();
    const std::map<int, QString> states = m_cellularTx->carrierStates();
    const std::map<int, modemcellular::WireSpeech::Carrier> speech = m_cellularTx->speech();
    std::vector<CellularCarrierView> views;
    const auto view = [&](const modemcellular::CarrierTuning& t, bool transmitted, size_t queue) {
        CellularCarrierView v;
        v.frequency = centre + t.offset;
        const int network = t.id / kIdStride;
        const auto name = names.find(network);
        const auto type = types.find(t.id);
        v.id = t.id;
        v.network = name != names.end() && !name->second.isEmpty() ? name->second : QString("Network %1").arg(network);
        v.type = type != types.end() ? type->second : QString();
        const auto s = speech.find(t.id);
        v.hasSpeech = s != speech.end();
        if (v.hasSpeech) {
            v.speech = s->second;
        }
        // not keyed: grey; keyed: red (the control channel's stream, a voice channel's tones); a call's
        // speech on it: green
        v.state = !transmitted ? CellularCarrierView::State::Idle
            : (v.hasSpeech && v.speech.live) ? CellularCarrierView::State::Call : CellularCarrierView::State::Transmitted;
        QStringList tip;
        tip << QString("%1, channel %2 %3").arg(v.network).arg(t.id % kIdStride).arg(v.type).trimmed();
        const auto state = states.find(t.id);
        v.stateText = state != states.end() ? state->second : QString();
        if (!v.stateText.isEmpty()) {
            tip << QString("Now: %1").arg(v.stateText);
        }
        tip << QString("%1 kHz from the centre").arg(t.offset / 1e3, 0, 'f', 1);
        if (transmitted)
        {
            const uint64_t empty = queue < status.underruns.size() ? status.underruns[queue] : 0;
            // the mark only while it happens: empty reads (the network's audio came late: a gap on
            // the air) in the last 10 s, not those of the start
            std::deque<uint64_t>& history = m_empties[t.id];
            history.push_back(empty);
            if (history.size() > 20) {
                history.pop_front();
            }
            const uint64_t recent = empty - history.front();
            tip << QString("Transmitted: %1 ms queued; late audio (a gap on the air): %2 times in the last 10 s, %3 since the start")
                .arg(queue < status.fill.size() ? status.fill[queue] / kAudioRate * 1e3 : 0.0, 0, 'f', 0).arg(recent).arg(empty);
            v.warn = recent > 0;
            v.measure = QString("%1 ms").arg(queue < status.fill.size() ? status.fill[queue] / kAudioRate * 1e3 : 0.0, 0, 'f', 0);
            if (recent > 0) {
                v.measure += QString(", %1 late").arg(recent);
            }
        }
        else
        {
            tip << "Idle: not transmitted now";
        }
        if (v.hasSpeech) {
            tip << cellularSpeechText(v.speech, "To the phone");
        }
        v.tooltip = tip.join("\n");
        views.push_back(v);
    };
    for (size_t i = 0; i < status.carriers.size(); i++) {
        view(status.carriers[i], true, i);
    }
    for (const modemcellular::CarrierTuning& t : status.idle) {
        view(t, false, 0);
    }
    if (m_carriers->setViews(views)) {
        fitHeight();        // other rows: their height
    }
}
