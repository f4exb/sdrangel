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

#ifndef INCLUDE_FEATURE_CELLULARFAREND_H_
#define INCLUDE_FEATURE_CELLULARFAREND_H_

#include <memory>
#include <vector>

#include <QString>

#include "audio/audiofifo.h"
#include "audio/audioinputreader.h"
#include "dsp/interpolator.h"
#include "util/messagequeue.h"

#include "cellularfanout.h"

// The sources of the music far end that come from outside: a sound file and an audio input.
namespace CellularFarEndAudio
{
    // A WAV file (16 bit PCM, any rate, mono or stereo mixed) as 8 kHz samples with its full scale
    // at the speech reference (1.0 = 3 kHz deviation: below the limit of the radio); null with a
    // reason if it cannot be read.
    std::shared_ptr<std::vector<float>> loadClip(const QString& path, QString& error);
    // 16 bit samples (mono) at a rate to 8 kHz, full scale to 1.0
    std::vector<float> to8k(const std::vector<float>& samples, int rate);
}

// The FIFO of an audio input read as 8 kHz samples through SDRangel's AudioInputReader: a start
// reserve against the device's chunks, no sample twice, the latency bounded; fill() takes what the
// call needs, resampled, and missing samples are silence. It does not register the FIFO with a
// device (CellularMusicInput does).
class CellularInputAudio
{
public:
    explicit CellularInputAudio(int rate);
    CellularInputAudio(const CellularInputAudio&) = delete;
    CellularInputAudio& operator=(const CellularInputAudio&) = delete;

    AudioFifo *fifo() { return &m_fifo; }
    // nowMs: the time in ms (any origin, the same for fill and drain)
    void fill(float* samples, int count, qint64 nowMs);
    // while nothing takes the audio (no call for 200 ms) the reader keeps only the newest of it, so
    // the FIFO does not overflow and a call starts with what is said now; call once per block
    void drain(qint64 nowMs);
    int rate() const { return m_rate; }
    // the device changed its rate: the FIFO and the resampler for it, the old rate's audio dropped;
    // an unchanged rate changes nothing
    void setInputRate(int rate);

private:
    AudioFifo m_fifo;
    AudioInputReader m_reader;      // after its FIFO
    int m_rate;
    Interpolator m_resampler;
    Real m_distance;                // input samples per 8 kHz sample
    Real m_remain;
    std::vector<float> m_ready;     // 8 kHz samples not taken yet (a few: the resampler's rest)
    qint64 m_lastFill = 0;          // nowMs of the last fill()
};

// An SDRangel audio input as a live music source at 8 kHz (the music far end, the console's
// microphone): the input device delivers into the FIFO of a CellularInputAudio.
class CellularMusicInput
{
public:
    // device: the input device by name, empty for the default
    explicit CellularMusicInput(const QString& device);
    ~CellularMusicInput();
    CellularMusicInput(const CellularMusicInput&) = delete;
    CellularMusicInput& operator=(const CellularMusicInput&) = delete;

    void fill(float* samples, int count);
    void drain();
    int rate() const { return m_input->rate(); }
    // several calls at once (the music of one rule): each its own reader of the same audio, which
    // is taken from the input once (from the thread of the worker, as fill)
    int addReader() { return m_fanOut.addReader(); }
    void removeReader(int id) { m_fanOut.removeReader(id); }
    void fill(int reader, float* samples, int count) { m_fanOut.pull(reader, samples, count); }

private:
    QString m_device;               // empty: the default input
    std::unique_ptr<CellularInputAudio> m_input;
    CellularFanOut m_fanOut{[this](float* samples, int count) { fill(samples, count); }};
    MessageQueue m_queue;           // the device's rate reports

    int deviceIndex() const;
    void handleReports();
};

#endif // INCLUDE_FEATURE_CELLULARFAREND_H_
