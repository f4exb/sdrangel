///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2020, 2022-2023 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
// Copyright (C) 2016 Ziga S <ziga.svetina@gmail.com>                            //
// Copyright (C) 2022-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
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

#include <string.h>
#include <QThread>
#include <QAudioFormat>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QAudioSink>
#else
#include <QAudioOutput>
#endif
#include "audiooutputdevice.h"
#include "audiodeviceinfo.h"
#include "audiofifo.h"
#include "audionetsink.h"
#include "dsp/wavfilerecord.h"

MESSAGE_CLASS_DEFINITION(AudioOutputDevice::MsgStart, Message)
MESSAGE_CLASS_DEFINITION(AudioOutputDevice::MsgStop, Message)
MESSAGE_CLASS_DEFINITION(AudioOutputDevice::MsgReportSampleRate, Message)

AudioOutputDevice::AudioOutputDevice() :
	m_audioOutput(nullptr),
	m_audioNetSink(nullptr),
    m_wavFileRecord(nullptr),
    m_copyAudioToUdp(false),
	m_udpChannelMode(UDPChannelLeft),
	m_udpChannelCodec(UDPCodecL16),
	m_udpPort(0),
	m_udpUseRTP(false),
	m_udpStereo(false),
	m_udpDecimation(1),
	m_audioUsageCount(0),
	m_onExit(false),
	m_volume(1.0),
    m_recordToFile(false),
    m_recordSilenceTime(0),
    m_recordSilenceNbSamples(0),
    m_recordSilenceCount(0),
	m_audioFifos(),
	m_starved(false),
	m_statusMs(0),
	m_latency(0.0),
    m_managerMessageQueue(nullptr)
{
    m_clock.start();
    connect(&m_inputMessageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()), Qt::QueuedConnection);
}

AudioOutputDevice::~AudioOutputDevice()
{
//	stop();
//
//	QMutexLocker mutexLocker(&m_mutex);
//
//	for (std::list<AudioFifo*>::iterator it = m_audioFifos.begin(); it != m_audioFifos.end(); ++it)
//	{
//		delete *it;
//	}
//
//	m_audioFifos.clear();
}

bool AudioOutputDevice::start(int deviceIndex, int sampleRate)
{
    // if (m_audioOutput) {
    //     return true;
    // }
    // A start while an audio output exists makes it stop first: a second one would play unowned. Deleting it may run
    // the event loop, which can handle a queued start of this device: the output that start made is kept.
    if (m_audioOutput)
    {
        stop();

        if (m_audioOutput) {
            return true;
        }
    }

//	if (m_audioUsageCount == 0)
//	{
        qDebug("AudioOutputDevice::start: device: %d rate: %d thread: %p", deviceIndex, sampleRate, QThread::currentThread());
        QMutexLocker mutexLocker(&m_mutex);
        AudioDeviceInfo devInfo;

        if (deviceIndex < 0)
        {
            devInfo = AudioDeviceInfo::defaultOutputDevice();
            qWarning("AudioOutputDevice::start: using system default device %s", qPrintable(devInfo.defaultOutputDevice().deviceName()));
        }
        else
        {
            auto &devicesInfo = AudioDeviceInfo::availableOutputDevices();

            if (deviceIndex < devicesInfo.size())
            {
                devInfo = devicesInfo[deviceIndex];
                qWarning("AudioOutputDevice::start: using audio device #%d: %s", deviceIndex, qPrintable(devInfo.deviceName()));
            }
            else
            {
                devInfo = AudioDeviceInfo::defaultOutputDevice();
                qWarning("AudioOutputDevice::start: audio device #%d does not exist. Using system default device %s", deviceIndex, qPrintable(devInfo.defaultOutputDevice().deviceName()));
            }
        }

        //QAudioDeviceInfo devInfo(QAudioDeviceInfo::defaultOutputDevice());
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        // Start with a valid format
        m_audioFormat = devInfo.deviceInfo().preferredFormat();
#endif

        m_audioFormat.setSampleRate(sampleRate);
        m_audioFormat.setChannelCount(2);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        m_audioFormat.setSampleFormat(QAudioFormat::Int16);
#else
        m_audioFormat.setSampleSize(16);
        m_audioFormat.setCodec("audio/pcm");
        m_audioFormat.setByteOrder(QAudioFormat::LittleEndian);
        m_audioFormat.setSampleType(QAudioFormat::SignedInt);
#endif

        if (!devInfo.isFormatSupported(m_audioFormat))
        {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            qWarning("AudioOutputDevice::start: format %d Hz 2xS16LE audio/pcm not supported.", sampleRate);
#else
            m_audioFormat = devInfo.deviceInfo().nearestFormat(m_audioFormat);
            std::ostringstream os;
            os << " sampleRate: " << m_audioFormat.sampleRate()
               << " channelCount: " << m_audioFormat.channelCount()
               << " sampleSize: " << m_audioFormat.sampleSize()
               << " codec: "  << m_audioFormat.codec().toStdString()
               << " byteOrder: " <<  (m_audioFormat.byteOrder() == QAudioFormat::BigEndian ? "BE" : "LE")
               << " sampleType: " << (int) m_audioFormat.sampleType();
            qWarning("AudioOutputDevice::start: format %d Hz 2xS16LE audio/pcm not supported. Using: %s", sampleRate, os.str().c_str());
#endif
        }
        else
        {
            qInfo("AudioOutputDevice::start: audio format OK");
        }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        if (m_audioFormat.sampleFormat() != QAudioFormat::Int16)
        {
            qWarning("AudioOutputDevice::start: Audio device '%s' failed", qPrintable(devInfo.deviceName()));
            return false;
        }
#else
        if (m_audioFormat.sampleSize() != 16)
        {
            qWarning("AudioOutputDevice::start: Audio device '%s' failed", qPrintable(devInfo.deviceName()));
            return false;
        }
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        m_audioOutput = new QAudioSink(devInfo.deviceInfo(), m_audioFormat);
#else
        m_audioOutput = new QAudioOutput(devInfo.deviceInfo(), m_audioFormat);
#endif
        m_audioNetSink = new AudioNetSink(0, m_audioFormat.sampleRate(), false);
        m_recordMutex.lock();
        m_wavFileRecord = new WavFileRecord(m_audioFormat.sampleRate());
        m_recordMutex.unlock();
        applyNetSinkAndRecordSettings();
		m_audioOutput->setVolume(m_volume);
        // m_audioOutput->setBufferSize(m_audioFormat.sampleRate() / 5); FIXME: does not work generally
        m_recordSilenceNbSamples = (m_recordSilenceTime * m_audioFormat.sampleRate()) / 10; // time in 100'ś ms

        {
            QMutexLocker fifosLocker(&m_fifosMutex);
            m_mixer.setSampleRate(m_audioFormat.sampleRate());
            m_mixer.setSinkBuffer(m_audioFormat.sampleRate() / 4); // until the sink tells its buffer: 250 ms
            m_starved = false;
        }

        QIODevice::open(QIODevice::ReadOnly | QIODevice::Unbuffered);

        m_audioOutput->start(this);

        if (m_audioOutput->state() == QAudio::StoppedState) {
            qWarning() << "AudioOutputDevice::start: cannot start - " << m_audioOutput->error();
        }
        else
        {
            unsigned int bufferFrames = m_audioOutput->bufferSize() / 4; // 16-bit stereo

            if (bufferFrames > 0)
            {
                QMutexLocker fifosLocker(&m_fifosMutex);
                m_mixer.setSinkBuffer(bufferFrames);
            }

            // the sink's buffer and the reserve kept in the FIFOs
            m_latency = (double) bufferFrames / m_audioFormat.sampleRate() + AudioFifoReader::m_reserveMs / 1000.0;
            qInfo("AudioOutputDevice::start: %s: sink buffer: %u frames, latency %.0f ms",
                qPrintable(m_deviceName), bufferFrames, m_latency * 1e3);
        }

        if (m_managerMessageQueue) {
            m_managerMessageQueue->push(AudioOutputDevice::MsgReportSampleRate::create(deviceIndex, devInfo.deviceName(), m_audioFormat.sampleRate()));
        }
//	}
//
//	m_audioUsageCount++;

	return true;
}

void AudioOutputDevice::stop()
{
    if (!m_audioOutput) {
        return;
    }

    qDebug("AudioOutputDevice::stop: thread: %p", QThread::currentThread());

    QMutexLocker mutexLocker(&m_mutex);
    logStatus();
    m_audioOutput->reset();
    QIODevice::close();
    delete m_audioNetSink;
    m_audioNetSink = nullptr;

    {
        QMutexLocker recordLocker(&m_recordMutex);
        delete m_wavFileRecord;
        m_wavFileRecord = nullptr;
    }

    // Cleared before the delete: deleting the audio output may run the event loop, which can handle the queued start
    // of the same restart; the output that start creates must not be overwritten here
    auto *audioOutput = m_audioOutput;
    m_audioOutput = nullptr;
    delete audioOutput;

//    if (m_audioUsageCount > 0)
//    {
//        m_audioUsageCount--;
//
//        if (m_audioUsageCount == 0)
//        {
//            QMutexLocker mutexLocker(&m_mutex);
//            QIODevice::close();
//
//            if (!m_onExit) {
//                delete m_audioOutput;
//            }
//        }
//    }
}

void AudioOutputDevice::addFifo(AudioFifo* audioFifo)
{
	QMutexLocker mutexLocker(&m_fifosMutex);
	m_audioFifos.push_back(audioFifo);
    m_mixer.addFifo(audioFifo);
    connect(audioFifo, &AudioFifo::dataReady, this, &AudioOutputDevice::fifoDataReady, Qt::QueuedConnection);
}

void AudioOutputDevice::removeFifo(AudioFifo* audioFifo)
{
	QMutexLocker mutexLocker(&m_fifosMutex);
    disconnect(audioFifo, &AudioFifo::dataReady, this, &AudioOutputDevice::fifoDataReady);
	m_audioFifos.remove(audioFifo);
    m_mixer.removeFifo(audioFifo);
}

void AudioOutputDevice::fifoDataReady()
{
    // the sink got nothing on its last pull: some sinks stop pulling until readyRead
    if (m_starved)
    {
        m_starved = false;
        emit readyRead();
    }
}

void AudioOutputDevice::logStatus()
{
    QMutexLocker mutexLocker(&m_fifosMutex);

    for (auto reader : m_mixer.getReaders())
    {
        if (!reader->isStarted() && (reader->getStalls() == 0)) {
            continue;
        }

        qInfo("AudioOutputDevice: %s: %s: reserve %.0f..%.0f ms, clock %+.1f ppm, stalls %u",
            qPrintable(m_deviceName), qPrintable(reader->getFifo()->getLabel()),
            reader->getReserveMinMs(), reader->getReserveMaxMs(), reader->getRatioPPM(), reader->getStalls());
        reader->resetStatus();
    }
}

/*
bool AudioOutputDevice::open(OpenMode mode)
{
	Q_UNUSED(mode);
	return false;
}*/

// The setters that use the network sink or the file recorder are called from other threads (the audio device
// manager on a settings change) while this device's thread may be in stop(), which deletes both under m_mutex.
// They keep their values in members: a restart makes a new sink and recorder, start() applies the kept values.

void AudioOutputDevice::applyNetSinkAndRecordSettings()
{
    // called by start() under m_mutex, the sink and the recorder just made, in the order of the setters
    if (!m_udpAddress.isEmpty()) {
        m_audioNetSink->setDestination(m_udpAddress, m_udpPort);
    }

    m_audioNetSink->selectType(m_udpUseRTP ? AudioNetSink::SinkRTP : AudioNetSink::SinkUDP);
    m_audioNetSink->setParameters((AudioNetSink::Codec) m_udpChannelCodec, m_udpStereo, m_audioFormat.sampleRate());
    m_audioNetSink->setDecimation(m_udpDecimation);

    QMutexLocker recordLocker(&m_recordMutex);
    m_wavFileRecord->setMono(!m_udpStereo);

    if (!m_fileRecordName.isEmpty()) {
        m_wavFileRecord->setFileName(m_fileRecordName);
    }

    if (m_recordToFile) {
        m_wavFileRecord->startRecording();
    }

    m_recordSilenceCount = 0;
}

void AudioOutputDevice::setUdpDestination(const QString& address, uint16_t port)
{
    QMutexLocker mutexLocker(&m_mutex);
    m_udpAddress = address;
    m_udpPort = port;

    if (m_audioNetSink) {
        m_audioNetSink->setDestination(address, port);
    }
}

void AudioOutputDevice::setUdpCopyToUDP(bool copyToUDP)
{
    m_copyAudioToUdp = copyToUDP;
}

void AudioOutputDevice::setUdpUseRTP(bool useRTP)
{
    QMutexLocker mutexLocker(&m_mutex);
    m_udpUseRTP = useRTP;

    if (m_audioNetSink) {
        m_audioNetSink->selectType(useRTP ? AudioNetSink::SinkRTP : AudioNetSink::SinkUDP);
    }
}

void AudioOutputDevice::setUdpChannelMode(UDPChannelMode udpChannelMode)
{
    m_udpChannelMode = udpChannelMode;
}

void AudioOutputDevice::setUdpChannelFormat(UDPChannelCodec udpChannelCodec, bool stereo, int sampleRate)
{
    QMutexLocker mutexLocker(&m_mutex);
    m_udpChannelCodec = udpChannelCodec;
    m_udpStereo = stereo;

    if (m_audioNetSink) {
        m_audioNetSink->setParameters((AudioNetSink::Codec) m_udpChannelCodec, stereo, sampleRate);
    }

    QMutexLocker recordLocker(&m_recordMutex);

    if (m_wavFileRecord)
    {
        if (m_wavFileRecord->isRecording()) {
            m_wavFileRecord->stopRecording();
        }

        m_wavFileRecord->setMono(!stereo);
    }
}

void AudioOutputDevice::setUdpDecimation(uint32_t decimation)
{
	QMutexLocker mutexLocker(&m_mutex);
	m_udpDecimation = decimation;

	if (m_audioNetSink) {
		m_audioNetSink->setDecimation(decimation);
	}
}

void AudioOutputDevice::setFileRecordName(const QString& fileRecordName)
{
    QMutexLocker mutexLocker(&m_mutex);
    QMutexLocker recordLocker(&m_recordMutex);

    if (fileRecordName.isEmpty()) // not set: the recorder's default name, as a new recorder (start()) has it
    {
        m_fileRecordName.clear();

        if (m_wavFileRecord) {
            m_wavFileRecord->setFileName(WavFileRecord::m_defaultFileBase);
        }

        return;
    }

    QStringList dotBreakout = fileRecordName.split(QLatin1Char('.'));

    if (dotBreakout.size() > 1) {
        QString extension = dotBreakout.last();

        if (extension != "wav") {
            dotBreakout.last() = "wav";
        }
    }
    else
    {
        dotBreakout.append("wav");
    }

    QString newFileRecordName = dotBreakout.join(QLatin1Char('.'));
    QString fileBase;
    FileRecordInterface::guessTypeFromFileName(newFileRecordName, fileBase);
    qDebug("AudioOutputDevice::setFileRecordName: newFileRecordName: %s fileBase: %s", qPrintable(newFileRecordName), qPrintable(fileBase));

    m_fileRecordName = fileBase;

    if (m_wavFileRecord) {
        m_wavFileRecord->setFileName(fileBase);
    }
}

void AudioOutputDevice::setRecordToFile(bool recordToFile)
{
    QMutexLocker mutexLocker(&m_mutex);
    QMutexLocker recordLocker(&m_recordMutex);

    if (!m_wavFileRecord)
    {
        m_recordToFile = recordToFile; // applied by start()
        return;
    }

    if (recordToFile)
    {
        if (!m_wavFileRecord->isRecording()) {
            m_wavFileRecord->startRecording();
        }
    }
    else
    {
        if (m_wavFileRecord->isRecording()) {
            m_wavFileRecord->stopRecording();
        }
    }

    m_recordToFile = recordToFile;
    m_recordSilenceCount = 0;
}

void AudioOutputDevice::setRecordSilenceTime(int recordSilenceTime)
{
    QMutexLocker recordLocker(&m_recordMutex);
    m_recordSilenceNbSamples = (recordSilenceTime * m_audioFormat.sampleRate()) / 10; // time in 100'ś ms
    m_recordSilenceCount = 0;
    m_recordSilenceTime = recordSilenceTime;
}

qint64 AudioOutputDevice::readData(char* data, qint64 maxLen)
{
    // Whole blocks or nothing: a sink asks for whole periods or for no more than bytesAvailable(). Nothing is
    // returned before the FIFOs hold their start amount and while a playing FIFO is late; readyRead tells the sink
    // when audio arrives again. No silence is made up here: the sink only plays what the FIFOs supplied.
	unsigned int samplesPerBuffer = maxLen / 4;

	if (samplesPerBuffer == 0)
	{
		return 0;
	}

	if (m_mixBuffer.size() < samplesPerBuffer * 2) {
		m_mixBuffer.resize(samplesPerBuffer * 2); // 2 qint32 per sample (stereo)
	}

    {
        QMutexLocker mutexLocker(&m_fifosMutex);
        qint64 nowMs = m_clock.elapsed();

        if (m_mixer.available(nowMs) < samplesPerBuffer)
        {
            m_starved = true;
            return 0;
        }

        m_mixer.mix(m_mixBuffer.data(), samplesPerBuffer);

        // a FIFO without audio for too long was stopped: tell its owner
        const auto& readers = m_mixer.getReaders();
        m_stallCounts.resize(readers.size(), 0);
        unsigned int i = 0;

        for (const AudioFifoReader *reader : readers)
        {
            if (reader->getStalls() != m_stallCounts[i])
            {
                m_stallCounts[i] = reader->getStalls();
                emit reader->getFifo()->underflow();
            }

            i++;
        }

        if (nowMs - m_statusMs >= 10000)
        {
            m_statusMs = nowMs;
            mutexLocker.unlock();
            logStatus();
        }
    }

	// convert to int16

	//std::vector<qint32>::const_iterator src = m_mixBuffer.begin(); // Valgrind optim
	qint16* dst = (qint16*) data;
	qint32 sl, sr;
	QMutexLocker recordLocker(&m_recordMutex); // the settings can change, and stop the recording, in another thread

	for (unsigned int i = 0; i < samplesPerBuffer; i++)
	{
		// left channel

		//s = *src++; // Valgrind optim
		sl = m_mixBuffer[2*i];

		if(sl < -32768)
		{
			sl = -32768;
		}
		else if (sl > 32767)
		{
			sl = 32767;
		}

		*dst++ = sl;

		// right channel

		//s = *src++; // Valgrind optim
		sr = m_mixBuffer[2*i + 1];

		if(sr < -32768)
		{
			sr = -32768;
		}
		else if (sr > 32767)
		{
			sr = 32767;
		}

		*dst++ = sr;

		if ((m_copyAudioToUdp) && (m_audioNetSink))
		{
	        switch (m_udpChannelMode)
	        {
            case UDPChannelStereo:
                m_audioNetSink->write(sl, sr);
                break;
            case UDPChannelMixed:
                m_audioNetSink->write((sl+sr)/2);
                break;
            case UDPChannelRight:
                m_audioNetSink->write(sr);
                break;
	        case UDPChannelLeft:
	        default:
	            m_audioNetSink->write(sl);
	            break;
	        }
		}

        if ((m_recordToFile) && (m_wavFileRecord))
        {
            if ((sr == 0) && (sl == 0))
            {
                if (m_recordSilenceNbSamples <= 0)
                {
                    writeSampleToFile(sl, sr);
                    m_recordSilenceCount = 0;
                }
                else if (m_recordSilenceCount < m_recordSilenceNbSamples)
                {
                    writeSampleToFile(sl, sr);
                    m_recordSilenceCount++;
                }
                else
                {
                    m_wavFileRecord->stopRecording();
                }
            }
            else
            {
                if (!m_wavFileRecord->isRecording()) {
                    m_wavFileRecord->startRecording();
                }

                writeSampleToFile(sl, sr);
                m_recordSilenceCount = 0;
            }
        }
	}

	return samplesPerBuffer * 4;
}

void AudioOutputDevice::writeSampleToFile(qint16 lSample, qint16 rSample)
{
    switch (m_udpChannelMode)
    {
    case UDPChannelStereo:
        m_wavFileRecord->write(lSample, rSample);
        break;
    case UDPChannelMixed:
        m_wavFileRecord->writeMono((lSample+rSample)/2);
        break;
    case UDPChannelRight:
        m_wavFileRecord->writeMono(rSample);
        break;
    case UDPChannelLeft:
    default:
        m_wavFileRecord->writeMono(lSample);
        break;
    }
}

qint64 AudioOutputDevice::writeData(const char* data, qint64 len)
{
	Q_UNUSED(data);
	Q_UNUSED(len);
	return 0;
}

void AudioOutputDevice::setVolume(float volume)
{
    m_volume = volume;

    if (m_audioOutput) {
        m_audioOutput->setVolume(m_volume);
	}
}

// Qt6 sinks read no more than this. 0 when there is no audio: readyRead resumes the sink when audio arrives.
qint64 AudioOutputDevice::bytesAvailable() const
{
    QMutexLocker mutexLocker(&m_fifosMutex);
    unsigned int available = m_mixer.available(m_clock.elapsed());

    if (available == 0) {
        m_starved = true;
    }

    return (qint64) available * 2 * 2; // 2 Channels of 16-bit data
}

bool AudioOutputDevice::handleMessage(const Message& cmd)
{
    if (MsgStart::match(cmd))
    {
        MsgStart ctl = (MsgStart&) cmd;
        start(ctl.getDeviceIndex(), ctl.getSampleRate());
        return true;
    }
    else if (MsgStop::match(cmd))
    {
        stop();
        return true;
    }

    return false;
}

void AudioOutputDevice::handleInputMessages()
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
