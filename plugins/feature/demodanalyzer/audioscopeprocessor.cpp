///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QStringList>
#include <algorithm>
#include <cmath>

#include "demodanalyzersettings.h"
#include "audioscopeprocessor.h"

static const int kMaxReadySegments = 64;

AudioScopeProcessor::AudioScopeProcessor() :
    m_sampleRate(48000),
    m_mode(0),
    m_segmentMs(21),
    m_granularity(1),
    m_hasLastSegmentPoint(false),
    m_hilbertN(0),
    m_hilbertDelay(0),
    m_hilbertWarmup(0)
{
    rebuildHilbert(m_sampleRate);
}

void AudioScopeProcessor::resetLocked()
{
    m_pendingPoints.clear();
    m_currentSegment.clear();
    m_readySegments.clear();
    m_hasLastSegmentPoint = false;
    if (m_hilbertN > 0) {
        m_hilbertHistory.assign(m_hilbertN - 1, 0.0f);
        m_hilbertWarmup = m_hilbertN;
    }
}

void AudioScopeProcessor::reset()
{
    QMutexLocker locker(&m_mutex);
    resetLocked();
}

void AudioScopeProcessor::rebuildHilbert(int sampleRate)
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

void AudioScopeProcessor::setSampleRate(int sampleRate)
{
    if (sampleRate <= 0) {
        return;
    }
    QMutexLocker locker(&m_mutex);
    if (sampleRate != m_sampleRate) {
        rebuildHilbert(sampleRate);
        resetLocked();
    }
}

void AudioScopeProcessor::applySettings(const DemodAnalyzerSettings& settings, const QList<QString>& settingsKeys, bool force)
{
    QMutexLocker locker(&m_mutex);
    bool modeChanged = false;
    if (force || settingsKeys.contains("audioScopeMode")) {
        const int mode = (settings.m_audioScopeMode == 1) ? 1 : 0;
        if (mode != m_mode) {
            m_mode = mode;
            modeChanged = true;
        }
    }
    if (force || settingsKeys.contains("audioScopeSegmentMs")) {
        m_segmentMs = qBound(3, settings.m_audioScopeSegmentMs, 85);
    }
    if (force || settingsKeys.contains("audioScopeGranularity")) {
        m_granularity = qBound(1, settings.m_audioScopeGranularity, 32);
    }
    if (modeChanged) {
        resetLocked();
    }
}

void AudioScopeProcessor::appendPointsLocked(const QVector<QPointF>& newPoints)
{
    if (newPoints.isEmpty()) return;
    m_pendingPoints += newPoints;
    const int maxPending = qMax(8192, m_sampleRate * 2);
    if (m_pendingPoints.size() > maxPending) {
        m_pendingPoints.remove(0, m_pendingPoints.size() - maxPending);
    }
}

void AudioScopeProcessor::processHilbertChunk(const QVector<float>& input, QVector<QPointF>& newPoints)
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

void AudioScopeProcessor::feed(const int16_t* samples, int countFrames, bool stereo)
{
    if (!samples || countFrames <= 0) return;
    QMutexLocker locker(&m_mutex);
    QVector<QPointF> newPoints;
    newPoints.reserve(countFrames);

    if (m_mode == 0) {
        if (stereo) {
            for (int i = 0; i < countFrames; i++) {
                const float l = samples[2*i] / 32768.0f;
                const float r = samples[2*i + 1] / 32768.0f;
                newPoints.append(QPointF(l, r));
            }
        } else {
            for (int i = 0; i < countFrames; i++) {
                const float s = samples[i] / 32768.0f;
                newPoints.append(QPointF(s, s));
            }
        }
    } else {
        QVector<float> mid;
        mid.reserve(countFrames);
        if (stereo) {
            for (int i = 0; i < countFrames; i++) {
                mid.append(0.5f * (samples[2*i] + samples[2*i + 1]) / 32768.0f);
            }
        } else {
            for (int i = 0; i < countFrames; i++) {
                mid.append(samples[i] / 32768.0f);
            }
        }
        processHilbertChunk(mid, newPoints);
    }
    appendPointsLocked(newPoints);
}

void AudioScopeProcessor::takeSegments(QVector<QVector<QPointF>>& segments)
{
    QMutexLocker locker(&m_mutex);
    segments = m_readySegments;
    m_readySegments.clear();
}

void AudioScopeProcessor::advanceTrace()
{
    QMutexLocker locker(&m_mutex);
    if (!m_playbackClock.isValid()) {
        m_playbackClock.start();
        return;
    }
    const qint64 elapsedNs = m_playbackClock.nsecsElapsed();
    m_playbackClock.restart();
    if (m_pendingPoints.isEmpty()) {
        return;
    }
    const double dt = qBound(0.0, elapsedNs * 1e-9, 0.1);
    int count = (int) std::lround(dt * (double) qMax(1, m_sampleRate));
    if (count <= 0) {
        count = 1;
    }
    count = qMin(count, m_pendingPoints.size());
    m_currentSegment += m_pendingPoints.mid(0, count);
    m_pendingPoints.remove(0, count);

    const int requestedSamples = (int) std::lround((double) m_segmentMs
                                                   * (double) qMax(1, m_sampleRate) / 1000.0);
    const int segmentSamples = qBound(128, requestedSamples, 4096);
    const int stride = qBound(1, m_granularity, 32);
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
    }
}
