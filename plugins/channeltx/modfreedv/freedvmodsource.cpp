///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2019-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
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

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <QDebug>

#include "codec2/freedv_api.h"

#include "dsp/basebandsamplesink.h"
#include "freedvmodsource.h"

const int FreeDVModSource::m_levelNbSamples = 80; // every 10ms
const int FreeDVModSource::m_ssbFftLen = 1024;

FreeDVModSource::FreeDVModSource() :
    m_channelSampleRate(48000),
    m_channelFrequencyOffset(0),
    m_modemSampleRate(48000), // // default 2400A mode
    m_lowCutoff(0.0),
    m_hiCutoff(6000.0),
    m_SSBFilter(nullptr),
	m_SSBFilterBuffer(nullptr),
	m_SSBFilterBufferIndex(0),
    m_audioSampleRate(48000),
    m_speechSampleRate(8000),
    m_micReader(&m_audioFifo),
	m_levelCalcCount(0),
	m_peakLevel(0.0f),
	m_levelSum(0.0f),
	m_freeDV(nullptr),
	m_nSpeechSamples(0),
	m_nNomModemSamples(0),
	m_iSpeech(0),
	m_iModem(0),
	m_speechIn(nullptr),
	m_modOut(nullptr),
	m_scaleFactor(SDR_TX_SCALEF),
	m_stretchSpeech(false),
	m_stretchRatio(1.0),
	m_backlogAverage(0.0),
	m_micDue(0.0)
{
    m_audioFifo.setLabel("FreeDVModSource.m_audioFifo");
    m_SSBFilter = new fftfilt(m_lowCutoff / m_audioSampleRate, m_hiCutoff / m_audioSampleRate, m_ssbFftLen);
    m_SSBFilterBuffer = new Complex[m_ssbFftLen>>1]; // filter returns data exactly half of its size
    std::fill(m_SSBFilterBuffer, m_SSBFilterBuffer+(m_ssbFftLen>>1), Complex{0,0});

    m_sum.real(0.0f);
    m_sum.imag(0.0f);
    m_undersampleCount = 0;
    m_sumCount = 0;

	m_magsq = 0.0;

    applyMicRates(); // the codec decimation for the default rates, before any device or mode is applied
    applySettings(QStringList(), m_settings, true);
    applyChannelSettings(m_channelSampleRate, m_channelFrequencyOffset, true);
}

FreeDVModSource::~FreeDVModSource()
{

    delete m_SSBFilter;
    delete[] m_SSBFilterBuffer;

    if (m_freeDV) {
        freedv_close(m_freeDV);
    }
}

void FreeDVModSource::pull(SampleVector::iterator begin, unsigned int nbSamples)
{
    QMutexLocker mlock(&m_mutex);
    std::for_each(
        begin,
        begin + nbSamples,
        [this](Sample& s) {
            pullOne(s);
        }
    );
}

void FreeDVModSource::pullOne(Sample& sample)
{
	Complex ci;

    if (m_interpolatorDistance > 1.0f) // decimate
    {
    	modulateSample();

        while (!m_interpolator.decimate(&m_interpolatorDistanceRemain, m_modSample, &ci))
        {
        	modulateSample();
        }
    }
    else
    {
        if (m_interpolator.interpolate(&m_interpolatorDistanceRemain, m_modSample, &ci))
        {
        	modulateSample();
        }
    }

    m_interpolatorDistanceRemain += m_interpolatorDistance;

    ci *= m_carrierNco.nextIQ(); // shift to carrier frequency
    ci *= 0.891235351562f * SDR_TX_SCALEF; //scaling at -1 dB to account for possible filter overshoot

    double magsq = ci.real() * ci.real() + ci.imag() * ci.imag();
	magsq /= (SDR_TX_SCALED*SDR_TX_SCALED);
	m_movingAverage(magsq);
	m_magsq = m_movingAverage.asDouble();

	sample.m_real = (FixReal) ci.real();
	sample.m_imag = (FixReal) ci.imag();
}

// The microphone is read once per channel block, as much as the block's modem samples take speech for: the codec
// frame is filled from it a speech sample at a time while the frame before it is sent (pullAF). One more speech
// sample than the ratio gives, and one more microphone sample through the stage, are asked: what the block does not
// use is kept for the next one
void FreeDVModSource::prefetch(unsigned int nbSamples)
{
    QMutexLocker mlock(&m_mutex);

    if ((m_settings.m_modAFInput != FreeDVModSettings::FreeDVModInputAudio) || (m_nNomModemSamples <= 0)) {
        return;
    }

    if (m_stretchSpeech)
    {
        readMicStretched(nbSamples);
        return;
    }

    const double nbModem = std::ceil(nbSamples * m_interpolatorDistance) + 1.0;
    const double nbSpeech = std::ceil(nbModem * m_nSpeechSamples / m_nNomModemSamples) + 1.0;
    const double nbDecimated = nbSpeech * m_audioResampler.getDecimation();
    const unsigned int nbMic = m_micStage.isActive() ?
        static_cast<unsigned int>(std::ceil(nbDecimated * (static_cast<double>(m_audioSampleRate) / m_micStage.getOutputRate()))) + 1
        : static_cast<unsigned int>(nbDecimated);
    m_micReader.prefetch(nbMic);
}

// One sample at the rate the codec's decimation runs at: the microphone's, or 48 kHz through the stage.
// Zero when the input is behind (counted by the reader), never a sample twice
AudioSample FreeDVModSource::nextMicSample()
{
    if (!m_micStage.isActive()) {
        return m_micReader.next();
    }

    while (m_micStageBuffer.m_index >= m_micStageBuffer.m_samples.size())
    {
        m_micStageBuffer.clear();
        m_micStage.push(m_micReader.next(), m_micStageBuffer);
    }

    return m_micStageBuffer.m_samples[m_micStageBuffer.m_index++];
}

// The frame's speech samples from m_iSpeech up to nbSpeech, from the block prefetch() read: each from the
// decimation's number of samples at the microphone's rate, or at 48 kHz from the stage
void FreeDVModSource::readMicSpeech(int nbSpeech)
{
    for (; m_iSpeech < nbSpeech; m_iSpeech++)
    {
        qint16 audioSample = getAudioSample();

        while (!m_audioResampler.downSample(audioSample, m_speechIn[m_iSpeech])) {
            audioSample = getAudioSample();
        }

        if (m_settings.m_gaugeInputElseModem) {
            calculateLevel(m_speechIn[m_iSpeech]);
        }
    }
}

qint16 FreeDVModSource::getAudioSample()
{
    return toSpeechInput(nextMicSample());
}

qint16 FreeDVModSource::toSpeechInput(const AudioSample& s) const
{
    const float sample = (s.l + s.r) * (m_settings.m_volumeFactor / 2.0f);
    return static_cast<qint16>(std::max(-32768.0f, std::min(32767.0f, sample)));
}

// The block's time of microphone, read whole: decimated to the speech rate, shortened to the frames' speech rate
// (pitch kept), into the backlog. The microphone is used at real time: the reader holds no excess to trim
void FreeDVModSource::readMicStretched(unsigned int nbSamples)
{
    m_micDue += (static_cast<double>(nbSamples) * m_audioSampleRate) / m_channelSampleRate;
    const auto nbMic = static_cast<unsigned int>(m_micDue);
    m_micDue -= nbMic;
    m_micReader.prefetch(nbMic);

    for (unsigned int i = 0; i < nbMic; i++)
    {
        m_micStageBuffer.clear();
        m_micStage.push(m_micReader.next(), m_micStageBuffer);

        for (const AudioSample& s : m_micStageBuffer.m_samples)
        {
            qint16 speech;

            if (m_audioResampler.downSample(toSpeechInput(s), speech)) {
                m_speechStretch.push(speech, m_speechBacklog);
            }
        }
    }

    m_micStageBuffer.clear();
    const auto limit = static_cast<std::size_t>(m_nSpeechSamples + (m_speechSampleRate * 160) / 1000);

    if (m_speechBacklog.m_samples.size() > limit) // not while the ratio follows the backlog: a frame and 24 ms
    {
        qWarning("FreeDVModSource::readMicStretched: %zu speech samples dropped", m_speechBacklog.m_samples.size() - limit);
        m_speechBacklog.m_samples.erase(m_speechBacklog.m_samples.begin(), m_speechBacklog.m_samples.end() - limit);
    }
}

// The next codec frame from the backlog. The stretch ratio is the frames' own (speech per frame time) trimmed by up
// to 1 % from the backlog averaged over about 1 s: it holds a frame and 24 ms more when the frame is taken, so the
// latency stays bounded whatever the microphone's clock. A frame of zeros when the backlog is short (the start)
void FreeDVModSource::takeStretchedSpeech()
{
    std::vector<int16_t>& backlog = m_speechBacklog.m_samples;
    const auto nbSpeech = static_cast<std::size_t>(m_nSpeechSamples);
    const double target = nbSpeech + (m_speechSampleRate * 24.0) / 1000.0;
    m_backlogAverage += (backlog.size() - m_backlogAverage) / 24.0;
    const double trim = std::max(-0.01, std::min(0.01, (m_backlogAverage - target) / 32000.0));
    m_speechStretch.setRatio(m_stretchRatio * (1.0 - trim));

    if (backlog.size() < nbSpeech)
    {
        std::fill(m_speechIn, m_speechIn + nbSpeech, 0);
        return;
    }

    std::copy(backlog.begin(), backlog.begin() + nbSpeech, m_speechIn);
    backlog.erase(backlog.begin(), backlog.begin() + nbSpeech);

    if (m_settings.m_gaugeInputElseModem)
    {
        for (std::size_t i = 0; i < nbSpeech; i++) {
            calculateLevel(m_speechIn[i]);
        }
    }
}

// Nothing of the speech before (start, other device, rate or mode). The stretch only for a mode whose modem frame
// lasts longer than its speech; the backlog sized for 160 ms of speech beyond what the ratio holds
void FreeDVModSource::resetSpeechStretch()
{
    const double frameSpeechTime = (static_cast<double>(m_nNomModemSamples) * m_speechSampleRate) / m_modemSampleRate;
    m_stretchSpeech = (m_nSpeechSamples > 0) && (frameSpeechTime > m_nSpeechSamples);
    m_stretchRatio = m_stretchSpeech ? m_nSpeechSamples / frameSpeechTime : 1.0;
    m_micDue = 0.0;
    m_backlogAverage = 0.0;
    m_speechBacklog.m_samples.clear();

    if (m_stretchSpeech)
    {
        if (m_speechStretch.getSampleRate() != m_speechSampleRate) {
            m_speechStretch.setSampleRate(m_speechSampleRate);
        }

        m_speechStretch.reset();
        m_speechStretch.setRatio(m_stretchRatio);
        m_speechBacklog.m_samples.reserve(2 * (m_nSpeechSamples + (m_speechSampleRate * 160) / 1000));
    }
}

void FreeDVModSource::modulateSample()
{
    pullAF(m_modSample);
    if (!m_settings.m_gaugeInputElseModem) {
        calculateLevel(m_modSample);
    }
}

void FreeDVModSource::pullAF(Complex& sample)
{
	if (m_settings.m_audioMute)
	{
        sample.real(0.0f);
        sample.imag(0.0f);
        return;
	}

    Complex ci;
    fftfilt::cmplx *filtered;
    int n_out = 0;

    int decim = 1<<(m_settings.m_spanLog2 - 1);
    unsigned char decim_mask = decim - 1; // counter LSB bit mask for decimation by 2^(m_scaleLog2 - 1)

    if (m_iModem >= m_nNomModemSamples)
    {
        switch (m_settings.m_modAFInput)
        {
        case FreeDVModSettings::FreeDVModInputTone:
            for (int i = 0; i < m_nSpeechSamples; i++)
            {
                m_speechIn[i] = m_toneNco.next() * 32768.0f * m_settings.m_volumeFactor;
                if (m_settings.m_gaugeInputElseModem) {
                    calculateLevel(m_speechIn[i]);
                }
            }
            freedv_tx(m_freeDV, m_modOut, m_speechIn);
            break;
        case FreeDVModSettings::FreeDVModInputFile:
            if (m_iModem >= m_nNomModemSamples)
            {
                if (m_ifstream && m_ifstream->is_open())
                {
                    std::fill(m_speechIn, m_speechIn + m_nSpeechSamples, 0);

                    if (m_ifstream->eof())
                    {
                        if (m_settings.m_playLoop)
                        {
                            m_ifstream->clear();
                            m_ifstream->seekg(0, std::ios::beg);
                        }
                    }

                    if (m_ifstream->eof())
                    {
                        std::fill(m_modOut, m_modOut + m_nNomModemSamples, 0);
                    }
                    else
                    {

                        m_ifstream->read(reinterpret_cast<char*>(m_speechIn), sizeof(int16_t) * m_nSpeechSamples);

                        if ((m_settings.m_volumeFactor != 1.0) || m_settings.m_gaugeInputElseModem)
                        {
                            for (int i = 0; i < m_nSpeechSamples; i++)
                            {
                                if (m_settings.m_volumeFactor != 1.0) {
                                    m_speechIn[i] *= m_settings.m_volumeFactor;
                                }
                                if (m_settings.m_gaugeInputElseModem) {
                                    calculateLevel(m_speechIn[i]);
                                }
                            }
                        }

                        freedv_tx(m_freeDV, m_modOut, m_speechIn);
                    }
                }
                else
                {
                    std::fill(m_modOut, m_modOut + m_nNomModemSamples, 0);
                }
            }
            break;
        case FreeDVModSettings::FreeDVModInputAudio:
            if (m_stretchSpeech) {
                takeStretchedSpeech();
            } else {
                readMicSpeech(m_nSpeechSamples); // the rest of the frame
            }

            freedv_tx(m_freeDV, m_modOut, m_speechIn);
            break;
        case FreeDVModSettings::FreeDVModInputCWTone:
            for (int i = 0; i < m_nSpeechSamples; i++)
            {
                Real fadeFactor;

                if (m_cwKeyer.getSample())
                {
                    m_cwKeyer.getCWSmoother().getFadeSample(true, fadeFactor);
                    m_speechIn[i] = m_toneNco.next() * 32768.0f * fadeFactor * m_settings.m_volumeFactor;
                }
                else
                {
                    if (m_cwKeyer.getCWSmoother().getFadeSample(false, fadeFactor))
                    {
                        m_speechIn[i] = m_toneNco.next() * 32768.0f * fadeFactor * m_settings.m_volumeFactor;
                    }
                    else
                    {
                        m_speechIn[i] = 0;
                        m_toneNco.setPhase(0);
                    }
                }

                if (m_settings.m_gaugeInputElseModem) {
                    calculateLevel(m_speechIn[i]);
                }
            }
            freedv_tx(m_freeDV, m_modOut, m_speechIn);
            break;
        case FreeDVModSettings::FreeDVModInputNone:
        default:
            std::fill(m_speechIn, m_speechIn + m_nSpeechSamples, 0);
            freedv_tx(m_freeDV, m_modOut, m_speechIn);
            break;
        }

        m_iModem = 0;
        m_iSpeech = 0; // the next frame's speech: none read yet
    }

    ci.real(m_modOut[m_iModem++] / m_scaleFactor);
    ci.imag(0.0f);

    // The next frame's speech is taken while this one is sent, in step with it (the rest when the codec takes the
    // frame): the microphone is used at the rate it is sent, from the block prefetch() read
    if ((m_settings.m_modAFInput == FreeDVModSettings::FreeDVModInputAudio) && !m_stretchSpeech && (m_iModem < m_nNomModemSamples))
    {
        const int nbSpeechDue = (m_iModem * m_nSpeechSamples) / m_nNomModemSamples;

        if (m_iSpeech < nbSpeechDue) {
            readMicSpeech(nbSpeechDue);
        }
    }

    n_out = m_SSBFilter->runSSB(ci, &filtered, true); // USB

    if (n_out > 0)
    {
        memcpy((void *) m_SSBFilterBuffer, (const void *) filtered, n_out*sizeof(Complex));
        m_SSBFilterBufferIndex = 0;

        for (int i = 0; i < n_out; i++)
        {
            // Downsample by 2^(m_scaleLog2 - 1) for SSB band spectrum display
            // smart decimation with bit gain using float arithmetic (23 bits significand)

            m_sum += filtered[i];

            if (!(m_undersampleCount++ & decim_mask))
            {
                Real avgr = (m_sum.real() / decim) * 0.891235351562f * SDR_TX_SCALEF; //scaling at -1 dB to account for possible filter overshoot
                Real avgi = (m_sum.imag() / decim) * 0.891235351562f * SDR_TX_SCALEF;
                m_sampleBuffer.push_back(Sample(avgr, avgi));
                m_sum.real(0.0);
                m_sum.imag(0.0);
            }
        }

        if (m_spectrumSink) {
            m_spectrumSink->feed(m_sampleBuffer.begin(), m_sampleBuffer.end(), true); // SSB
        }

        m_sampleBuffer.clear();
    }

    sample = m_SSBFilterBuffer[m_SSBFilterBufferIndex++];
}

void FreeDVModSource::calculateLevel(Complex& sample)
{
    Real t = sample.real(); // TODO: possibly adjust depending on sample type

    if (m_levelCalcCount < m_levelNbSamples)
    {
        m_peakLevel = std::max(std::fabs(m_peakLevel), t);
        m_levelSum += t * t;
        m_levelCalcCount++;
    }
    else
    {
        m_rmsLevel = sqrt(m_levelSum / m_levelNbSamples);
        m_peakLevelOut = m_peakLevel;
        m_peakLevel = 0.0f;
        m_levelSum = 0.0f;
        m_levelCalcCount = 0;
    }
}

void FreeDVModSource::calculateLevel(qint16& sample)
{
    Real t = sample / SDR_TX_SCALEF;

    if (m_levelCalcCount < m_levelNbSamples)
    {
        m_peakLevel = std::max(std::fabs(m_peakLevel), t);
        m_levelSum += t * t;
        m_levelCalcCount++;
    }
    else
    {
        m_rmsLevel = sqrt(m_levelSum / m_levelNbSamples);
        m_peakLevelOut = m_peakLevel;
        m_peakLevel = 0.0f;
        m_levelSum = 0.0f;
        m_levelCalcCount = 0;
    }
}

void FreeDVModSource::applyAudioSampleRate(unsigned int sampleRate)
{
    if ((sampleRate == 0) || (sampleRate > INT32_MAX))
    {
        qWarning("FreeDVModSource::applyAudioSampleRate: invalid sample rate %u", sampleRate);
        return;
    }

    qDebug("FreeDVModSource::applyAudioSampleRate: %u", sampleRate);
    QMutexLocker mlock(&m_mutex);
    m_micReader.setInputSampleRate(static_cast<int>(sampleRate)); // FIFO and buffers: only when the rate changes
    m_audioSampleRate = static_cast<int>(sampleRate);
    applyMicRates();
}

// The codec takes speech at its own rate (8 kHz): a microphone rate that is a multiple of it is decimated by the
// whole ratio; any other goes to 48 kHz through one stage first, then is decimated by 6
void FreeDVModSource::applyMicRates()
{
    const int dspRate = (m_audioSampleRate % m_speechSampleRate == 0) ? m_audioSampleRate : 48000;

    if (m_micStage.setRates(m_audioSampleRate, dspRate, m_speechSampleRate / 2.0)) {
        m_micStageBuffer.clear();
    }

    m_audioResampler.setDecimation(dspRate / m_speechSampleRate);
    m_audioResampler.setAudioFilters(dspRate, dspRate, 250, 3300);
    resetSpeechStretch();
    qDebug("FreeDVModSource::applyMicRates: microphone %d S/s, stage %s, decimation %d to %d S/s speech, stretch %s %.4f",
        m_audioSampleRate, m_micStage.isActive() ? "to 48000 S/s" : "off", dspRate / m_speechSampleRate, m_speechSampleRate,
        m_stretchSpeech ? "on" : "off", m_stretchRatio);
}

void FreeDVModSource::applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force)
{
    qDebug() << "FreeDVMod::applyChannelSettings:"
            << " channelSampleRate: " << channelSampleRate
            << " channelFrequencyOffset: " << channelFrequencyOffset;

    if ((channelFrequencyOffset != m_channelFrequencyOffset) ||
        (channelSampleRate != m_channelSampleRate) || force)
    {
        m_carrierNco.setFreq(channelFrequencyOffset, channelSampleRate);
    }

    if ((channelSampleRate != m_channelSampleRate) || force)
    {
        m_interpolatorDistanceRemain = 0;
        m_interpolatorConsumed = false;
        m_interpolatorDistance = (Real) m_modemSampleRate / (Real) channelSampleRate;
        m_interpolator.create(48, m_modemSampleRate, m_hiCutoff, 3.0);
    }

    m_channelSampleRate = channelSampleRate;
    m_channelFrequencyOffset = channelFrequencyOffset;
}

void FreeDVModSource::applyFreeDVMode(FreeDVModSettings::FreeDVMode mode)
{
    m_hiCutoff = FreeDVModSettings::getHiCutoff(mode);
    m_lowCutoff = FreeDVModSettings::getLowCutoff(mode);
    int modemSampleRate = FreeDVModSettings::getModSampleRate(mode);
    QMutexLocker mlock(&m_mutex);

    m_SSBFilter->create_filter(m_lowCutoff / modemSampleRate, m_hiCutoff / modemSampleRate);

    // baseband interpolator and filter
    if (modemSampleRate != m_modemSampleRate)
    {
        m_interpolatorDistanceRemain = 0;
        m_interpolatorConsumed = false;
        m_interpolatorDistance = (Real) modemSampleRate / (Real) m_channelSampleRate;
        m_interpolator.create(48, modemSampleRate, m_hiCutoff, 3.0);
        m_modemSampleRate = modemSampleRate;
    }

    // FreeDV object

    if (m_freeDV) {
        freedv_close(m_freeDV);
    }

    int fdv_mode = -1;

    switch(mode)
    {
    case FreeDVModSettings::FreeDVMode700C:
        fdv_mode = FREEDV_MODE_700C;
        m_scaleFactor = SDR_TX_SCALEF / 6.4f;
        break;
    case FreeDVModSettings::FreeDVMode700D:
        fdv_mode = FREEDV_MODE_700D;
        m_scaleFactor = SDR_TX_SCALEF / 3.2f;
        break;
    case FreeDVModSettings::FreeDVMode800XA:
        fdv_mode = FREEDV_MODE_800XA;
        m_scaleFactor = SDR_TX_SCALEF / 10.3f;
        break;
    case FreeDVModSettings::FreeDVMode1600:
        fdv_mode = FREEDV_MODE_1600;
        m_scaleFactor = SDR_TX_SCALEF / 4.0f;
        break;
    case FreeDVModSettings::FreeDVMode2400A:
    default:
        fdv_mode = FREEDV_MODE_2400A;
        m_scaleFactor = SDR_TX_SCALEF / 2.0f; // the FSK modem's output peaks at half scale: IQ peak about -6 dBFS
        break;
    }

    if (fdv_mode == FREEDV_MODE_700D)
    {
        struct freedv_advanced adv;
        adv.interleave_frames = 1;
        m_freeDV = freedv_open_advanced(fdv_mode, &adv);
    }
    else
    {
        m_freeDV = freedv_open(fdv_mode);
    }

    if (m_freeDV)
    {
        freedv_set_test_frames(m_freeDV, 0);
        freedv_set_snr_squelch_thresh(m_freeDV, -100.0);
        freedv_set_squelch_en(m_freeDV, 1);
        freedv_set_clip(m_freeDV, 0);
        freedv_set_tx_bpf(m_freeDV, 1);
        freedv_set_ext_vco(m_freeDV, 0);

        int nSpeechSamples = freedv_get_n_speech_samples(m_freeDV);
        int nNomModemSamples = freedv_get_n_nom_modem_samples(m_freeDV);
        int Fs = freedv_get_modem_sample_rate(m_freeDV);
        int Rs = freedv_get_modem_symbol_rate(m_freeDV);

        if (nSpeechSamples != m_nSpeechSamples)
        {
            if (m_speechIn) {
                delete[] m_speechIn;
            }

            m_speechIn = new int16_t[nSpeechSamples];
            m_nSpeechSamples = nSpeechSamples;
        }

        if (nNomModemSamples != m_nNomModemSamples)
        {
            if (m_modOut) {
                delete[] m_modOut;
            }

            m_modOut = new int16_t[nNomModemSamples];
            m_nNomModemSamples = nNomModemSamples;
        }

        m_iSpeech = 0;
        m_iModem = 0;

        int speechSampleRate = freedv_get_speech_sample_rate(m_freeDV);

        if (speechSampleRate > 0)
        {
            m_speechSampleRate = speechSampleRate;
            applyMicRates();
        }

        qDebug() << "FreeDVMod::applyFreeDVMode:"
                << " fdv_mode: " << fdv_mode
                << " m_modemSampleRate: " << m_modemSampleRate
                << " m_lowCutoff: " << m_lowCutoff
                << " m_hiCutoff: " << m_hiCutoff
                << " Fs: " << Fs
                << " Rs: " << Rs
                << " m_speechSampleRate: " << m_speechSampleRate
                << " m_nSpeechSamples: " << m_nSpeechSamples
                << " m_nNomModemSamples: " << m_nNomModemSamples;
    }
}

void FreeDVModSource::applySettings(const QStringList& settingsKeys, const FreeDVModSettings& settings, bool force)
{
    if ((settingsKeys.contains("toneFrequency") && (settings.m_toneFrequency != m_settings.m_toneFrequency)) || force) {
        m_toneNco.setFreq(settings.m_toneFrequency, m_channelSampleRate);
    }

    if ((settingsKeys.contains("modAFInput") && (settings.m_modAFInput != m_settings.m_modAFInput)) || force)
    {
        if (settings.m_modAFInput == FreeDVModSettings::FreeDVModInputAudio) {
            connect(&m_audioFifo, SIGNAL(dataReady()), this, SLOT(handleAudio()), Qt::UniqueConnection);
        } else {
            disconnect(&m_audioFifo, SIGNAL(dataReady()), this, SLOT(handleAudio()));
        }
    }

    if ((settingsKeys.contains("modAFInput") && (settings.m_modAFInput != m_settings.m_modAFInput))
     || (settingsKeys.contains("audioDeviceName") && (settings.m_audioDeviceName != m_settings.m_audioDeviceName)) || force)
    {
        QMutexLocker mlock(&m_mutex);
        m_micReader.clear(); // no audio of the other device or input
        m_micStageBuffer.clear();
        resetSpeechStretch();
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }
}

void FreeDVModSource::handleAudio()
{
    m_micReader.readFifo();
}
