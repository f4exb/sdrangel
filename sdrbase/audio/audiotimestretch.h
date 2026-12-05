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

#ifndef INCLUDE_AUDIOTIMESTRETCH_H
#define INCLUDE_AUDIOTIMESTRETCH_H

#include <vector>

#include <QtGlobal>

#include "export.h"

// Changes the duration of mono audio and keeps its pitch (WSOLA: waveform similarity overlap-add). Output
// segments of 24 ms (Hann windows, half overlapped: a hop of 12 ms) are taken from the input at the hop divided by
// the ratio, each moved by up to +-10 ms to where the input looks most like the natural continuation of the segment
// before it (normalised cross-correlation over the overlap), so the joins fall on matching waveform.
// - 24 ms holds two periods of a voice down to 83 Hz; +-10 ms covers a whole period down to 50 Hz. Shorter windows
//   lose low voices, longer ones smear syllables and add latency (about a window and a search range: 34 ms)
// - ratio: output duration / input duration (0.5 to 2). At 1.0 each segment continues the input unmoved: the input
//   comes out unchanged (bit exact) after the latency, also when the ratio returns to 1.0
// - the ratio can change at any time; it applies from the next segment
// - setSampleRate() sizes the buffers (the only allocation) and resets; push() does not allocate
// Used from one thread only.
class SDRBASE_API AudioTimeStretch
{
public:
    AudioTimeStretch();

    void setSampleRate(int sampleRate); //!< sizes the buffers and drops all audio
    int getSampleRate() const { return m_sampleRate; }
    void setRatio(double ratio);        //!< output duration / input duration, clamped to 0.5 .. 2
    double getRatio() const { return m_ratio; }
    void reset();                       //!< drops all audio, keeps rate and ratio
    int getLatency() const { return m_window + m_search; } //!< samples of input held, at most

    template <typename Sink>
    void push(qint16 sample, Sink& sink)
    {
        if (m_inFill >= static_cast<int>(m_in.size())) {
            compact();
        }

        m_in[m_inFill++] = sample;

        while (frameReady())
        {
            const int n = processFrame();

            for (int i = 0; i < n; i++) {
                sink.push(m_out[i]);
            }
        }
    }

private:
    int m_sampleRate;
    double m_ratio;
    int m_window;    //!< samples
    int m_hop;       //!< output hop: half the window
    int m_search;    //!< samples each way
    std::vector<float> m_hann;  //!< window
    std::vector<qint16> m_in;   //!< input, oldest first; m_in[0] is input sample number m_inBase
    int m_inFill;
    qint64 m_inBase;
    double m_nominal;  //!< input position the next segment would start at without the search
    qint64 m_previous; //!< input position the last segment started at; -1: none yet
    std::vector<float> m_tail;  //!< the last segment's second half, windowed: the next one overlaps it
    std::vector<qint16> m_out;  //!< one hop of output

    qint64 nextNominal() const; //!< where the next segment starts before the search
    bool frameReady() const;
    int processFrame();  //!< one segment: returns the samples of m_out that are final
    qint64 bestStart(qint64 nominal) const;
    void compact();      //!< drops input no segment can still use
};

#endif // INCLUDE_AUDIOTIMESTRETCH_H
