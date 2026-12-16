///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2026 Jon Beniston, M7RCE <jon@beniston.com>                     //
// Some code by AI                                                               //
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

#ifndef INCLUDE_BFMMODSOURCE_H
#define INCLUDE_BFMMODSOURCE_H

#include <memory>
#include <vector>

#include <QObject>
#include <QVector>

#include "dsp/channelsamplesource.h"
#include "dsp/nco.h"
#include "dsp/interpolator.h"
#include "dsp/fftfilt.h"
#include "util/movingaverage.h"
#include "dsp/cwkeyer.h"
#include "dsp/fmpreemphasis.h"
#include "audio/audiofifo.h"
#include "audio/audioblockwriter.h"
#include "audio/audioinputreader.h"
#include "audio/audiofilereader.h"

#include "bfmmodsettings.h"
#include "rdsencoder.h"
#include "dsp/lookaheadlimiter.h"

class ChannelAPI;
class AudioFileReader;

class BFMModSource : public QObject, public ChannelSampleSource
{
    Q_OBJECT
public:
    BFMModSource();
    virtual ~BFMModSource();

    virtual void pull(SampleVector::iterator begin, unsigned int nbSamples);
    virtual void pullOne(Sample& sample);
    virtual void prefetch(unsigned int nbSamples);

    void setInputFileReader(AudioFileReader *audioFileReader) { m_audioFileReader = audioFileReader; }
    AudioFifo *getAudioFifo() { return &m_audioFifo; }
    AudioFifo *getFeedbackAudioFifo() { return &m_feedbackAudioFifo; }
    void applyAudioSampleRate(int sampleRate);
    void applyFeedbackAudioSampleRate(int sampleRate);
    int getAudioSampleRate() const { return m_audioSampleRate; }
    int getFeedbackAudioSampleRate() const { return m_feedbackAudioSampleRate; }
    void discardFeedback() { m_feedbackWriter.discard(); } //!< at a new start: no partial block of the last one
    void setChannel(ChannelAPI *channel) { m_channel = channel; }
    CWKeyer& getCWKeyer() { return m_cwKeyer; }
    double getMagSq() const { return m_magsq; }
    void getLevels(qreal& rmsLevel, qreal& peakLevel, int& numSamples) const
    {
        rmsLevel = m_rmsLevel;
        peakLevel = m_peakLevelOut;
        numSamples = m_levelNbSamples;
    }
    void applySettings(const QStringList& settingsKeys, const BFMModSettings& settings, bool force = false);
    void applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force = false);

    // SCA subcarrier transmitters, each with its own audio input FIFO and input device
    AudioFifo *getSCAAudioFifo(int i) { return &m_scaFifo[i]; }
    void applySCAAudioSampleRate(int i, int sampleRate);
    int getSCAAudioSampleRate(int i) const { return m_scaAudioRate[i]; }
    bool getSCATransmitting(int i) const { return m_scaTx[i].ready(); }
    double getSCAPeak(int i) const { return m_scaTx[i].peak(); }

private:
    FMSubcarrierTx m_scaTx[BFMModSettings::m_nbSCA];
    AudioFifo m_scaFifo[BFMModSettings::m_nbSCA];
    std::vector<std::unique_ptr<AudioInputReader>> m_scaReader;
    int m_scaAudioRate[BFMModSettings::m_nbSCA];
    double m_scaTonePhase[BFMModSettings::m_nbSCA];
    double m_scaToneGain[BFMModSettings::m_nbSCA];
    Real m_scaInjection = 0.0f; //!< Share of the multiplex taken by the subcarriers being sent (1.0 = the FM deviation)
    void applySCA(int i); //!< Starts or restarts SCA transmitter i from its settings and the sample rates, or stops it
    void updateSCAInjection();
    Real scaMultiplex(); //!< Next multiplex sample of all subcarriers being sent (1.0 = the FM deviation)
    Real scaAudio(int i);
    AudioFileReader m_scaFile[BFMModSettings::m_nbSCA];
    void openSCAFile(int i);

    int m_channelSampleRate;
    int m_channelFrequencyOffset;
    BFMModSettings m_settings;
    ChannelAPI *m_channel;

    NCO m_carrierNco;
    NCO m_toneNco;
    NCO m_cwToneNco;
    float m_modPhasor; //!< baseband modulator phasor
    double m_mpxPhase; //!< phase of the common 19 kHz multiplex reference
    Complex m_modSample;
    FMPreemphasis m_preemphasisLeft;
    FMPreemphasis m_preemphasisRight;
    RDSEncoder m_rdsEncoder;
    LookaheadLimiter m_lookaheadLimiter; //!< Limits overshoot from audio interpolation

    Interpolator m_interpolator;
    Real m_interpolatorDistance;
    Real m_interpolatorDistanceRemain;

    Interpolator m_feedbackInterpolator;
    Real m_feedbackInterpolatorDistance;
    Real m_feedbackInterpolatorDistanceRemain;

    QVector<qint16> m_demodBuffer;
    int m_demodBufferFill;

    fftfilt* m_rfFilter;
    static const int m_rfFilterFFTLength;
    fftfilt::cmplx *m_rfFilterBuffer;
    int m_rfFilterBufferIndex;

    double m_magsq;
    MovingAverageUtil<double, double, 16> m_movingAverage;

    int m_audioSampleRate;
    AudioFifo m_audioFifo;
    AudioInputReader m_micReader; //!< after its FIFO

    int m_feedbackAudioSampleRate;
    AudioFifo m_feedbackAudioFifo;
    AudioBlockWriter m_feedbackWriter; //!< after its FIFO

    quint32 m_levelCalcCount;
    qreal m_rmsLevel;
    qreal m_peakLevelOut;
    Real m_peakLevel;
    Real m_levelSum;

    AudioFileReader *m_audioFileReader;
    CWKeyer m_cwKeyer;

    Real m_limiterGain;    //!< Stereo-linked peak limiter gain
    Real m_limiterRelease; //!< Per audio sample release coefficient of the limiter

    static const int m_levelNbSamples;

    void processOneSample(Complex& ci);
    void pullAF(Real& left, Real& right);
    void pushFeedback(Complex sample);
    void calculateLevel(const Real& sample);
    void modulateAudio();
    void applyLimiter(Real& left, Real& right);
    void createAudioInterpolator(Real afBandwidth);
    void createRFFilter(Real rfBandwidth, int channelSampleRate);
    static Real audioCutoff(Real afBandwidth, int audioSampleRate);

private slots:
    void handleAudio();
};

#endif // INCLUDE_BFMMODSOURCE_H
