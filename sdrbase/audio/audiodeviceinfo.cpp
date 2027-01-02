///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2017-2018 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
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

#include <QMutex>
#include <QMutexLocker>

#include "audiodeviceinfo.h"

QMutex devicesMutex; // protects the variables below
bool inputDevicesEnumerated = false, outputDevicesEnumerated = false;
QList<AudioDeviceInfo> inputDevices, outputDevices;
AudioDeviceInfo defaultInputDevice_, defaultOutputDevice_;

QString AudioDeviceInfo::deviceName() const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return m_deviceInfo.description();
#else
    return m_deviceInfo.deviceName();
#endif
}

bool AudioDeviceInfo::isFormatSupported(const QAudioFormat &settings) const
{
    return m_deviceInfo.isFormatSupported(settings);
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
QList<int> AudioDeviceInfo::supportedSampleRates() const
{
    // QAudioDevice is a bit more flexible than QAudioDeviceInfo, in that it supports
    // min and max rate, rather than a specific list
    // For now, we just list some common rates.
    QList<int> sampleRates = {8000, 11025, 22050, 44100, 48000, 96000, 160000, 192000, 384000};
    QList<int> supportedRates;
    for (auto sampleRate : sampleRates)
    {
        if ((sampleRate <= m_deviceInfo.maximumSampleRate()) && (sampleRate >= m_deviceInfo.minimumSampleRate())) {
            supportedRates.append(sampleRate);
        }
    }
    if (!supportedRates.contains(m_deviceInfo.maximumSampleRate())) {
        supportedRates.append(m_deviceInfo.maximumSampleRate());
    }
    return supportedRates;
}
#else
QList<int> AudioDeviceInfo::supportedSampleRates() const
{
    QList<int> reportedSampleRates = m_deviceInfo.supportedSampleRates();
    reportedSampleRates.append({96000, 160000, 192000, 384000}); // Add some common rates that may not be in the list
    QList<int> sampleRates;

    for (auto sampleRate : reportedSampleRates) // Retain the sample rates that are supported by the device
    {
        QAudioFormat format = m_deviceInfo.preferredFormat();
        format.setSampleRate(sampleRate);

        if (m_deviceInfo.isFormatSupported(format)) {
            sampleRates.append(sampleRate);
        }
    }

    return sampleRates;
}
#endif

QString AudioDeviceInfo::realm() const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return ""; // Don't appear to have realms in Qt6
#else
    return m_deviceInfo.realm();
#endif
}

bool AudioDeviceInfo::isSameDevice(const AudioDeviceInfo& other) const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return m_deviceInfo.id() == other.m_deviceInfo.id();
#else
    return (m_deviceInfo.deviceName() == other.m_deviceInfo.deviceName()) && (m_deviceInfo.realm() == other.m_deviceInfo.realm());
#endif
}

QList<AudioDeviceInfo> AudioDeviceInfo::scanInputDevices()
{
    QList<AudioDeviceInfo> devices;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QList<QAudioDevice> devInfos = QMediaDevices::audioInputs();
#else
    const QList<QAudioDeviceInfo> devInfos = QAudioDeviceInfo::availableDevices(QAudio::AudioInput);
#endif
    for (const auto &devInfo : devInfos) {
        devices.append(AudioDeviceInfo(devInfo));
    }

    return devices;
}

QList<AudioDeviceInfo> AudioDeviceInfo::scanOutputDevices()
{
    QList<AudioDeviceInfo> devices;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QList<QAudioDevice> devInfos = QMediaDevices::audioOutputs();
#else
    const QList<QAudioDeviceInfo> devInfos = QAudioDeviceInfo::availableDevices(QAudio::AudioOutput);
#endif
    for (const auto &devInfo : devInfos) {
        devices.append(AudioDeviceInfo(devInfo));
    }

    return devices;
}

void AudioDeviceInfo::updateDevices(QList<AudioDeviceInfo>& devices, const QList<AudioDeviceInfo>& scannedDevices)
{
    for (const auto &scannedDevice : scannedDevices)
    {
        bool found = false;

        for (auto &device : devices)
        {
            if (device.isSameDevice(scannedDevice))
            {
                device = scannedDevice; // the supported formats may have changed
                found = true;
                break;
            }
        }

        if (!found) {
            devices.append(scannedDevice);
        }
    }
}

void AudioDeviceInfo::refresh()
{
    const QList<AudioDeviceInfo> scannedInputDevices = scanInputDevices();
    const QList<AudioDeviceInfo> scannedOutputDevices = scanOutputDevices();

    QMutexLocker locker(&devicesMutex);
    updateDevices(inputDevices, scannedInputDevices);
    updateDevices(outputDevices, scannedOutputDevices);
    inputDevicesEnumerated = true;
    outputDevicesEnumerated = true;
    // Read again when they are next used
    defaultInputDevice_ = AudioDeviceInfo();
    defaultOutputDevice_ = AudioDeviceInfo();
}

QList<AudioDeviceInfo> AudioDeviceInfo::availableInputDevices()
{
    QMutexLocker locker(&devicesMutex);

    if (!inputDevicesEnumerated)
    {
        inputDevices = scanInputDevices();
        inputDevicesEnumerated = true;
    }

    return inputDevices;
}

QList<AudioDeviceInfo> AudioDeviceInfo::availableOutputDevices()
{
    QMutexLocker locker(&devicesMutex);

    if (!outputDevicesEnumerated)
    {
        outputDevices = scanOutputDevices();
        outputDevicesEnumerated = true;
    }

    return outputDevices;
}

AudioDeviceInfo AudioDeviceInfo::defaultOutputDevice()
{
    QMutexLocker locker(&devicesMutex);

    if (defaultOutputDevice_.m_deviceInfo.isNull())
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        defaultOutputDevice_ = AudioDeviceInfo(QMediaDevices::defaultAudioOutput());
#else
        defaultOutputDevice_ = AudioDeviceInfo(QAudioDeviceInfo::defaultOutputDevice());
#endif
    }
    return defaultOutputDevice_;
}

AudioDeviceInfo AudioDeviceInfo::defaultInputDevice()
{
    QMutexLocker locker(&devicesMutex);

    if (defaultInputDevice_.m_deviceInfo.isNull())
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        defaultInputDevice_ = AudioDeviceInfo(QMediaDevices::defaultAudioInput());
#else
        defaultInputDevice_ = AudioDeviceInfo(QAudioDeviceInfo::defaultInputDevice());
#endif
    }
    return defaultInputDevice_;
}
