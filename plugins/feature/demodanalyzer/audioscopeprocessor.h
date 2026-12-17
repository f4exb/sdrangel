///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPEPROCESSOR_H_
#define INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPEPROCESSOR_H_

#include <QMutex>
#include <QElapsedTimer>
#include <QPointF>
#include <QStringList>
#include <QVector>
#include <stdint.h>
#include <vector>

struct DemodAnalyzerSettings;

// Thread-safe stereo/mono audio to Lissajous point segment processor shared between
// the DemodAnalyzerWorker (feed) and the GUI (advance/takeSegments).
class AudioScopeProcessor
{
public:
    AudioScopeProcessor();

    void reset();
    void setSampleRate(int sampleRate);
    void applySettings(const DemodAnalyzerSettings& settings, const QList<QString>& settingsKeys, bool force);
    void feed(const int16_t* samples, int countFrames, bool stereo);
    void advanceTrace();
    void takeSegments(QVector<QVector<QPointF>>& segments);

private:
    mutable QMutex m_mutex;
    int m_sampleRate;
    int m_mode;
    int m_segmentMs;
    int m_granularity;
    QVector<QPointF> m_pendingPoints;
    QVector<QPointF> m_currentSegment;
    QVector<QVector<QPointF>> m_readySegments;
    QPointF m_lastSegmentPoint;
    bool m_hasLastSegmentPoint;
    QElapsedTimer m_playbackClock;
    int m_hilbertN;
    int m_hilbertDelay;
    int m_hilbertWarmup;
    std::vector<float> m_hilbertCoeff;
    std::vector<float> m_hilbertHistory;

    void resetLocked();
    void rebuildHilbert(int sampleRate);
    void appendPointsLocked(const QVector<QPointF>& newPoints);
    void processHilbertChunk(const QVector<float>& input, QVector<QPointF>& newPoints);
};

#endif // INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPEPROCESSOR_H_
