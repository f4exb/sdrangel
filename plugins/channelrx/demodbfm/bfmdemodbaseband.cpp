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

#include <QDebug>

#include "dsp/dspengine.h"
#include "dsp/dspcommands.h"
#include "dsp/downchannelizer.h"
#include "dsp/spectrumvis.h"

#include "bfmdemodreport.h"
#include "bfmdemodbaseband.h"

MESSAGE_CLASS_DEFINITION(BFMDemodBaseband::MsgConfigureBFMDemodBaseband, Message)

BFMDemodBaseband::BFMDemodBaseband() :
    m_running(false),
    m_messageQueueToGUI(nullptr),
    m_spectrumVis(nullptr)

{
    m_sampleFifo.setSize(SampleSinkFifo::getSizePolicy(48000));
    m_channelizer = new DownChannelizer(&m_sink);

    qDebug("BFMDemodBaseband::BFMDemodBaseband");

    DSPEngine::instance()->getAudioDeviceManager()->addAudioSink(m_sink.getAudioFifo(), getInputMessageQueue());
    m_sink.applyAudioSampleRate(DSPEngine::instance()->getAudioDeviceManager()->getOutputSampleRate());
    m_channelSampleRate = 0;

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++) {
        m_scaDevice[i] = m_scaNoDevice;
    }
}

// The audio FIFO of an SCA receiver is registered with its audio device only while the receiver is on
void BFMDemodBaseband::applySCAAudio(int i, const BFMDemodSCASettings& settings)
{
    AudioDeviceManager *audioDeviceManager = DSPEngine::instance()->getAudioDeviceManager();
    int deviceIndex = settings.m_subcarrier.m_enabled ? audioDeviceManager->getOutputDeviceIndex(settings.m_audioDeviceName) : m_scaNoDevice;

    if (deviceIndex == m_scaDevice[i]) {
        return;
    }

    if (m_scaDevice[i] != m_scaNoDevice) {
        audioDeviceManager->removeAudioSink(m_sink.getSCAAudioFifo(i));
    }

    m_scaDevice[i] = deviceIndex;

    if (deviceIndex != m_scaNoDevice)
    {
        audioDeviceManager->addAudioSink(m_sink.getSCAAudioFifo(i), getInputMessageQueue(), deviceIndex);
        m_sink.applySCAAudioSampleRate(i, audioDeviceManager->getOutputSampleRate(deviceIndex));
    }
}

BFMDemodBaseband::~BFMDemodBaseband()
{
    DSPEngine::instance()->getAudioDeviceManager()->removeAudioSink(m_sink.getAudioFifo());

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        if (m_scaDevice[i] != m_scaNoDevice) {
            DSPEngine::instance()->getAudioDeviceManager()->removeAudioSink(m_sink.getSCAAudioFifo(i));
        }
    }

    delete m_channelizer;
}

void BFMDemodBaseband::reset()
{
    QMutexLocker mutexLocker(&m_mutex);
    m_inputMessageQueue.clear();
    m_sampleFifo.reset();
    m_channelSampleRate = 0;
}

void BFMDemodBaseband::startWork()
{
    QMutexLocker mutexLocker(&m_mutex);
    QObject::connect(
        &m_sampleFifo,
        &SampleSinkFifo::dataReady,
        this,
        &BFMDemodBaseband::handleData,
        Qt::QueuedConnection
    );
    connect(&m_inputMessageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));
    m_running = true;
}

void BFMDemodBaseband::stopWork()
{
    QMutexLocker mutexLocker(&m_mutex);
    disconnect(&m_inputMessageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));
    QObject::disconnect(
        &m_sampleFifo,
        &SampleSinkFifo::dataReady,
        this,
        &BFMDemodBaseband::handleData
    );
    m_running = false;
}

void BFMDemodBaseband::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end)
{
    m_sampleFifo.write(begin, end);
}

void BFMDemodBaseband::setChannel(ChannelAPI *channel)
{
    m_sink.setChannel(channel);
}

void BFMDemodBaseband::handleData()
{
    QMutexLocker mutexLocker(&m_mutex);

    while ((m_sampleFifo.fill() > 0) && (m_inputMessageQueue.size() == 0))
    {
		SampleVector::iterator part1begin;
		SampleVector::iterator part1end;
		SampleVector::iterator part2begin;
		SampleVector::iterator part2end;

        std::size_t count = m_sampleFifo.readBegin(m_sampleFifo.fill(), &part1begin, &part1end, &part2begin, &part2end);

		// first part of FIFO data
        if (part1begin != part1end) {
            m_channelizer->feed(part1begin, part1end);
        }

		// second part of FIFO data (used when block wraps around)
		if(part2begin != part2end) {
            m_channelizer->feed(part2begin, part2end);
        }

		m_sampleFifo.readCommit((unsigned int) count);
    }
}

void BFMDemodBaseband::handleInputMessages()
{
	Message* message;

	while ((message = m_inputMessageQueue.pop()))
	{
		if (!handleMessage(*message)) {
			qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
		}
		delete message;
	}
}

bool BFMDemodBaseband::handleMessage(const Message& cmd)
{
    if (MsgConfigureBFMDemodBaseband::match(cmd))
    {
        QMutexLocker mutexLocker(&m_mutex);
        MsgConfigureBFMDemodBaseband& cfg = (MsgConfigureBFMDemodBaseband&) cmd;
        qDebug() << "BFMDemodBaseband::handleMessage: MsgConfigureBFMDemodBaseband";

        applySettings(cfg.getSettingsKeys(), cfg.getSettings(), cfg.getForce());

        return true;
    }
    else if (DSPSignalNotification::match(cmd))
    {
        QMutexLocker mutexLocker(&m_mutex);
        DSPSignalNotification& notif = (DSPSignalNotification&) cmd;
        qDebug() << "BFMDemodBaseband::handleMessage: DSPSignalNotification: basebandSampleRate: " << notif.getSampleRate();
        m_sampleFifo.setSize(SampleSinkFifo::getSizePolicy(notif.getSampleRate()));
        m_channelizer->setBasebandSampleRate(notif.getSampleRate());
        m_sink.applyChannelSettings(m_channelizer->getChannelSampleRate(), m_channelizer->getChannelFrequencyOffset());

        if (m_channelSampleRate != m_channelizer->getChannelSampleRate())
        {
            m_sink.applyAudioSampleRate(m_sink.getAudioSampleRate()); // reapply when channel sample rate changes
            m_channelSampleRate = m_channelizer->getChannelSampleRate();
        }

        reportDemodSampleRate();

		return true;
    }
    else if (DSPConfigureAudio::match(cmd)) // the audio device reports its rate (it may differ from the one asked)
    {
        QMutexLocker mutexLocker(&m_mutex);
        const DSPConfigureAudio& cfg = (const DSPConfigureAudio&) cmd;
        AudioDeviceManager *audioDeviceManager = DSPEngine::instance()->getAudioDeviceManager();
        // The report names no device and may be from the one this channel just left: use the rate stored for its device
        int audioSampleRate = audioDeviceManager->getOutputSampleRate(audioDeviceManager->getOutputDeviceIndex(m_settings.m_audioDeviceName));

        if ((cfg.getAudioType() == DSPConfigureAudio::AudioOutput) && (audioSampleRate > 0)
            && (audioSampleRate != (int) m_sink.getAudioSampleRate()))
        {
            m_sink.applyAudioSampleRate(audioSampleRate);
        }

        for (int i = 0; (i < BFMDemodSettings::m_nbSCA) && (cfg.getAudioType() == DSPConfigureAudio::AudioOutput); i++)
        {
            if (m_scaDevice[i] == m_scaNoDevice) {
                continue;
            }

            int scaRate = audioDeviceManager->getOutputSampleRate(m_scaDevice[i]);

            if ((scaRate > 0) && (scaRate != m_sink.getSCAAudioSampleRate(i))) {
                m_sink.applySCAAudioSampleRate(i, scaRate);
            }
        }

        return true;
    }
    else
    {
        return false;
    }
}

void BFMDemodBaseband::applySettings(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force)
{
    // The channel rate depends on the RF bandwidth and on the SCA subcarriers that are on
    BFMDemodSettings next = m_settings;

    if (force) {
        next = settings;
    } else {
        next.applySettings(settingsKeys, settings);
    }

    const bool channelRateChanged = next.requiredChannelRate() != m_settings.requiredChannelRate();

    if ((settingsKeys.contains("rfBandwidth") && (settings.m_rfBandwidth != m_settings.m_rfBandwidth))
     || (settingsKeys.contains("inputFrequencyOffset") && (settings.m_inputFrequencyOffset != m_settings.m_inputFrequencyOffset))
     || channelRateChanged || force)
    {
        m_channelizer->setChannelization(next.requiredChannelRate(), next.m_inputFrequencyOffset);
        m_sink.applyChannelSettings(m_channelizer->getChannelSampleRate(), m_channelizer->getChannelFrequencyOffset());

        if (m_channelSampleRate != m_channelizer->getChannelSampleRate())
        {
            m_sink.applyAudioSampleRate(m_sink.getAudioSampleRate()); // reapply when channel sample rate changea
            m_channelSampleRate = m_channelizer->getChannelSampleRate();
        }
    }

    if ((settingsKeys.contains("audioDeviceName") && (settings.m_audioDeviceName != m_settings.m_audioDeviceName)) || force)
    {
        AudioDeviceManager *audioDeviceManager = DSPEngine::instance()->getAudioDeviceManager();
        int audioDeviceIndex = audioDeviceManager->getOutputDeviceIndex(settings.m_audioDeviceName);
        //qDebug("AMDemod::applySettings: audioDeviceName: %s audioDeviceIndex: %d", qPrintable(settings.m_audioDeviceName), audioDeviceIndex);
        audioDeviceManager->removeAudioSink(m_sink.getAudioFifo());
        audioDeviceManager->addAudioSink(m_sink.getAudioFifo(), getInputMessageQueue(), audioDeviceIndex);
        int audioSampleRate = audioDeviceManager->getOutputSampleRate(audioDeviceIndex);

        if (m_sink.getAudioSampleRate() != audioSampleRate) {
            m_sink.applyAudioSampleRate(audioSampleRate);
        }
    }

    m_sink.applySettings(settingsKeys, settings, force);

    for (int i = 0; i < BFMDemodSettings::m_nbSCA; i++)
    {
        if (settingsKeys.contains(BFMDemodSettings::scaKey(i)) || force) {
            applySCAAudio(i, settings.m_sca[i]); // After the sink, which then learns the device's sample rate
        }
    }

    // The demodulator rate depends on the RF bandwidth and the channel rate
    if ((settingsKeys.contains("rfBandwidth") && (settings.m_rfBandwidth != m_settings.m_rfBandwidth))
     || (settingsKeys.contains("inputFrequencyOffset") && (settings.m_inputFrequencyOffset != m_settings.m_inputFrequencyOffset))
     || channelRateChanged || force)
    {
        reportDemodSampleRate();
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }
}

// Demodulator rate to the multiplex spectrum and the GUI
void BFMDemodBaseband::reportDemodSampleRate()
{
    if (getMessageQueueToGUI())
    {
        BFMDemodReport::MsgReportChannelSampleRateChanged *msg = BFMDemodReport::MsgReportChannelSampleRateChanged::create(m_sink.getDemodSampleRate());
        getMessageQueueToGUI()->push(msg);
    }

    if (m_spectrumVis)
    {
        DSPSignalNotification *msg = new DSPSignalNotification(m_sink.getDemodSampleRate(), 0);
        m_spectrumVis->getInputMessageQueue()->push(msg);
    }
}

int BFMDemodBaseband::getChannelSampleRate() const
{
    return m_channelizer->getChannelSampleRate();
}


void BFMDemodBaseband::setBasebandSampleRate(int sampleRate)
{
    m_channelizer->setBasebandSampleRate(sampleRate);
    m_sink.applyChannelSettings(m_channelizer->getChannelSampleRate(), m_channelizer->getChannelFrequencyOffset());

    reportDemodSampleRate();
}
