///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2019-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2022 Jiří Pinkava <jiri.pinkava@rossum.ai>                      //
// Copyright (C) 2022 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#ifndef INCLUDE_BFMDEMODBASEBAND_H
#define INCLUDE_BFMDEMODBASEBAND_H

#include <QObject>
#include <QRecursiveMutex>

#include "dsp/samplesinkfifo.h"
#include "util/message.h"
#include "util/messagequeue.h"

#include "bfmdemodsink.h"

class DownChannelizer;
class SpectrumVis;

class BFMDemodBaseband : public QObject
{
    Q_OBJECT
public:
    class MsgConfigureBFMDemodBaseband : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        const BFMDemodSettings& getSettings() const { return m_settings; }
        const QStringList& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureBFMDemodBaseband* create(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force)
        {
            return new MsgConfigureBFMDemodBaseband(settingsKeys, settings, force);
        }

    private:
        BFMDemodSettings m_settings;
        QStringList m_settingsKeys;
        bool m_force;

        MsgConfigureBFMDemodBaseband(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        { }
    };

    BFMDemodBaseband();
    ~BFMDemodBaseband();
    void reset();
    void startWork();
    void stopWork();
    void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end);
    MessageQueue *getInputMessageQueue() { return &m_inputMessageQueue; } //!< Get the queue for asynchronous inbound communication
    int getChannelSampleRate() const;
    void setBasebandSampleRate(int sampleRate);
    void setSpectrumSink(SpectrumVis* spectrumSink) { m_spectrumVis = spectrumSink; m_sink.setSpectrumSink((BasebandSampleSink*) spectrumSink); }
    void setChannel(ChannelAPI *channel);
    bool isRunning() const { return m_running; }
    void setMessageQueueToGUI(MessageQueue *messageQueue) { m_messageQueueToGUI = messageQueue; }

    int getAudioSampleRate() const { return m_sink.getAudioSampleRate(); }
    int getSquelchState() const { return m_sink.getSquelchState(); }
    bool getSquelchOpen() const { return m_sink.getSquelchOpen(); }
	double getMagSq() const { return m_sink.getMagSq(); }
	bool getPilotLock() const { return m_sink.getPilotLock(); }
	Real getPilotLevel() const { return m_sink.getPilotLevel(); }
	double getCNR() const { return m_sink.getCNR(); }
	bool getCNRAvailable() const { return m_sink.getCNRAvailable(); }
	Real getStereoBlend() const { return m_sink.getStereoBlend(); }
	Real getHighBlend() const { return m_sink.getHighBlend(); }
	Real getSoftMuteDB() const { return m_sink.getSoftMuteDB(); }
	Real getDecoderQua() const { return m_sink.getDecoderQua(); }
	bool getDecoderSynced() const { return m_sink.getDecoderSynced(); }
	int getDecoderCorrectedBlocks() const { return m_sink.getDecoderCorrectedBlocks(); }
	int getDecoderBadBlocks() const { return m_sink.getDecoderBadBlocks(); }
	float getDecoderBER() const { return m_sink.getDecoderBER(); }
	Real getDemodAcc() const { return m_sink.getDemodAcc(); }
	Real getDemodQua() const { return m_sink.getDemodQua(); }
	Real getDemodFclk() const { return m_sink.getDemodFclk(); }
    void getMagSqLevels(double& avg, double& peak, int& nbSamples) { m_sink.getMagSqLevels(avg, peak, nbSamples); }
    void copyRDSParser(RDSParser& out) const { m_sink.copyRDSParser(out); }
    bool takeRDSStationChanged() { return m_sink.takeRDSStationChanged(); }
    void clearRDSParser() { m_sink.clearRDSParser(); }
    void setFifoLabel(const QString& label) { m_sampleFifo.setLabel(label); }
    void setAudioFifoLabel(const QString& label)
    {
        m_sink.setAudioFifoLabel(label);

        for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++) {
            m_sink.setSCAAudioFifoLabel(i, QString("%1 SCA %2").arg(label).arg(i + 1));
        }
    }
    bool getSCADecoding(int i) const { return m_sink.getSCADecoding(i); }
    double getSCAInjection(int i) const { return m_sink.getSCAInjection(i); }
    double getSCAOffset(int i) const { return m_sink.getSCAOffset(i); }
    double getSCADeviationRms(int i) const { return m_sink.getSCADeviationRms(i); }

private:
    SampleSinkFifo m_sampleFifo;
    DownChannelizer *m_channelizer;
    int m_channelSampleRate;
    BFMDemodSink m_sink;
	MessageQueue m_inputMessageQueue; //!< Queue for asynchronous inbound communication
    BFMDemodSettings m_settings;
    bool m_running;
    QRecursiveMutex m_mutex;
    MessageQueue *m_messageQueueToGUI;
    SpectrumVis *m_spectrumVis;

    void reportDemodSampleRate();

    static constexpr int m_scaNoDevice = -2;    //!< Not registered (-1 is the default device)
    int m_scaDevice[BFMDemodSettings::m_nbSCA]; //!< Audio device each SCA FIFO is registered with
    void applySCAAudio(int i, const BFMDemodSCASettings& settings);

    MessageQueue *getMessageQueueToGUI() { return m_messageQueueToGUI; }

    bool handleMessage(const Message& cmd);
    void applySettings(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force = false);

private slots:
    void handleInputMessages();
    void handleData(); //!< Handle data when samples have to be processed
};

#endif // INCLUDE_BFMDEMODBASEBAND_H
