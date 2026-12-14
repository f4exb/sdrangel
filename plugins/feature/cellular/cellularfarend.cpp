///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Vasyl Samoilov                                             //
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

#include "cellularfarend.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QFile>

#include "audio/audiodevicemanager.h"
#include "dsp/dspcommands.h"
#include "dsp/dspengine.h"
#include "dsp/wavfilerecord.h"

namespace
{

// SDRangel's polyphase Interpolator as the NMT receiver uses it
const int kPhases = 96;
const double kTapsPerPhase = 24.0 / kPhases;
const double kCallRate = 8000.0;
const double kCutoff = 3400.0;
// a clip longer than this is cut (memory: 8 kHz floats)
const qint64 kMaxClipSeconds = 600;

} // namespace

std::vector<float> CellularFarEndAudio::to8k(const std::vector<float>& samples, int rate)
{
    std::vector<float> out;
    if (rate <= 0 || samples.empty()) {
        return out;
    }
    Interpolator resampler;
    resampler.create(kPhases, rate, kCutoff, kTapsPerPhase);
    const Real distance = static_cast<Real>(rate / kCallRate);
    Real remain = 0.0f;
    out.reserve(static_cast<size_t>(samples.size() / distance) + 2);

    for (float s : samples)
    {
        const Complex in(s, 0.0f);
        Complex o;
        // as the NMT receiver drives the Interpolator (SDRangel's DSD demodulator)
        if (distance < 1.0f)
        {
            while (!resampler.interpolate(&remain, in, &o))
            {
                out.push_back(o.real());
                remain += distance;
            }
        }
        else if (resampler.decimate(&remain, in, &o))
        {
            out.push_back(o.real());
            remain += distance;
        }
    }
    return out;
}

std::shared_ptr<std::vector<float>> CellularFarEndAudio::loadClip(const QString& path, QString& error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        error = QString("cannot open %1").arg(path);
        return nullptr;
    }
    WavFileRecord::Header header;
    if (!WavFileRecord::readHeader(file, header))
    {
        error = QString("%1 is not a WAV file SDRangel reads").arg(path);
        return nullptr;
    }
    if (header.m_audioFormat != 1 || header.m_bitsPerSample != 16 || header.m_numChannels < 1 || header.m_sampleRate == 0)
    {
        error = QString("%1: only 16 bit PCM WAV files (%2 bit, format %3)").arg(path).arg(header.m_bitsPerSample).arg(header.m_audioFormat);
        return nullptr;
    }
    const int channels = header.m_numChannels;
    const qint64 maxFrames = kMaxClipSeconds * static_cast<qint64>(header.m_sampleRate);
    const QByteArray data = file.read(maxFrames * channels * 2);
    const qint16 *pcm = reinterpret_cast<const qint16*>(data.constData());
    const qint64 frames = data.size() / (2 * channels);
    std::vector<float> mono(static_cast<size_t>(frames));

    for (qint64 f = 0; f < frames; f++)
    {
        double sum = 0.0;
        for (int c = 0; c < channels; c++) {
            sum += pcm[f * channels + c];
        }
        mono[static_cast<size_t>(f)] = static_cast<float>(sum / channels / 32768.0);
    }
    auto clip = std::make_shared<std::vector<float>>(to8k(mono, static_cast<int>(header.m_sampleRate)));
    if (clip->empty())
    {
        error = QString("%1 has no samples").arg(path);
        return nullptr;
    }
    return clip;
}

CellularInputAudio::CellularInputAudio(int rate) :
    m_fifo(48000),
    m_reader(&m_fifo, 0.2, 0.05, rate > 0 ? rate : 48000),  // sizes the FIFO; latency above 200 ms cut to 50 ms
    m_rate(rate > 0 ? rate : 48000),
    m_distance(static_cast<Real>(m_rate / kCallRate)),
    m_remain(0.0f)
{
    m_resampler.create(kPhases, m_rate, kCutoff, kTapsPerPhase);
    // each chunk of the device into the reader as it comes (on the device's thread, after the
    // FIFO's lock; the reader has its own): the FIFO (250 ms) does not fill while the worker is late
    QObject::connect(&m_fifo, &AudioFifo::dataReady, [this]() { m_reader.readFifo(); });
}

CellularMusicInput::CellularMusicInput(const QString& device) :
    m_device(device)
{
    AudioDeviceManager *audio = DSPEngine::instance()->getAudioDeviceManager();
    const int index = deviceIndex();
    m_input = std::make_unique<CellularInputAudio>(audio->getInputSampleRate(index));
    audio->addAudioSource(m_input->fifo(), &m_queue, index);
}

CellularMusicInput::~CellularMusicInput()
{
    DSPEngine::instance()->getAudioDeviceManager()->removeAudioSource(m_input->fifo());
}

int CellularMusicInput::deviceIndex() const
{
    return m_device.isEmpty() ? -1 : DSPEngine::instance()->getAudioDeviceManager()->getInputDeviceIndex(m_device);
}

// An input device reports its rate (it may differ from the one asked). The report names no device
// and may be from another one: the rate stored for this input's device is taken, and only a real
// change is applied (as the modulators do).
void CellularMusicInput::handleReports()
{
    bool input = false;
    while (Message *message = m_queue.pop())
    {
        if (DSPConfigureAudio::match(*message)
            && static_cast<const DSPConfigureAudio&>(*message).getAudioType() == DSPConfigureAudio::AudioInput) {
            input = true;
        }
        delete message;
    }
    if (input) {
        m_input->setInputRate(DSPEngine::instance()->getAudioDeviceManager()->getInputSampleRate(deviceIndex()));
    }
}

void CellularMusicInput::fill(float* samples, int count)
{
    handleReports();
    m_input->fill(samples, count, QDateTime::currentMSecsSinceEpoch());
}

void CellularMusicInput::drain()
{
    handleReports();
    m_input->drain(QDateTime::currentMSecsSinceEpoch());
}

void CellularInputAudio::setInputRate(int rate)
{
    if (!m_reader.setInputSampleRate(rate)) {
        return;
    }
    m_rate = rate;
    m_distance = static_cast<Real>(m_rate / kCallRate);
    m_resampler.create(kPhases, m_rate, kCutoff, kTapsPerPhase);
    m_remain = 0.0f;
    m_ready.clear();
}

void CellularInputAudio::drain(qint64 nowMs)
{
    if (nowMs - m_lastFill < 200) {
        return;
    }
    m_reader.readFifo();            // the reader keeps the newest; a call's first block trims it
    m_ready.clear();
}

void CellularInputAudio::fill(float* samples, int count, qint64 nowMs)
{
    m_lastFill = nowMs;
    // the device's samples these 8 kHz samples need, mixed to mono and resampled; the rest of the
    // reader's block is kept for the next call
    if (m_ready.size() < static_cast<size_t>(count)) {
        m_reader.prefetch(static_cast<unsigned int>(std::ceil((count - static_cast<int>(m_ready.size())) * m_distance)) + 1);
    }
    while (m_ready.size() < static_cast<size_t>(count) && m_reader.remaining() > 0)
    {
        const AudioSample s = m_reader.next();
        const Complex in(static_cast<Real>((s.l + s.r) / 65536.0), 0.0f);
        Complex o;
        if (m_distance < 1.0f)
        {
            while (!m_resampler.interpolate(&m_remain, in, &o))
            {
                m_ready.push_back(o.real());
                m_remain += m_distance;
            }
        }
        else if (m_resampler.decimate(&m_remain, in, &o))
        {
            m_ready.push_back(o.real());
            m_remain += m_distance;
        }
    }
    const size_t n = std::min(m_ready.size(), static_cast<size_t>(count));
    std::copy(m_ready.begin(), m_ready.begin() + static_cast<long>(n), samples);
    std::fill(samples + n, samples + count, 0.0f);
    m_ready.erase(m_ready.begin(), m_ready.begin() + static_cast<long>(n));
}
