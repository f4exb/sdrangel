///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2019-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2022 Jiří Pinkava <jiri.pinkava@rossum.ai>                      //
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

#ifndef INCLUDE_FILESINKBASEBAND_H_
#define INCLUDE_FILESINKBASEBAND_H_

#include <QObject>
#include <QRecursiveMutex>

#include "dsp/samplesinkfifo.h"
#include "dsp/downchannelizer.h"
#include "util/message.h"
#include "util/messagequeue.h"

#include "filesinksink.h"
#include "filesinksettings.h"

class SpectrumVis;
class QTimer;

class FileSinkBaseband : public QObject
{
    Q_OBJECT
public:
    class MsgConfigureFileSinkBaseband : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        const FileSinkSettings& getSettings() const { return m_settings; }
        const QStringList& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureFileSinkBaseband* create(const QStringList& settingsKeys, const FileSinkSettings& settings, bool force)
        {
            return new MsgConfigureFileSinkBaseband(settingsKeys, settings, force);
        }

    private:
        FileSinkSettings m_settings;
        QStringList m_settingsKeys;
        bool m_force;

        MsgConfigureFileSinkBaseband(const QStringList& settingsKeys, const FileSinkSettings& settings, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        { }
    };

	class MsgConfigureFileSinkWork : public Message {
		MESSAGE_CLASS_DECLARATION

	public:
		bool isWorking() const { return m_working; }

		static MsgConfigureFileSinkWork* create(bool working)
		{
			return new MsgConfigureFileSinkWork(working);
		}

	private:
		bool m_working;

		MsgConfigureFileSinkWork(bool working) :
			Message(),
			m_working(working)
		{ }
	};

    FileSinkBaseband();
    ~FileSinkBaseband();

    void reset();
    void startWork();
    void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end);
    MessageQueue *getInputMessageQueue() { return &m_inputMessageQueue; } //!< Get the queue for asynchronous inbound communication
    int getChannelSampleRate() const;
    void setBasebandSampleRate(int sampleRate);
    void setSpectrumSink(SpectrumVis* spectrumSink) { m_spectrumSink = spectrumSink; m_sink.setSpectrumSink(spectrumSink); }
    uint64_t getMsCount() const { return m_sink.getMsCount(); }
    uint64_t getByteCount() const { return m_sink.getByteCount(); }
    unsigned int getNbTracks() const { return m_sink.getNbTracks(); }
    void setMessageQueueToGUI(MessageQueue *messageQueue) { m_messageQueueToGUI = messageQueue; m_sink.setMessageQueueToGUI(messageQueue); }
    void setDeviceHwId(const QString& hwId) { m_sink.setDeviceHwId(hwId); }
    void setDeviceUId(int uid) { m_sink.setDeviceUId(uid); }
    bool isSquelchOpen() const { return m_squelchOpen; }
    bool isRecording() const { return m_sink.isRecording(); }
    float getSpecMax() const { return m_specMax; }
    int getSinkSampleRate() const { return m_sink.getSampleRate(); }
    void setFifoLabel(const QString& label) { m_sampleFifo.setLabel(label); }

private:
    SampleSinkFifo m_sampleFifo;
    DownChannelizer m_channelizer;
    FileSinkSink m_sink;
    SpectrumVis *m_spectrumSink;
	MessageQueue m_inputMessageQueue; //!< Queue for asynchronous inbound communication
    MessageQueue *m_messageQueueToGUI;
    FileSinkSettings m_settings;
    float m_specMax; //!< Last max used for comparison
    float m_squelchLevel;
    bool m_squelchOpen;
    int64_t m_centerFrequency;
    QRecursiveMutex m_mutex;
    QTimer *m_timer;

    void stopWork();
    bool handleMessage(const Message& cmd);
    void applySettings(const QStringList& settingsKeys, const FileSinkSettings& settings, bool force = false);

private Q_SLOTS:
    void handleInputMessages();
    void handleData(); //!< Handle data when samples have to be processed
    void tick();
};


#endif // INCLUDE_FILESINKBASEBAND_H_
