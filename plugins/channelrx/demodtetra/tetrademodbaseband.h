///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026, Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#ifndef PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODBASEBAND_H_
#define PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODBASEBAND_H_

#include <QObject>
#include <QRecursiveMutex>

#include "dsp/samplesinkfifo.h"
#include "util/message.h"
#include "util/messagequeue.h"

#include "tetrademodsink.h"

class DownChannelizer;
class ChannelAPI;

class TetraDemodBaseband : public QObject
{
    Q_OBJECT
public:
    class MsgConfigureTetraDemodBaseband : public Message
    {
        MESSAGE_CLASS_DECLARATION

    public:
        const TetraDemodSettings& getSettings() const { return m_settings; }
        const QList<QString>& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureTetraDemodBaseband* create(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force) {
            return new MsgConfigureTetraDemodBaseband(settings, settingsKeys, force);
        }

    private:
        TetraDemodSettings m_settings;
        QList<QString> m_settingsKeys;
        bool m_force;

        MsgConfigureTetraDemodBaseband(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        { }
    };

    TetraDemodBaseband();
    ~TetraDemodBaseband();
    void reset();
    void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end);
    MessageQueue *getInputMessageQueue() { return &m_inputMessageQueue; } //!< Get the queue for asynchronous inbound communication
    int getChannelSampleRate() const;
    int getAudioSampleRate() const { return m_sink.getAudioSampleRate(); }
    double getMagSq() { return m_sink.getMagSq(); }
    void getMagSqLevels(double& avg, double& peak, int& nbSamples) { m_sink.getMagSqLevels(avg, peak, nbSamples); }
    bool isLocked() const { return m_sink.isLocked(); }
    uint32_t getCrcOk() const { return m_sink.getCrcOk(); }
    long getFramesDecoded() const { return m_sink.getFramesDecoded(); }
    long getFramesBad() const { return m_sink.getFramesBad(); }
    bool isModemUsable() const { return m_sink.isModemUsable(); }
    void setBasebandSampleRate(int sampleRate);
    void setChannel(ChannelAPI *channel);
    void setFifoLabel(const QString& label) { m_sampleFifo.setLabel(label); }
    void setAudioFifoLabel(const QString& label) { m_sink.setAudioFifoLabel(label); }
    void setDemodInputMessageQueue(MessageQueue *messageQueue) { m_sink.setDemodInputMessageQueue(messageQueue); }

private:
    SampleSinkFifo m_sampleFifo;
    DownChannelizer *m_channelizer;
    int m_channelSampleRate;
    TetraDemodSink m_sink;
    MessageQueue m_inputMessageQueue; //!< Queue for asynchronous inbound communication
    TetraDemodSettings m_settings;
    QRecursiveMutex m_mutex;

    bool handleMessage(const Message& cmd);
    void applySettings(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force = false);

private Q_SLOTS:
    void handleInputMessages();
    void handleData(); //!< Handle data when samples have to be processed
};

#endif /* PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODBASEBAND_H_ */
