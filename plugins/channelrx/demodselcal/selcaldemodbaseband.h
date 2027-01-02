///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2021-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2026 Jon Beniston, M7RCE <jon@beniston.com>                     //
// Some code by AI                                                               //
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

#ifndef INCLUDE_SELCALDEMODBASEBAND_H
#define INCLUDE_SELCALDEMODBASEBAND_H

#include <QObject>
#include <QRecursiveMutex>

#include "dsp/samplesinkfifo.h"

#include "util/message.h"
#include "util/messagequeue.h"

#include "selcaldemodsink.h"

class DownChannelizer;
class ChannelAPI;
class SELCALDemod;

class SELCALDemodBaseband : public QObject {
    Q_OBJECT
public:
    class MsgConfigureSELCALDemodBaseband : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        const SELCALDemodSettings& getSettings() const { return m_settings; }
        const QStringList& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureSELCALDemodBaseband *create(const QStringList& settingsKeys, const SELCALDemodSettings& settings, bool force)
        {
            return new MsgConfigureSELCALDemodBaseband(settingsKeys, settings, force);
        }

    private:
        SELCALDemodSettings m_settings;
        QStringList m_settingsKeys;
        bool m_force;

        MsgConfigureSELCALDemodBaseband(const QStringList& settingsKeys, const SELCALDemodSettings& settings, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        {
        }
    };

    SELCALDemodBaseband(SELCALDemod *selcalDemod);
    ~SELCALDemodBaseband();
    void reset();
    void startWork();
    void stopWork();
    void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end);

    MessageQueue *getInputMessageQueue() { return &m_inputMessageQueue; } //!< Get the queue for asynchronous inbound communication

    // As in other demodulators, these don't wait for the worker, which holds
    // the mutex while processing all queued samples.
    void getMagSqLevels(double& avg, double& peak, int& nbSamples) { m_sink.getMagSqLevels(avg, peak, nbSamples); }
    void setMessageQueueToChannel(MessageQueue *messageQueue) { m_sink.setMessageQueueToChannel(messageQueue); }
    void setSpectrumSink(SpectrumVis *spectrumSink) { m_sink.setSpectrumSink(spectrumSink); }

    void setBasebandSampleRate(int sampleRate);
    int getChannelSampleRate() const;
    int getAudioSampleRate() const { return m_sink.getAudioSampleRate(); }
    void setChannel(ChannelAPI *channel);
    double getMagSq() const { return m_sink.getMagSq(); }
    bool isRunning() const { return m_running; }

    void setFifoLabel(const QString& label) { m_sampleFifo.setLabel(label); }

private:
    SampleSinkFifo m_sampleFifo;
    DownChannelizer *m_channelizer;
    SELCALDemodSink m_sink;
    MessageQueue m_inputMessageQueue; //!< Queue for asynchronous inbound communication
    SELCALDemodSettings m_settings;
    qint64 m_centerFrequency = -1; //!< From the latest DSPSignalNotification

    bool m_running;
    mutable QRecursiveMutex m_mutex;

    bool handleMessage(const Message& cmd);
    void applySettings(const QStringList& settingsKeys, const SELCALDemodSettings& settings, bool force = false);

private Q_SLOTS:
    void handleInputMessages();
    void handleData(); //!< Handle data when samples have to be processed
};

#endif // INCLUDE_SELCALDEMODBASEBAND_H
