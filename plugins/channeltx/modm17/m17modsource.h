///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2019-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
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

#ifndef INCLUDE_M17MODSOURCE_H
#define INCLUDE_M17MODSOURCE_H

#include <QObject>
#include <QVector>
#include <QThread>

#include <iostream>
#include <fstream>

#include "dsp/channelsamplesource.h"
#include "dsp/nco.h"
#include "dsp/interpolator.h"
#include "dsp/firfilter.h"
#include "dsp/filterrc.h"
#include "util/movingaverage.h"
#include "audio/audiofifo.h"
#include "audio/audioblockwriter.h"
#include "audio/audioinputreader.h"
#include "audio/audiorateconverter.h"

#include "m17modsettings.h"

class ChannelAPI;
class M17ModProcessor;
class BasebandSampleSink;

class M17ModSource : public QObject, public ChannelSampleSource
{
    Q_OBJECT
public:
    M17ModSource();
    virtual ~M17ModSource();

    virtual void pull(SampleVector::iterator begin, unsigned int nbSamples);
    virtual void pullOne(Sample& sample);
    virtual void prefetch(unsigned int nbSamples);

    void setInputFileStream(std::ifstream *ifstream) { m_ifstream = ifstream; }
    AudioFifo *getAudioFifo() { return &m_audioFifo; }
    AudioFifo *getFeedbackAudioFifo() { return &m_feedbackAudioFifo; }
    void applyAudioSampleRate(int sampleRate); //!< the modulator's rate (48 kHz): filters and NCOs rebuilt
    void applyMicSampleRate(int sampleRate); //!< the microphone's rate: converted to the modulator's
    void applyFeedbackAudioSampleRate(int sampleRate);
    int getAudioSampleRate() const { return m_audioSampleRate; }
    int getMicSampleRate() const { return m_micSampleRate; }
    int getFeedbackAudioSampleRate() const { return m_feedbackAudioSampleRate; }
    void discardFeedback() { m_feedbackWriter.discard(); } //!< at a new start: no partial block of the last one
    void setChannel(ChannelAPI *channel) { m_channel = channel; }
    double getMagSq() const { return m_magsq; }
    void getLevels(qreal& rmsLevel, qreal& peakLevel, int& numSamples) const
    {
        rmsLevel = m_rmsLevel;
        peakLevel = m_peakLevelOut;
        numSamples = m_levelNbSamples;
    }
    void applySettings(const QStringList& settingsKeys, const M17ModSettings& settings, bool force = false);
    void applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force = false);

    void sendPacket();

private:
    int m_channelSampleRate;
    int m_channelFrequencyOffset;
    M17ModSettings m_settings;
    ChannelAPI *m_channel;

    NCO m_carrierNco;
    NCO m_toneNco;
    float m_modPhasor; //!< baseband modulator phasor
    Complex m_modSample;

    Interpolator m_interpolator;
    Real m_interpolatorDistance;
    Real m_interpolatorDistanceRemain;
    bool m_interpolatorConsumed;

    Interpolator m_feedbackInterpolator;
    Real m_feedbackInterpolatorDistance;
    Real m_feedbackInterpolatorDistanceRemain;
    bool m_feedbackInterpolatorConsumed;

    QVector<qint16> m_modBuffer;
    int m_modBufferFill;

    Lowpass<Real> m_lowpass;

    double m_magsq;
    MovingAverageUtil<double, double, 16> m_movingAverage;

    // The stage's output until the modulator takes it: at most a few samples are left over from a block
    struct MicStageBuffer
    {
        AudioVector m_samples;
        unsigned int m_index = 0;
        void push(const AudioSample& sample) { m_samples.push_back(sample); }
        void clear() { m_samples.clear(); m_index = 0; }
    };

    int m_audioSampleRate; //!< the modulator's: 48 kHz in every mode, whatever the microphone's rate
    int m_micSampleRate;
    AudioFifo m_audioFifo;
    AudioInputReader m_micReader; //!< after its FIFO
    AudioRateConverter m_micStage; //!< microphone to the modulator's rate when they differ
    MicStageBuffer m_micStageBuffer;
    bool m_m17PullAudio;
    int m_m17PullCount;
    bool m_m17FramePending; //!< an audio frame was asked and is not in the processor's FIFO yet
    int m_m17FillAfterRead; //!< the processor's FIFO fill after the last sample was taken
    bool m_m17PullBERT;

    int m_feedbackAudioSampleRate;
    AudioFifo m_feedbackAudioFifo;
    AudioBlockWriter m_feedbackWriter; //!< after its FIFO

    quint32 m_levelCalcCount;
    qreal m_rmsLevel;
    qreal m_peakLevelOut;
    Real m_peakLevel;
    Real m_levelSum;

    std::ifstream *m_ifstream;
    M17ModProcessor *m_processor;
    QThread m_processorThread;
    HighPassFilterRC m_preemphasisFilter;

    static const int m_levelNbSamples;
    static const float m_preemphasis;

    void processOneFeedbackSample(Complex& ci);
    void pullAF(Real& sample, bool& carrier);
    void pullM17(Real& sample, bool& carrier);
    AudioSample nextMicSample();
    unsigned int micSamplesFor(unsigned int nbSamples) const;
    void pushFeedback(Real sample);
    void pushFeedback(std::array<int16_t, 1920>& audioFrame);
    void calculateLevel(Real& sample);
    void modulateSample();

private Q_SLOTS:
    void handleAudio();
};



#endif // INCLUDE_M17MODSOURCE_H
