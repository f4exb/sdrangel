///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QDebug>
#include <algorithm>
#include <cmath>

#include "channel/channelapi.h"
#include "dsp/datafifo.h"
#include "maincore.h"

#include "audioscope.h"

MESSAGE_CLASS_DEFINITION(AudioScope::MsgConfigureAudioScope, Message)
MESSAGE_CLASS_DEFINITION(AudioScope::MsgSelectChannel, Message)
MESSAGE_CLASS_DEFINITION(AudioScope::MsgReportChannels, Message)
MESSAGE_CLASS_DEFINITION(AudioScope::MsgReportSampleRate, Message)

const char* const AudioScope::m_featureIdURI = "sdrangel.feature.audioscope";
const char* const AudioScope::m_featureId = "AudioScope";

AudioScope::AudioScope(WebAPIAdapterInterface *webAPIAdapterInterface) :
    Feature(m_featureIdURI, webAPIAdapterInterface),
    m_availableChannelOrFeatureHandler(AudioScopeSettings::m_channelURIs, QStringLiteral("R")),
    m_selectedChannel(nullptr),
    m_dataPipe(nullptr),
    m_messagePipe(nullptr),
    m_dataFifo(nullptr),
    m_sampleRate(48000),
    m_hasLastSegmentPoint(false),
    m_lastDataType(-1),
    m_hilbertN(0),
    m_hilbertDelay(0),
    m_hilbertWarmup(0)
{
    setObjectName(m_featureId);
    setState(StIdle);
    m_errorMessage = "Audio Scope error";
    rebuildHilbert(48000);
    QObject::connect(
        &m_availableChannelOrFeatureHandler,
        &AvailableChannelOrFeatureHandler::channelsOrFeaturesChanged,
        this,
        &AudioScope::channelsOrFeaturesChanged
    );
    m_availableChannelOrFeatureHandler.scanAvailableChannelsAndFeatures();
}

AudioScope::~AudioScope()
{
    QObject::disconnect(
        &m_availableChannelOrFeatureHandler,
        &AvailableChannelOrFeatureHandler::channelsOrFeaturesChanged,
        this,
        &AudioScope::channelsOrFeaturesChanged
    );
    if (m_selectedChannel && MainCore::instance()) {
        MainCore *mainCore = MainCore::instance();
        if (m_dataFifo) {
            QObject::disconnect(m_dataFifo, nullptr, this, nullptr);
        }
        if (m_dataPipe) {
            mainCore->getDataPipes().unregisterProducerToConsumer(m_selectedChannel, this, "demod");
        }
        if (m_messagePipe) {
            mainCore->getMessagePipes().unregisterProducerToConsumer(m_selectedChannel, this, "reportdemod");
        }
    }
    m_dataPipe = nullptr;
    m_messagePipe = nullptr;
    m_dataFifo = nullptr;
    m_selectedChannel = nullptr;
    setState(StIdle);
}

void AudioScope::channelsOrFeaturesChanged(const QStringList&, const QStringList&)
{
    m_availableChannels = m_availableChannelOrFeatureHandler.getAvailableChannelOrFeatureList();
    notifyUpdate();
}

void AudioScope::getAvailableChannelsReport()
{
    m_availableChannels = m_availableChannelOrFeatureHandler.getAvailableChannelOrFeatureList();
    notifyUpdate();
}

void AudioScope::notifyUpdate()
{
    if (getMessageQueueToGUI()) {
        MsgReportChannels *msg = MsgReportChannels::create();
        msg->getAvailableChannels() = m_availableChannels;
        getMessageQueueToGUI()->push(msg);
    }
}

bool AudioScope::handleMessage(const Message& cmd)
{
    if (MsgConfigureAudioScope::match(cmd)) {
        const MsgConfigureAudioScope& cfg = static_cast<const MsgConfigureAudioScope&>(cmd);
        applySettings(cfg.getSettings(), cfg.getSettingsKeys(), cfg.getForce());
        return true;
    } else if (MsgSelectChannel::match(cmd)) {
        const MsgSelectChannel& cfg = static_cast<const MsgSelectChannel&>(cmd);
        setChannel(const_cast<MsgSelectChannel&>(cfg).getChannel());
        return true;
    } else if (MainCore::MsgChannelDemodReport::match(cmd)) {
        const MainCore::MsgChannelDemodReport& report = static_cast<const MainCore::MsgChannelDemodReport&>(cmd);
        if (report.getChannelAPI() == m_selectedChannel) {
            applySampleRate(report.getSampleRate());
        }
        return true;
    }
    return false;
}

QByteArray AudioScope::serialize() const
{
    return m_settings.serialize();
}

bool AudioScope::deserialize(const QByteArray& data)
{
    bool ok = m_settings.deserialize(data);
    if (!ok) {
        m_settings.resetToDefaults();
    }
    MsgConfigureAudioScope *msg = MsgConfigureAudioScope::create(m_settings, QList<QString>(), true);
    m_inputMessageQueue.push(msg);
    if (m_guiMessageQueue) {
        MsgConfigureAudioScope *msgToGUI = MsgConfigureAudioScope::create(m_settings, QList<QString>(), true);
        m_guiMessageQueue->push(msgToGUI);
    }
    return ok;
}

void AudioScope::applySettings(const AudioScopeSettings& settings, const QList<QString>& settingsKeys, bool force)
{
    const int oldMode = m_settings.m_mode;
    const double oldZoom = m_settings.m_zoom;
    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }
    if ((m_settings.m_mode != oldMode) || (m_settings.m_zoom != oldZoom)) {
        clearTrace();
    }
}

void AudioScope::setChannel(QObject *selectedChannel)
{
    if ((selectedChannel == m_selectedChannel) || (m_availableChannels.indexOfObject(selectedChannel) == -1)) {
        return;
    }

    MainCore *mainCore = MainCore::instance();
    if (m_selectedChannel) {
        if (m_dataFifo) {
            QObject::disconnect(m_dataFifo, nullptr, this, nullptr);
        }
        if (m_dataPipe) {
            mainCore->getDataPipes().unregisterProducerToConsumer(m_selectedChannel, this, "demod");
        }
        if (m_messagePipe) {
            mainCore->getMessagePipes().unregisterProducerToConsumer(m_selectedChannel, this, "reportdemod");
        }
        m_dataPipe = nullptr;
        m_messagePipe = nullptr;
        m_dataFifo = nullptr;
    }

    m_selectedChannel = selectedChannel;
    if (!selectedChannel) {
        clearTrace();
        setState(StIdle);
        return;
    }

    m_dataPipe = mainCore->getDataPipes().registerProducerToConsumer(selectedChannel, this, "demod");
    if (m_dataPipe) {
        connect(m_dataPipe, SIGNAL(toBeDeleted(int, QObject*)), this, SLOT(handleDataPipeToBeDeleted(int, QObject*)));
        DataFifo *fifo = qobject_cast<DataFifo*>(m_dataPipe->m_element);
        if (fifo) {
            fifo->setSize(96000);
            m_dataFifo = fifo;
            QObject::connect(m_dataFifo, &DataFifo::dataReady, this, &AudioScope::onDataReady, Qt::QueuedConnection);
        }
    }

    m_messagePipe = mainCore->getMessagePipes().registerProducerToConsumer(selectedChannel, this, "reportdemod");
    if (m_messagePipe) {
        MessageQueue *messageQueue = qobject_cast<MessageQueue*>(m_messagePipe->m_element);
        if (messageQueue) {
            QObject::connect(
                messageQueue,
                &MessageQueue::messageEnqueued,
                this,
                [this, messageQueue]() { this->handleChannelMessageQueue(messageQueue); },
                Qt::QueuedConnection
            );
        }
    }

    clearTrace();
    if (auto *channel = qobject_cast<ChannelAPI*>(selectedChannel)) {
        channel->getInputMessageQueue()->push(MainCore::MsgChannelDemodQuery::create());
    }
    setState(StRunning);
}

void AudioScope::handleChannelMessageQueue(MessageQueue *messageQueue)
{
    if (!messageQueue) return;
    Message *message;
    while ((message = messageQueue->pop())) {
        if (MainCore::MsgChannelDemodReport::match(*message)) {
            MainCore::MsgChannelDemodReport& report = static_cast<MainCore::MsgChannelDemodReport&>(*message);
            if (report.getChannelAPI() == m_selectedChannel) {
                applySampleRate(report.getSampleRate());
            }
        }
        delete message;
    }
}

void AudioScope::handleDataPipeToBeDeleted(int reason, QObject *object)
{
    if ((reason == 0) && (m_selectedChannel == object)) {
        if (m_dataFifo) {
            QObject::disconnect(m_dataFifo, nullptr, this, nullptr);
        }
        m_dataFifo = nullptr;
        m_dataPipe = nullptr;
        m_messagePipe = nullptr;
        m_selectedChannel = nullptr;
        clearTrace();
        setState(StIdle);
    }
}

void AudioScope::applySampleRate(int sampleRate)
{
    if (sampleRate <= 0) return;
    if (sampleRate != m_sampleRate) {
        rebuildHilbert(sampleRate);
        clearTrace();
    }
    if (getMessageQueueToGUI()) {
        MsgReportSampleRate *msg = MsgReportSampleRate::create(m_sampleRate);
        getMessageQueueToGUI()->push(msg);
    }
}

void AudioScope::clearTrace()
{
    QMutexLocker locker(&m_traceMutex);
    m_pendingPoints.clear();
    m_currentSegment.clear();
    m_readySegments.clear();
    m_hasLastSegmentPoint = false;
    m_carry.clear();
    m_lastDataType = -1;
    if (m_hilbertN > 0) {
        m_hilbertHistory.assign(m_hilbertN - 1, 0.0f);
        m_hilbertWarmup = m_hilbertN;
    }
}

void AudioScope::rebuildHilbert(int sampleRate)
{
    m_sampleRate = sampleRate > 0 ? sampleRate : 48000;
    int n = (m_sampleRate > 60000) ? 4097 : 2049;
    if ((n & 1) == 0) n++;
    m_hilbertN = n;
    m_hilbertDelay = n / 2;
    m_hilbertWarmup = n;
    m_hilbertCoeff.assign(n, 0.0f);
    const double pi = 3.14159265358979323846;
    for (int k = 0; k < n; k++) {
        const int offset = k - m_hilbertDelay;
        double h = ((offset & 1) != 0) ? (2.0 / pi) / (double) offset : 0.0;
        const double w = 0.42 - 0.5 * std::cos(2.0 * pi * k / (double) (n - 1))
                       + 0.08 * std::cos(4.0 * pi * k / (double) (n - 1));
        m_hilbertCoeff[n - 1 - k] = (float) (h * w);
    }
    m_hilbertHistory.assign(n - 1, 0.0f);
}

void AudioScope::takeSegments(QVector<QVector<QPointF>>& segments)
{
    QMutexLocker locker(&m_traceMutex);
    segments = m_readySegments;
    m_readySegments.clear();
}

bool AudioScope::advanceTrace()
{
    QMutexLocker locker(&m_traceMutex);
    if (!m_playbackClock.isValid()) {
        m_playbackClock.start();
        return false;
    }
    const qint64 elapsedNs = m_playbackClock.nsecsElapsed();
    m_playbackClock.restart();
    if (m_pendingPoints.isEmpty()) {
        return false;
    }
    const double dt = qBound(0.0, elapsedNs * 1e-9, 0.1);
    int count = (int) std::lround(dt * (double) qMax(1, m_sampleRate));
    if (count <= 0) {
        count = 1;
    }
    count = qMin(count, m_pendingPoints.size());
    m_currentSegment += m_pendingPoints.mid(0, count);
    m_pendingPoints.remove(0, count);

    const int requestedSamples = (int) std::lround((double) qBound(3, m_settings.m_segmentMs, 85)
                                                   * (double) qMax(1, m_sampleRate) / 1000.0);
    const int segmentSamples = qBound(128, requestedSamples, 4096);
    const int stride = qBound(1, m_settings.m_granularity, 32);
    bool produced = false;
    while (m_currentSegment.size() >= segmentSamples) {
        QVector<QPointF> points;
        points.reserve(1 + segmentSamples / stride + 1);
        if (m_hasLastSegmentPoint) {
            points.append(m_lastSegmentPoint);
        }
        int lastIndex = 0;
        for (int i = 0; i < segmentSamples; i += stride) {
            points.append(m_currentSegment.at(i));
            lastIndex = i;
        }
        if (lastIndex != segmentSamples - 1) {
            points.append(m_currentSegment.at(segmentSamples - 1));
        }
        m_lastSegmentPoint = m_currentSegment.at(segmentSamples - 1);
        m_hasLastSegmentPoint = true;
        m_readySegments.append(points);
        if (m_readySegments.size() > kMaxReadySegments) {
            m_readySegments.remove(0, m_readySegments.size() - kMaxReadySegments);
        }
        m_currentSegment.remove(0, segmentSamples);
        produced = true;
    }
    return produced;
}

void AudioScope::appendPoints(const QVector<QPointF>& newPoints)
{
    if (newPoints.isEmpty()) return;
    QMutexLocker locker(&m_traceMutex);
    m_pendingPoints += newPoints;
    const int maxPending = qMax(8192, m_sampleRate * 2);
    if (m_pendingPoints.size() > maxPending) {
        m_pendingPoints.remove(0, m_pendingPoints.size() - maxPending);
    }
}

void AudioScope::onDataReady()
{
    if (!m_dataFifo) return;
    while ((m_dataFifo->fill() > 0) && (m_inputMessageQueue.size() == 0)) {
        QByteArray::iterator part1begin, part1end, part2begin, part2end;
        DataFifo::DataType dataType;
        unsigned int count = m_dataFifo->readBegin(m_dataFifo->fill(), &part1begin, &part1end, &part2begin, &part2end, dataType);
        if (count == 0) break;
        if ((int) dataType != m_lastDataType) {
            m_carry.clear();
            m_lastDataType = (int) dataType;
        }
        if ((dataType == DataFifo::DataTypeCI16) || (dataType == DataFifo::DataTypeI16)) {
            QByteArray bytes;
            bytes.reserve((int) count + m_carry.size());
            bytes += m_carry;
            if (part1begin != part1end) {
                bytes.append(&(*part1begin), (int) (part1end - part1begin));
            }
            if (part2begin != part2end) {
                bytes.append(&(*part2begin), (int) (part2end - part2begin));
            }
            const int sampleSize = (dataType == DataFifo::DataTypeCI16) ? 4 : 2;
            const int alignedBytes = (bytes.size() / sampleSize) * sampleSize;
            m_carry = bytes.mid(alignedBytes);
            bytes.truncate(alignedBytes);
            if (!bytes.isEmpty()) {
                if (dataType == DataFifo::DataTypeCI16) {
                    processPairs(bytes);
                } else {
                    processMono(bytes);
                }
            }
        }
        m_dataFifo->readCommit(count);
    }
}

void AudioScope::processMono(const QByteArray& bytes)
{
    const int count = bytes.size() / 2;
    if (count <= 0) return;
    const qint16 *samples = reinterpret_cast<const qint16*>(bytes.constData());
    QVector<QPointF> newPoints;
    newPoints.reserve(count);

    if (m_settings.m_mode == AudioScopeSettings::ModeLR) {
        // Mono source: left and right are identical, so L/R draw the diagonal.
        for (int i = 0; i < count; i++) {
            const float s = samples[i] / 32768.0f;
            newPoints.append(QPointF(s, s));
        }
    } else {
        QVector<float> mid;
        mid.reserve(count);
        for (int i = 0; i < count; i++) {
            mid.append(samples[i] / 32768.0f);
        }
        processHilbertChunk(mid, newPoints);
    }
    appendPoints(newPoints);
}

void AudioScope::processPairs(const QByteArray& bytes)
{
    const int count = bytes.size() / 4;
    if (count <= 0) return;
    const qint16 *samples = reinterpret_cast<const qint16*>(bytes.constData());
    QVector<QPointF> newPoints;
    newPoints.reserve(count);

    if (m_settings.m_mode == AudioScopeSettings::ModeLR) {
        for (int i = 0; i < count; i++) {
            const float l = samples[2*i] / 32768.0f;
            const float r = samples[2*i + 1] / 32768.0f;
            newPoints.append(QPointF(l, r));
        }
    } else {
        QVector<float> mid;
        mid.reserve(count);
        for (int i = 0; i < count; i++) {
            mid.append(0.5f * (samples[2*i] + samples[2*i + 1]) / 32768.0f);
        }
        processHilbertChunk(mid, newPoints);
    }
    appendPoints(newPoints);
}

void AudioScope::processHilbertChunk(const QVector<float>& input, QVector<QPointF>& newPoints)
{
    const int n = m_hilbertN;
    const int histLen = n - 1;
    if (histLen <= 0 || m_hilbertCoeff.size() != (size_t) n) {
        rebuildHilbert(m_sampleRate);
    }
    const int m = input.size();
    std::vector<float> buf((size_t) (histLen + m));
    std::copy(m_hilbertHistory.cbegin(), m_hilbertHistory.cend(), buf.begin());
    std::copy(input.cbegin(), input.cend(), buf.begin() + histLen);
    const float *coeff = m_hilbertCoeff.data();
    for (int i = 0; i < m; i++) {
        const float *start = buf.data() + i;
        float acc = 0.0f;
        for (int k = 0; k < n; k++) {
            acc += coeff[k] * start[k];
        }
        if (m_hilbertWarmup > 0) {
            m_hilbertWarmup--;
            continue;
        }
        const float x = buf[i + m_hilbertDelay];
        newPoints.append(QPointF(x, acc));
    }
    if ((int) buf.size() >= histLen) {
        std::copy(buf.cend() - histLen, buf.cend(), m_hilbertHistory.begin());
    }
}
