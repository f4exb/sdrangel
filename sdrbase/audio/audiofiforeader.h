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

#ifndef INCLUDE_AUDIOFIFOREADER_H
#define INCLUDE_AUDIOFIFOREADER_H

#include <cstdint>
#include <vector>
#include <list>

#include "export.h"

class AudioFifo;

/**
 * Reads one audio FIFO for an output device whose clock differs from the producer's.
 * A variable ratio resampler follows the producer's rate (straight line fit of the audio offered, received plus
 * what the full FIFO refused, taken when it arrives, over the last minute, against the output's nominal rate) and
 * keeps a reserve of audio in the FIFO (corrected when it leaves its band, which also takes up the output's own
 * clock error). After the output stalled, the audio piled up meanwhile is dropped at once, down to the reserve and
 * the largest write.
 * Playback starts when the FIFO holds the sink's buffer and the reserve, or when a producer that only keeps its
 * FIFO filled to a level stops adding.
 */
class SDRBASE_API AudioFifoReader
{
public:
    AudioFifoReader(AudioFifo *fifo, unsigned int sampleRate);

    AudioFifo *getFifo() const { return m_fifo; }
    void reset(unsigned int sampleRate);
    void setSinkBufferFrames(unsigned int frames) { m_sinkBufferFrames = frames; }

    void update(int64_t nowMs);              //!< start detection and the loop; once per output read
    bool isStarted() const { return m_started; }
    unsigned int available() const;          //!< output frames that can be produced now
    void mix(int32_t *mix, unsigned int nbFrames); //!< adds nbFrames stereo frames (nbFrames <= available())
    void stall();                            //!< no audio for too long: wait for audio and start again

    // status
    double getRatioPPM() const { return (m_ratio - 1.0) * 1e6; }
    unsigned int getStalls() const { return m_stalls; }
    double getReserveMinMs() const { return m_statMin * 1000.0 / m_sampleRate; }
    double getReserveMaxMs() const { return m_statMax * 1000.0 / m_sampleRate; }
    void resetStatus();

    static const unsigned int m_reserveMs = 50;

private:
    static const int m_taps = 32;            //!< resampler taps
    static const int m_phases = 256;         //!< resampler phases (linear interpolation between them)
    static const std::vector<float>& coefficients();

    AudioFifo *m_fifo;
    unsigned int m_sampleRate;
    double m_reserve;                        //!< frames
    bool m_started;
    unsigned int m_sinkBufferFrames;         //!< audio the sink buffers after taking it
    int64_t m_lastUpdateMs;
    double m_ratio;                          //!< input frames per output frame
    double m_drift;                          //!< clock difference (fit), relative
    double m_correction;                     //!< reserve correction, relative
    double m_inputTotal;                     //!< input frames taken from the FIFO since the start
    uint64_t m_refusedBase;                  //!< the FIFO's refused count at the start (offered = taken + fill + refused)
    uint64_t m_lastRefused;
    struct LineFit                           //!< least squares line with exponential forgetting
    {
        void clear();
        void add(double t, double y, double memory);
        bool slope(double& s) const;
        double span() const { return m_any ? m_tRef - m_tFirst : 0.0; }
        double m_s0 = 0.0, m_st = 0.0, m_sy = 0.0, m_stt = 0.0, m_sty = 0.0;
        double m_tRef = 0.0, m_yRef = 0.0, m_tFirst = 0.0;
        bool m_any = false;
    };
    LineFit m_inputFit;                      //!< frames received against time
    int64_t m_startMs;
    int64_t m_lastRatioMs;
    unsigned int m_lastFifoFill;
    unsigned int m_maxArrival;               //!< largest single arrival (write) seen, frames
    int64_t m_lastArrivalMs;
    int64_t m_blockStartMs;
    double m_blockMin;                       //!< lowest reserve of the block, frames
    bool m_afterOutputStall;                 //!< the block started when the output resumed after a stall
    std::vector<float> m_history;            //!< stereo input frames, interleaved
    unsigned int m_historyFrames;
    double m_position;                       //!< position of the next output frame in m_history
    std::vector<int16_t> m_readBuffer;
    unsigned int m_stalls;
    double m_statMin;
    double m_statMax;

    double reserveFrames() const;            //!< input frames not yet consumed (history ahead + FIFO)
    void fetch(unsigned int nbFrames);
    void clearHistory();
};

/**
 * Mixes the FIFOs of an output device. A block is offered only when every playing FIFO can supply it, so a
 * FIFO that is late is waited for; a FIFO without audio for longer than the wait limit is stalled and the others
 * go on. Nothing is offered before a FIFO has started.
 */
class SDRBASE_API AudioFifoMixer
{
public:
    AudioFifoMixer();
    ~AudioFifoMixer();

    void setSampleRate(unsigned int sampleRate);
    void setSinkBuffer(unsigned int frames);  //!< the sink's buffer: start threshold and how long to wait for a late FIFO
    void addFifo(AudioFifo *fifo);
    void removeFifo(const AudioFifo *fifo);

    unsigned int available(int64_t nowMs);   //!< frames that can be mixed now for all playing FIFOs
    unsigned int mix(int32_t *out, unsigned int nbFrames); //!< mixes nbFrames (nbFrames <= available())
    const std::list<AudioFifoReader*>& getReaders() const { return m_readers; }

private:
    std::list<AudioFifoReader*> m_readers;
    unsigned int m_sampleRate;
    unsigned int m_sinkBufferFrames;
    int m_waitLimitMs;
    int64_t m_waitStartMs;
    unsigned int m_minBlock;                 //!< frames: a playing FIFO with less is late
};

#endif // INCLUDE_AUDIOFIFOREADER_H
