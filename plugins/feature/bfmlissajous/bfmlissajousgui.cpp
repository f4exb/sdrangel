///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

#include "feature/featureuiset.h"

#include "bfmlissajous.h"
#include "bfmlissajousgui.h"

LissajousCanvas::LissajousCanvas(QWidget *parent) :
    QWidget(parent),
    m_zoom(2.0),
    m_mode(0)
{
    setObjectName("lissajousCanvas");
    setMinimumSize(320, 300);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAutoFillBackground(false);
}

void LissajousCanvas::setTrace(const QVector<QPointF>& points, double zoom, int mode)
{
    m_points = points;
    m_zoom = zoom;
    m_mode = mode;
    update();
}

void LissajousCanvas::wheelEvent(QWheelEvent *event)
{
    double delta = 0.0;
    if (event->angleDelta().y() != 0) {
        delta = event->angleDelta().y() / 120.0;
    } else if (event->pixelDelta().y() != 0) {
        delta = event->pixelDelta().y() / 30.0;
    }
    if (delta != 0.0) {
        const double zoom = qBound(0.25, m_zoom * std::pow(1.25, delta), 8.0);
        emit zoomRequested(zoom);
        event->accept();
    } else {
        QWidget::wheelEvent(event);
    }
}

bool LissajousCanvas::event(QEvent *event)
{
    if (event->type() == QEvent::NativeGesture) {
        QNativeGestureEvent *gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            const double zoom = qBound(0.25, m_zoom * (1.0 + gesture->value()), 8.0);
            emit zoomRequested(zoom);
            return true;
        }
    }
    return QWidget::event(event);
}

void LissajousCanvas::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), QColor(10, 14, 18));

    const double cx = width() * 0.5;
    const double cy = height() * 0.5;
    const double radius = std::max(10.0, 0.5 * std::min(width(), height()) - 10.0);

    // Fixed reference grid (unit circle = radius at zoom 1.0).
    painter.setPen(QPen(QColor(42, 52, 62), 1));
    painter.drawLine(QPointF(cx - radius, cy), QPointF(cx + radius, cy));
    painter.drawLine(QPointF(cx, cy - radius), QPointF(cx, cy + radius));
    painter.drawEllipse(QPointF(cx, cy), radius, radius);
    painter.setPen(QPen(QColor(30, 40, 48), 1));
    for (double f : {0.25, 0.5, 0.75}) {
        painter.drawEllipse(QPointF(cx, cy), radius * f, radius * f);
    }

    if (m_points.size() > 1) {
        const double scale = radius * m_zoom;
        QPolygonF poly;
        poly.reserve(m_points.size());
        for (const QPointF& pt : m_points) {
            poly.append(QPointF(cx + pt.x() * scale, cy - pt.y() * scale));
        }
        QPainterPath path;
        path.moveTo(poly.at(0));
        for (int i = 1; i < poly.size(); i++) {
            path.lineTo(poly.at(i));
        }
        painter.save();
        painter.setClipRect(rect());
        painter.setPen(QPen(QColor(80, 220, 140, 70), 3.0));
        painter.drawPath(path);
        painter.setPen(QPen(QColor(150, 255, 190, 230), 1.1));
        painter.drawPath(path);
        painter.restore();
    }

    painter.setPen(QColor(190, 200, 210));
    painter.setFont(QFont("Liberation Sans", 9));
    const QString modeText = (m_mode == BFMLissajousSettings::ModeLR)
            ? "L / R  (X = left, Y = right)"
            : "90°  (X = mid, Y = Hilbert-shifted mid)";
    painter.drawText(8, 16, modeText);
    painter.setPen(QColor(130, 145, 155));
    painter.drawText(8, height() - 8, QString("zoom %1x").arg(m_zoom, 0, 'f', 2));
    if (m_points.size() <= 1) {
        painter.setPen(QColor(150, 165, 175));
        painter.drawText(rect(), Qt::AlignCenter, "Waiting for BFM audio...");
    }
}

BFMLissajousGUI* BFMLissajousGUI::create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature)
{
    return new BFMLissajousGUI(pluginAPI, featureUISet, feature);
}

void BFMLissajousGUI::destroy()
{
    delete this;
}

BFMLissajousGUI::BFMLissajousGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent) :
    FeatureGUI(parent),
    m_pluginAPI(pluginAPI),
    m_featureUISet(featureUISet),
    m_bfmLissajous(reinterpret_cast<BFMLissajous*>(feature)),
    m_doApplySettings(true),
    m_selectedChannel(nullptr),
    m_channels(nullptr),
    m_mode(nullptr),
    m_zoom(nullptr),
    m_persistence(nullptr),
    m_persistLabel(nullptr),
    m_status(nullptr),
    m_canvas(nullptr),
    m_sampleRate(48000)
{
    m_feature = feature;
    setAttribute(Qt::WA_DeleteOnClose, true);
    setWindowTitle(m_settings.m_title);
    setTitle(m_settings.m_title);
    m_helpURL = "plugins/feature/bfmlissajous/readme.md";
    m_settings.setRollupState(&m_rollupState);
    m_bfmLissajous->setMessageQueueToGUI(&m_inputMessageQueue);

    connect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, this, &BFMLissajousGUI::handleInputMessages);
    connect(m_bfmLissajous, &Feature::stateChanged, this, &BFMLissajousGUI::updateStatus);
    connect(&m_rollupContents, &RollupContents::widgetRolled, this, &BFMLissajousGUI::onWidgetRolled);
    connect(&m_timer, &QTimer::timeout, this, &BFMLissajousGUI::updatePlot);
    m_timer.setInterval(33);

    // Settings rollup (direct child of RollupContents).
    QWidget *settingsWidget = new QWidget(&m_rollupContents);
    settingsWidget->setObjectName("settingsWidget");
    QHBoxLayout *hl = new QHBoxLayout(settingsWidget);
    hl->setContentsMargins(2, 2, 2, 2);
    hl->setSpacing(4);

    hl->addWidget(new QLabel("BFM", settingsWidget));
    m_channels = new QComboBox(settingsWidget);
    m_channels->setMinimumWidth(180);
    m_channels->setToolTip("BFM demodulator channel to monitor");
    hl->addWidget(m_channels);

    hl->addSpacing(8);
    hl->addWidget(new QLabel("Mode", settingsWidget));
    m_mode = new QComboBox(settingsWidget);
    m_mode->addItem("L / R");
    m_mode->addItem("90° Hilbert");
    m_mode->setToolTip("L/R: X=left, Y=right. 90°: X=mid (L+R)/2, Y=90° phase-shifted mid via a constant-phase Hilbert FIR over the audio band.");
    hl->addWidget(m_mode);

    hl->addSpacing(8);
    hl->addWidget(new QLabel("Zoom", settingsWidget));
    m_zoom = new QDoubleSpinBox(settingsWidget);
    m_zoom->setRange(0.25, 8.0);
    m_zoom->setSingleStep(0.25);
    m_zoom->setDecimals(2);
    m_zoom->setValue(2.0);
    m_zoom->setFixedWidth(64);
    m_zoom->setToolTip("Trace magnification (mouse wheel / two-finger drag on the scope also zooms)");
    hl->addWidget(m_zoom);

    hl->addSpacing(6);
    hl->addWidget(new QLabel("Persist", settingsWidget));
    m_persistence = new QSlider(Qt::Horizontal, settingsWidget);
    m_persistence->setRange(64, 8192);
    m_persistence->setSingleStep(64);
    m_persistence->setPageStep(512);
    m_persistence->setValue(1024);
    m_persistence->setMinimumWidth(70);
    m_persistence->setMaximumWidth(130);
    m_persistence->setToolTip("Per-bin trace persistence: maximum number of audio samples drawn (64..8192; ~21 ms at 1024)");
    hl->addWidget(m_persistence);
    m_persistLabel = new QLabel("1024", settingsWidget);
    m_persistLabel->setMinimumWidth(36);
    m_persistLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hl->addWidget(m_persistLabel);

    hl->addSpacing(6);
    m_status = new QLabel("No BFM demodulator selected", settingsWidget);
    m_status->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hl->addWidget(m_status, 1);

    m_canvas = new LissajousCanvas(&m_rollupContents);
    m_rollupContents.arrangeRollups();

    connect(m_channels, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BFMLissajousGUI::onChannelChanged);
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BFMLissajousGUI::onModeChanged);
    connect(m_zoom, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &BFMLissajousGUI::onZoomChanged);
    connect(m_persistence, &QSlider::valueChanged, this, &BFMLissajousGUI::onPersistenceChanged);
    connect(m_canvas, &LissajousCanvas::zoomRequested, m_zoom, &QDoubleSpinBox::setValue);

    displaySettings();
    m_timer.start();
    m_bfmLissajous->getAvailableChannelsReport();
    updateStatus();
}

BFMLissajousGUI::~BFMLissajousGUI()
{
    m_timer.stop();
}

void BFMLissajousGUI::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void BFMLissajousGUI::setWorkspaceIndex(int index)
{
    m_settings.m_workspaceIndex = index;
    m_feature->setWorkspaceIndex(index);
}

void BFMLissajousGUI::displaySettings()
{
    if (m_mode) {
        const QSignalBlocker b(m_mode);
        m_mode->setCurrentIndex(qBound(0, m_settings.m_mode, 1));
    }
    if (m_zoom) {
        const QSignalBlocker b(m_zoom);
        m_zoom->setValue(qBound(0.25, m_settings.m_zoom, 8.0));
    }
    if (m_persistence) {
        const QSignalBlocker b(m_persistence);
        const int pts = qBound(64, m_settings.m_persistence, 8192);
        m_persistence->setValue(pts);
        if (m_persistLabel) m_persistLabel->setText(QString::number(pts));
    }
    const QSignalBlocker bc(m_channels);
    for (int i = 0; i < m_availableChannels.size(); i++) {
        if (m_availableChannels[i].getLongId() == m_settings.m_selectedChannel) {
            m_channels->setCurrentIndex(i);
            break;
        }
    }
    if (m_canvas) {
        m_canvas->setTrace(QVector<QPointF>(), m_settings.m_zoom, m_settings.m_mode);
    }
}

void BFMLissajousGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();
    applySettings(true);
    m_bfmLissajous->getAvailableChannelsReport();
}

QByteArray BFMLissajousGUI::serialize() const
{
    return m_settings.serialize();
}

bool BFMLissajousGUI::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data)) {
        m_feature->setWorkspaceIndex(m_settings.m_workspaceIndex);
        const QSignalBlocker bc(m_channels);
        displaySettings();
        applySettings(true);
        return true;
    } else {
        resetToDefaults();
        return false;
    }
}

bool BFMLissajousGUI::handleMessage(const Message& message)
{
    if (BFMLissajous::MsgConfigureBFMLissajous::match(message)) {
        const BFMLissajous::MsgConfigureBFMLissajous& cfg = static_cast<const BFMLissajous::MsgConfigureBFMLissajous&>(message);
        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
            m_settings.setRollupState(&m_rollupState);
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }
        blockApplySettings(true);
        displaySettings();
        blockApplySettings(false);
        return true;
    } else if (BFMLissajous::MsgReportChannels::match(message)) {
        const BFMLissajous::MsgReportChannels& report = static_cast<const BFMLissajous::MsgReportChannels&>(message);
        m_availableChannels = const_cast<BFMLissajous::MsgReportChannels&>(report).getAvailableChannels();
        updateChannelList();
        return true;
    } else if (BFMLissajous::MsgReportSampleRate::match(message)) {
        const BFMLissajous::MsgReportSampleRate& report = static_cast<const BFMLissajous::MsgReportSampleRate&>(message);
        m_sampleRate = report.getSampleRate();
        updateStatus();
        return true;
    }
    return false;
}

void BFMLissajousGUI::handleInputMessages()
{
    Message *message;
    while ((message = m_inputMessageQueue.pop())) {
        if (!handleMessage(*message)) {
            qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
        }
        delete message;
    }
}

void BFMLissajousGUI::onWidgetRolled(QWidget*, bool)
{
    RollupContents *rollupContents = getRollupContents();
    rollupContents->saveState(m_rollupState);
}

void BFMLissajousGUI::applySettings(bool force)
{
    if (!m_doApplySettings) return;
    BFMLissajous::MsgConfigureBFMLissajous *msg =
        BFMLissajous::MsgConfigureBFMLissajous::create(m_settings, m_settingsKeys, force);
    m_bfmLissajous->getInputMessageQueue()->push(msg);
    m_settingsKeys.clear();
}

void BFMLissajousGUI::updateChannelList()
{
    const QSignalBlocker blocker(m_channels);
    m_channels->clear();
    int selected = -1;
    for (int i = 0; i < m_availableChannels.size(); i++) {
        m_channels->addItem(m_availableChannels[i].getLongId());
        if (m_availableChannels[i].getLongId() == m_settings.m_selectedChannel) {
            selected = i;
        }
    }
    if (m_availableChannels.size() > 0) {
        if (selected < 0) selected = 0;
        m_channels->setCurrentIndex(selected);
    }
    if (m_availableChannels.size() > 0) {
        onChannelChanged(selected);
    } else {
        m_selectedChannel = nullptr;
        updateStatus();
    }
}

void BFMLissajousGUI::onChannelChanged(int index)
{
    if ((index < 0) || (index >= m_availableChannels.size())) return;
    m_selectedChannel = m_availableChannels[index].m_object;
    const QString longId = m_availableChannels[index].getLongId();
    if (m_settings.m_selectedChannel != longId) {
        m_settings.m_selectedChannel = longId;
        m_settingsKeys.clear();
        m_settingsKeys.append("selectedChannel");
        applySettings();
    }
    if (m_doApplySettings) {
        BFMLissajous::MsgSelectChannel *msg = BFMLissajous::MsgSelectChannel::create(m_selectedChannel);
        m_bfmLissajous->getInputMessageQueue()->push(msg);
    }
    updateStatus();
}

void BFMLissajousGUI::onModeChanged(int index)
{
    if (!m_doApplySettings) return;
    m_settings.m_mode = (index == 1) ? BFMLissajousSettings::ModeQuad : BFMLissajousSettings::ModeLR;
    m_settingsKeys.clear();
    m_settingsKeys.append("mode");
    applySettings();
    updateStatus();
}

void BFMLissajousGUI::onZoomChanged(double value)
{
    if (!m_doApplySettings) return;
    m_settings.m_zoom = value;
    m_settingsKeys.clear();
    m_settingsKeys.append("zoom");
    applySettings();
}

void BFMLissajousGUI::onPersistenceChanged(int value)
{
    if (!m_doApplySettings) return;
    m_settings.m_persistence = value;
    if (m_persistLabel) m_persistLabel->setText(QString::number(value));
    m_settingsKeys.clear();
    m_settingsKeys.append("persistence");
    applySettings();
}

void BFMLissajousGUI::updateStatus()
{
    if (!m_status) return;
    QString text;
    if (!m_selectedChannel) {
        text = tr("No BFM demodulator channel");
    } else {
        text = tr("%1  |  %2 Hz audio  |  %3")
            .arg(m_bfmLissajous->getState() == Feature::StRunning ? tr("running") : tr("idle"))
            .arg(m_sampleRate)
            .arg(m_settings.m_mode == BFMLissajousSettings::ModeLR ? tr("L/R") : tr("90 deg"));
    }
    if (m_status->text() != text) {
        m_status->setText(text);
    }
}

void BFMLissajousGUI::updatePlot()
{
    if (!m_canvas) return;
    QVector<QPointF> points;
    m_bfmLissajous->copyTrace(points);
    m_canvas->setTrace(points, m_settings.m_zoom, m_settings.m_mode);
}
