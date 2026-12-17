///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_AUDIOSCOPE_H_
#define INCLUDE_FEATURE_AUDIOSCOPE_H_

#include <QObject>
#include <QElapsedTimer>
#include <QMutex>
#include <QPointF>
#include <QVector>
#include <atomic>
#include <vector>

#include "availablechannelorfeaturehandler.h"
#include "feature/feature.h"
#include "util/message.h"
#include "util/messagequeue.h"

#include "audioscopesettings.h"

class WebAPIAdapterInterface;
class DataFifo;
class ObjectPipe;
class QThread;

class AudioScope : public Feature
{
    Q_OBJECT
public:
    class MsgConfigureAudioScope : public Message {
        MESSAGE_CLASS_DECLARATION
    public:
        const AudioScopeSettings& getSettings() const { return m_settings; }
        const QList<QString>& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureAudioScope* create(const AudioScopeSettings& settings, const QList<QString>& settingsKeys, bool force) {
            return new MsgConfigureAudioScope(settings, settingsKeys, force);
        }
    private:
        AudioScopeSettings m_settings;
        QList<QString> m_settingsKeys;
        bool m_force;
        MsgConfigureAudioScope(const AudioScopeSettings& settings, const QList<QString>& settingsKeys, bool force) :
            Message(), m_settings(settings), m_settingsKeys(settingsKeys), m_force(force) { }
    };

    class MsgSelectChannel : public Message {
        MESSAGE_CLASS_DECLARATION
    public:
        QObject *getChannel() { return m_channel; }
        static MsgSelectChannel* create(QObject *channel) { return new MsgSelectChannel(channel); }
    private:
        QObject *m_channel;
        MsgSelectChannel(QObject *channel) : Message(), m_channel(channel) { }
    };

    class MsgReportChannels : public Message {
        MESSAGE_CLASS_DECLARATION
    public:
        AvailableChannelOrFeatureList& getAvailableChannels() { return m_availableChannels; }
        static MsgReportChannels* create() { return new MsgReportChannels(); }
    private:
        AvailableChannelOrFeatureList m_availableChannels;
        MsgReportChannels() : Message() { }
    };

    class MsgReportSampleRate : public Message {
        MESSAGE_CLASS_DECLARATION
    public:
        int getSampleRate() const { return m_sampleRate; }
        static MsgReportSampleRate* create(int sampleRate) { return new MsgReportSampleRate(sampleRate); }
    private:
        int m_sampleRate;
        MsgReportSampleRate(int sampleRate) : Message(), m_sampleRate(sampleRate) { }
    };

    static const char* const m_featureIdURI;
    static const char* const m_featureId;

    explicit AudioScope(WebAPIAdapterInterface *webAPIAdapterInterface);
    ~AudioScope() override;

    void destroy() override { delete this; }
    bool handleMessage(const Message& cmd) override;

    void getIdentifier(QString& id) const override { id = objectName(); }
    QString getIdentifier() const override { return objectName(); }
    void getTitle(QString& title) const override { title = m_settings.m_title; }

    QByteArray serialize() const override;
    bool deserialize(const QByteArray& data) override;

    void getAvailableChannelsReport();
    bool advanceTrace();
    void takeSegments(QVector<QVector<QPointF>>& segments);
    int sampleRate() const { return m_sampleRate; }
    int mode() const { return m_settings.m_mode; }

private:
    AudioScopeSettings m_settings;
    AvailableChannelOrFeatureHandler m_availableChannelOrFeatureHandler;
    AvailableChannelOrFeatureList m_availableChannels;
    QObject *m_selectedChannel;
    ObjectPipe *m_dataPipe;
    ObjectPipe *m_messagePipe;
    DataFifo *m_dataFifo;
    QMutex m_traceMutex;
    QVector<QPointF> m_pendingPoints;
    QVector<QPointF> m_currentSegment;
    QVector<QVector<QPointF>> m_readySegments;
    QPointF m_lastSegmentPoint;
    bool m_hasLastSegmentPoint;
    QElapsedTimer m_playbackClock;
    QByteArray m_carry;
    int m_lastDataType;
    int m_sampleRate;
    int m_hilbertN;
    int m_hilbertDelay;
    int m_hilbertWarmup;
    std::vector<float> m_hilbertCoeff;
    std::vector<float> m_hilbertHistory;
    static const int kMaxReadySegments = 64;

    void notifyUpdate();
    void applySettings(const AudioScopeSettings& settings, const QList<QString>& settingsKeys, bool force = false);
    void setChannel(QObject *channel);
    void clearTrace();
    void applySampleRate(int sampleRate);
    void rebuildHilbert(int sampleRate);
    void processPairs(const QByteArray& bytes);
    void processMono(const QByteArray& bytes);
    void processHilbertChunk(const QVector<float>& input, QVector<QPointF>& newPoints);
    void appendPoints(const QVector<QPointF>& newPoints);
    void handleDataPipeToBeDeleted(int reason, QObject *object);
    void handleChannelMessageQueue(MessageQueue *messageQueue);

private slots:
    void channelsOrFeaturesChanged(const QStringList& renameFrom, const QStringList& renameTo);
    void onDataReady();
};

#endif // INCLUDE_FEATURE_AUDIOSCOPE_H_
