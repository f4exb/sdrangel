///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2019-2020, 2022-2023 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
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

#include <stdio.h>
#include <complex.h>
#include <algorithm>

#include <QTime>
#include <QDebug>

#include "dsp/basebandsamplesink.h"
#include "dsp/datafifo.h"
#include "pipes/datapipes.h"
#include "util/messagequeue.h"
#include "maincore.h"

#include "rdsparser.h"
#include "bfmdemodsink.h"

// Discriminator output for 75 kHz deviation: 2 * 75000 / 750000 = 0.2
const int  BFMDemodSink::default_excursion = 750000;
// 75 kHz deviation at volume 2.0 gives -6 dBFS
const Real BFMDemodSink::m_audioGain = 16384.0f / (0.2f * 2.0f);

// Audio filter: flat to the AF bandwidth, 80 dB down 3.5 kHz above it (pilot rejection).
// 128 phases for rates that are not a multiple of the audio rate.
static void createAudioFilter(Interpolator& filter, int channelSampleRate, int audioSampleRate, Real afBandwidth)
{
    double stop = std::min(afBandwidth + 3500.0, 0.5 * audioSampleRate);
    double pass = std::min((double) afBandwidth, stop - 1000.0);
    filter.createKaiser(128, channelSampleRate, pass, stop, 80.0);
}

// Stereo blend from CNR (the levels in the settings): full stereo from the stereo level,
// mono at the mono level, linear in between; high blend: the difference above 3 kHz gone at
// its level. The controls follow the CNR only beyond a 1 dB dead band (no pumping on small
// changes); attack / release as set, high blend twice as fast, soft mute 0.12 s / 0.5 s.
static const float blendDeadBand = 1.0f;
static const float muteDeadBand = 1.0f;

// Soft mute below its CNR (at most 18 dB): 1.5 dB per dB down to 12 dB, 2 dB per dB below,
// at most 30 dB. No steeper, so a weak fading station does not swing the level, and quiet at
// the edge of reception
static const float softMuteKneeCNR = 12.0f;
static const float softMuteMaxDB = 30.0f;

static float softMuteDB(float cnr, float softMuteStart)
{
    if (cnr >= softMuteStart) {
        return 0.0f;
    }

    const float knee = std::min(softMuteKneeCNR, softMuteStart);
    const float db = 1.5f * (softMuteStart - std::max(cnr, knee)) + 2.0f * std::max(knee - cnr, 0.0f);
    return std::min(db, softMuteMaxDB);
}

// First order follower: attack toward a lower CNR, release toward a higher one; within
// deadBand of the CNR it holds
static float cnrControl(float c, float cnr, float dt, float attack, float release, float deadBand)
{
    if (std::fabs(cnr - c) <= deadBand) {
        return c;
    }

    float target = (cnr < c) ? cnr + deadBand : cnr - deadBand;
    float a = dt / std::max((cnr < c) ? attack : release, dt);
    return c + std::min(a, 1.0f) * (target - c);
}

void BFMDemodSink::updateBlendControls()
{
    const float dt = 0.001f;
    float cnr = m_cnr.valid() ? m_cnr.getCNRdB() : 0.0f;

    if (!m_cnr.enabled())
    {
        // no CNR at RF BW <= 140 kHz: full stereo with pilot lock, no soft mute
        m_blendLo = m_blendHi = m_stereoOn ? 1.0f : 0.0f;
        m_muteTarget = 1.0f;
        return;
    }

    const float stereo = m_settings.m_blendStereoCNR;
    const float mono = std::min(m_settings.m_blendMonoCNR, stereo - 1.0f);
    const float hiMono = std::clamp(m_settings.m_highBlendMonoCNR, mono, stereo - 1.0f);

    if (m_stereoOn && m_cnr.valid())
    {
        if (!m_blendStarted) // at the pilot: from the CNR, then following it
        {
            m_blendCNR = m_hiBlendCNR = cnr;
            m_blendStarted = true;
        }

        m_blendCNR = cnrControl(m_blendCNR, cnr, dt, m_settings.m_blendAttack, m_settings.m_blendRelease, blendDeadBand);
        m_hiBlendCNR = cnrControl(m_hiBlendCNR, cnr, dt, 0.5f * m_settings.m_blendAttack, 0.5f * m_settings.m_blendRelease, blendDeadBand);
        m_blendLo = std::clamp((m_blendCNR - mono) / (stereo - mono), 0.0f, 1.0f);
        m_blendHi = std::clamp((m_hiBlendCNR - hiMono) / (stereo - hiMono), 0.0f, 1.0f);
        // above 3 kHz never more stereo than below
        m_blendHi = m_settings.m_highBlend ? std::min(m_blendHi, m_blendLo) : m_blendLo;
    }
    else
    {
        m_blendLo = m_blendHi = 0.0f;
        m_blendStarted = false;
    }

    if (m_settings.m_softMute && m_cnr.valid())
    {
        // no need to follow above the start
        const float muteStart = std::min(m_settings.m_softMuteCNR, 18.0f);
        const bool seed = m_retuneSeed && (m_retuneCount >= retuneMuteSamples());

        if (seed) { // the retune mute ends: from the new CNR, not from the old station's
            m_muteCNR = std::min(cnr, muteStart);
        }

        m_muteCNR = std::min(cnrControl(m_muteCNR, cnr, dt, 0.12f, 0.5f, muteDeadBand), muteStart);
        m_muteTarget = std::pow(10.0f, -softMuteDB(m_muteCNR, muteStart) / 20.0f);

        if (seed)
        {
            m_muteGain = m_muteTarget;
            m_retuneSeed = false;
        }
    }
    else
    {
        m_muteTarget = 1.0f;
    }
}

void BFMDemodSink::processBlend(Real& sum, Real& diff)
{
    // difference split at 3 kHz (linear phase); sum and difference delayed to stay aligned
    Real low = m_hiBlendFilter.filter(diff);
    Real sumDelayed = m_blendDelaySum[m_blendDelayPtr];
    Real diffDelayed = m_blendDelayDiff[m_blendDelayPtr];
    m_blendDelaySum[m_blendDelayPtr] = sum;
    m_blendDelayDiff[m_blendDelayPtr] = diff;
    m_blendDelayPtr = (m_blendDelayPtr + 1) % m_blendDelaySum.size();
    sum = sumDelayed;
    diff = m_blendLo * low + m_blendHi * (diffDelayed - low);
}

Real BFMDemodSink::softMuteGain()
{
    if (!m_settings.m_stereoBlend || !m_settings.m_softMute) {
        return 1.0f;
    }

    m_muteGain += 0.02f * (m_muteTarget - m_muteGain); // ~1 ms at 48 kHz: no step
    return m_muteGain;
}

// Retune: as a tuner's preset tuning, the quality detectors start again and settle under a mute
// of 32 ms (2 ms down, 10 ms up)
int BFMDemodSink::retuneMuteSamples() const
{
    return (32 * m_audioSampleRate) / 1000;
}

void BFMDemodSink::retune()
{
    m_cnr.reset(0.032);
    m_blendStarted = false;
    m_stereoOn = false;
    m_pilotAvg = 0.0f;
    m_retuneCount = 0;
    m_retuneSeed = true;
}

Real BFMDemodSink::retuneGain()
{
    if (m_retuneCount < 0) {
        return 1.0f;
    }

    const int down = (2 * m_audioSampleRate) / 1000;
    const int up = (10 * m_audioSampleRate) / 1000;
    const int hold = retuneMuteSamples();
    const int n = m_retuneCount++;
    Real g;

    if (n < down) {
        g = 1.0f - (Real) n / down;
    } else if (n < hold) {
        g = 0.0f;
    } else if (n < hold + up) {
        g = (Real) (n - hold) / up;
    } else {
        g = 1.0f;
        m_retuneCount = -1;
    }

    return g;
}

void BFMDemodSink::processRDS(const Complex& sample)
{
    bool bit;

    if (m_rdsDemod.process(sample, bit))
    {
        // a group slot: the display takes the complete groups
        if (m_rdsDecoder.frameSync(bit, m_rdsDemod.getSoft()) && (m_rdsDecoder.getGroupMask() == 0xF))
        {
            QMutexLocker locker(&m_rdsParserMutex); // Read from the GUI and web API threads
            m_rdsParser.parseGroup(m_rdsDecoder.getGroup());
        }
    }
}

void BFMDemodSink::initBlend()
{
    m_hiBlendFilter.create(m_hiBlendTaps, m_audioSampleRate, 3000.0);
    m_blendDelaySum.assign(m_hiBlendTaps / 2, 0.0f);
    m_blendDelayDiff.assign(m_hiBlendTaps / 2, 0.0f);
    m_blendDelayPtr = 0;
    m_controlPeriod = std::max(1, m_audioSampleRate / 1000);
    m_controlCount = 0;
}

BFMDemodSink::BFMDemodSink() :
    m_channel(nullptr),
    m_channelSampleRate(48000),
    m_inputSampleRate(48000),
    m_channelFrequencyOffset(0),
    m_audioSampleRate(48000),
    m_audioWriter(&m_audioFifo, 1.0),
    m_pilotPLL(19000/384000, 50/384000, 0.01),
    m_deemphasisFilterX(m_settings.getDeEmphasisTimeConstant() * 48000),
    m_deemphasisFilterY(m_settings.getDeEmphasisTimeConstant() * 48000),
	m_fmExcursion(default_excursion),
	m_diffGain(2.0),
	m_stereoMix(0.0),
	m_pilotAvg(0.0),
	m_pilotAvgA(0.0),
	m_stereoOn(false),
	m_blendStarted(false),
	m_blendCNR(BFMDemodSettings::m_blendMonoCNRDefault),
	m_hiBlendCNR(BFMDemodSettings::m_blendMonoCNRDefault),
	m_blendLo(0.0),
	m_blendHi(0.0),
	m_muteCNR(BFMDemodSettings::m_softMuteCNRDefault),
	m_muteTarget(1.0),
	m_muteGain(1.0),
	m_retuneCount(-1),
	m_retuneSeed(false),
	m_blendDelayPtr(0),
	m_controlPeriod(48),
	m_controlCount(0),
	m_rds57Phase(0.0),
	m_rds57Step(2.0 * M_PI * 57000.0 / 48000.0)
{
    m_magsq = 0.0f;
    m_magsqSum = 0.0f;
    m_magsqPeak = 0.0f;
    m_magsqCount = 0;

    m_squelchLevel = 0;
    m_squelchState = 0;

    m_interpolatorDistance = 0.0f;
    m_interpolatorDistanceRemain = 0.0f;

    m_interpolatorRDSDistance = 0.0f;
    m_interpolatorRDSDistanceRemain = 0.0f;


    m_spectrumSink = nullptr;
    m_m1Arg = 0;

    m_rfFilter = new fftfilt(-50000.0 / 384000.0, 50000.0 / 384000.0, filtFftLen);

	m_deemphasisFilterX.configure(m_settings.getDeEmphasisTimeConstant() * m_channelSampleRate);
	m_deemphasisFilterY.configure(m_settings.getDeEmphasisTimeConstant() * m_channelSampleRate);
 	m_phaseDiscri.setFMScaling(384000/m_fmExcursion);

    m_demodBuffer.resize(1<<13);
    m_demodBufferFill = 0;

	initBlend();
	applySettings(QStringList(), m_settings, true);
    applyChannelSettings(m_channelSampleRate, m_channelFrequencyOffset, true);
}

BFMDemodSink::~BFMDemodSink()
{
    delete m_rfFilter;
}

void BFMDemodSink::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end)
{
	Complex ci, cr;
	fftfilt::cmplx *rf;
	int rf_out;
	double msq;
	Real demod;

	m_sampleBuffer.clear();

	for (SampleVector::const_iterator it = begin; it != end; ++it)
	{
		Complex c(it->real() / SDR_RX_SCALEF, it->imag() / SDR_RX_SCALEF);
		c *= m_nco.nextIQ();

		if ((m_decimator.getDecim() > 1) && !m_decimator.decimate(c, c)) {
			continue; // half-band decimation to the demodulator's rate
		}

		rf_out = m_rfFilter->runFilt(c, &rf); // filter RF before demod

		for (int i =0 ; i  <rf_out; i++)
		{
			msq = rf[i].real()*rf[i].real() + rf[i].imag()*rf[i].imag();
            m_magsqSum += msq;

            if (msq > m_magsqPeak) {
                m_magsqPeak = msq;
            }

            m_magsqCount++;

			if (msq >= m_squelchLevel)
			{
			    if (m_squelchState < m_settings.m_rfBandwidth / 10) { // twice attack and decay rate
			        m_squelchState++;
			    }
			}
			else
			{
			    if (m_squelchState > 0) {
			        m_squelchState--;
			    }
			}

			if (m_squelchState > m_settings.m_rfBandwidth / 20) { // squelch open
				demod = m_phaseDiscri.phaseDiscriminator(rf[i]);
			} else {
				demod = 0;
			}

			if (m_settings.m_stereoBlend) {
				m_cnr.process(demod * 5.0f); // 1.0 = 75 kHz
			}

			if (!m_settings.m_showPilot) {
				m_sampleBuffer.push_back(Sample(demod * SDR_RX_SCALEF, 0.0));
			}

			// RDS also uses the pilot PLL's third harmonic. Keep the reference
			// running when mono audio is selected so RDS is independent of the
			// audio output mode and can free-run for mono+RDS transmissions.
			if (m_settings.m_audioStereo || m_settings.m_rdsActive)
			{
				m_pilotPLL.process(demod, m_pilotPLLSamples);
				// Stereo indicator with hysteresis on the averaged in-phase pilot level:
				// 0.2 = 75 kHz deviation; on at 4 % (3 kHz), off at 2.7 % (2.025 kHz)
				m_pilotAvg += m_pilotAvgA * (m_pilotPLL.get_pilot_level() - m_pilotAvg);

				if (!m_stereoOn && m_pilotPLL.locked() && (m_pilotAvg > 0.2f * 0.04f)) {
					m_stereoOn = true;
				} else if (m_stereoOn && (m_pilotAvg < 0.2f * 0.027f)) {
					m_stereoOn = false;
				}
			}

			if (m_settings.m_rdsActive)
			{
				// 57 kHz: 3 x pilot (in phase or quadrature, EN 50067 1.2), I and Q to RDSDemod.
				// Without pilot lock: fixed 57 kHz.
				m_rds57Phase += m_rds57Step;

				if (m_rds57Phase > 2.0 * M_PI) {
					m_rds57Phase -= 2.0 * M_PI;
				}

				Real phi3 = m_pilotPLL.locked() ? 3.0 * m_pilotPLLSamples[3] : m_rds57Phase;
				Complex r(demod * 2.0 * std::cos(phi3), demod * 2.0 * std::sin(phi3));

				if (m_interpolatorRDSDistance < 1.0f) // channel rate below 250 kHz: interpolate
				{
					while (!m_interpolatorRDS.interpolate(&m_interpolatorRDSDistanceRemain, r, &cr))
					{
						processRDS(cr);
						m_interpolatorRDSDistanceRemain += m_interpolatorRDSDistance;
					}
				}
				else if (m_interpolatorRDS.decimate(&m_interpolatorRDSDistanceRemain, r, &cr))
				{
					processRDS(cr);
					m_interpolatorRDSDistanceRemain += m_interpolatorRDSDistance;
				}
			}

			Real sampleStereo = 0.0f;
			Real diffDeemph = 0.0f;

			// Process stereo if stereo mode is selected

			if (m_settings.m_audioStereo)
			{
				if (m_settings.m_showPilot) {
					m_sampleBuffer.push_back(Sample(m_pilotPLLSamples[1] * SDR_RX_SCALEF, 0.0)); // debug 38 kHz pilot
				}

				// Product with the 38 kHz reference gives S/2 (ITU-R BS.450): gain 2 for
				// L = M + S, R = M - S, with the discriminator's 38 kHz response compensated
				Real diff = m_settings.m_lsbStereo ?
					demod * m_diffGain * (m_pilotPLLSamples[1] + m_pilotPLLSamples[2]) :
					demod * m_diffGain * m_pilotPLLSamples[1];
				// de-emphasis at the channel rate
				m_deemphasisFilterY.process(diff, diffDeemph);
			}

			// De-emphasis at the channel rate (RC response error < 0.05 dB at 15 kHz).
			// Sum (real) and difference (imaginary) share one real-tap audio filter.
			Real demodDeemph;
			m_deemphasisFilterX.process(demod, demodDeemph);
			Complex e(demodDeemph, diffDeemph);

			if (m_interpolator.decimate(&m_interpolatorDistanceRemain, e, &ci))
			{
				sampleStereo = ci.imag();
                qint16 sample_l;
                qint16 sample_r;

                Real sampleSum = ci.real();

                if (m_settings.m_stereoBlend && (++m_controlCount >= m_controlPeriod))
                {
                    updateBlendControls();
                    m_controlCount = 0;
                }

				if (m_settings.m_audioStereo)
				{
                    // difference only with pilot lock, 100 ms fade
                    Real target = m_stereoOn ? 1.0f : 0.0f;
                    Real step = 1.0f / (0.1f * m_audioSampleRate);
                    m_stereoMix += std::clamp(target - m_stereoMix, -step, step);

                    if (m_settings.m_stereoBlend) {
                        processBlend(sampleSum, sampleStereo);
                    }

                    sampleStereo *= m_stereoMix;
                    Real gain = softMuteGain() * retuneGain();
                    sample_l = audioSample((sampleSum + sampleStereo) * gain);
                    sample_r = audioSample((sampleSum - sampleStereo) * gain);
				}
				else
				{
					qint16 sample = audioSample(sampleSum * softMuteGain() * retuneGain());
                    sample_l = sample;
                    sample_r = sample;
				}

                if (m_settings.m_audioMute) {
                    m_audioWriter.push(AudioSample{0, 0});
                } else {
                    m_audioWriter.push(AudioSample{sample_l, sample_r});
                }

                m_demodBuffer[m_demodBufferFill++] = sample_l;
                m_demodBuffer[m_demodBufferFill++] = sample_r;

                if (m_demodBufferFill >= m_demodBuffer.size())
                {
                    QList<ObjectPipe*> dataPipes;
                    MainCore::instance()->getDataPipes().getDataPipes(m_channel, "demod", dataPipes);

                    if (dataPipes.size() > 0)
                    {
                        QList<ObjectPipe*>::iterator it = dataPipes.begin();

                        for (; it != dataPipes.end(); ++it)
                        {
                            DataFifo *fifo = qobject_cast<DataFifo*>((*it)->m_element);

                            if (fifo) {
                                fifo->write((quint8*) &m_demodBuffer[0], m_demodBuffer.size() * sizeof(qint16), DataFifo::DataTypeCI16);
                            }
                        }
                    }

                    m_demodBufferFill = 0;
                }

				m_interpolatorDistanceRemain += m_interpolatorDistance;
			}
		}
	}

	if (m_spectrumSink && (m_sampleBuffer.size() != 0))
	{
		m_spectrumSink->feed(m_sampleBuffer.begin(), m_sampleBuffer.end(), true);
		m_sampleBuffer.clear();
	}
}

void BFMDemodSink::applyAudioSampleRate(int sampleRate)
{
    if (sampleRate < 0)
    {
        qWarning("BFMDemodSink::applyAudioSampleRate: invalid sample rate: %d", sampleRate);
        return;
    }

    qDebug("BFMDemodSink::applyAudioSampleRate: %u", sampleRate);

    createAudioFilter(m_interpolator, m_channelSampleRate, sampleRate, m_settings.m_afBandwidth);
    m_interpolatorDistanceRemain = (Real) m_channelSampleRate / sampleRate;
    m_interpolatorDistance =  (Real) m_channelSampleRate / (Real) sampleRate;
    m_audioWriter.setSampleRate(sampleRate); // FIFO and 20 ms block: only when the rate changes
    m_audioSampleRate = sampleRate;
    initBlend();

    if (m_channel)
    {
        QList<ObjectPipe*> pipes;
        MainCore::instance()->getMessagePipes().getMessagePipes(m_channel, "reportdemod", pipes);

        for (const auto& pipe : pipes)
        {
            MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);
            if (messageQueue) {
                messageQueue->push(MainCore::MsgChannelDemodReport::create(m_channel, sampleRate));
            }
        }
    }
}

void BFMDemodSink::applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force)
{
    qDebug() << "BFMDemodSink::applyChannelSettings:"
            << " channelSampleRate: " << channelSampleRate
            << " channelFrequencyOffset: " << channelFrequencyOffset;

    if((channelFrequencyOffset != m_channelFrequencyOffset) ||
        (channelSampleRate != m_inputSampleRate) || force)
    {
        m_nco.setFreq(-channelFrequencyOffset, channelSampleRate);
    }

    // Half-band decimation to the lowest rate >= 1.2 x RF bandwidth
    unsigned int log2Decim = 0;

    while ((log2Decim < 3) && ((channelSampleRate >> (log2Decim + 1)) >= 1.2 * m_settings.m_rfBandwidth)) {
        log2Decim++;
    }

    int demodSampleRate = channelSampleRate >> log2Decim;
    m_inputSampleRate = channelSampleRate;

    if ((1u << log2Decim) != m_decimator.getDecim()) {
        m_decimator.setLog2Decim(log2Decim);
    }

    channelSampleRate = demodSampleRate; // below: the demodulator's rate

    if ((channelSampleRate != m_channelSampleRate) || force)
    {
        m_pilotPLL.configure(19000.0/channelSampleRate, 50.0/channelSampleRate, 0.01);
        m_pilotAvgA = 1.0 - std::exp(-1.0 / (0.05 * channelSampleRate));

        m_deemphasisFilterX.configure(m_settings.getDeEmphasisTimeConstant() * channelSampleRate);
        m_deemphasisFilterY.configure(m_settings.getDeEmphasisTimeConstant() * channelSampleRate);
        m_rds57Step = 2.0 * M_PI * 57000.0 / channelSampleRate;

        createAudioFilter(m_interpolator, channelSampleRate, m_audioSampleRate, m_settings.m_afBandwidth);
        m_interpolatorDistanceRemain = (Real) channelSampleRate / m_audioSampleRate;
        m_interpolatorDistance =  (Real) channelSampleRate / (Real) m_audioSampleRate;

        m_interpolatorRDS.create(4, channelSampleRate, 600.0);
        m_interpolatorRDSDistanceRemain = (Real) channelSampleRate / 250000.0;
        m_interpolatorRDSDistance =  (Real) channelSampleRate / 250000.0;

        Real lowCut = -(m_settings.m_rfBandwidth / 2.0) / channelSampleRate;
        Real hiCut  = (m_settings.m_rfBandwidth / 2.0) / channelSampleRate;
        m_rfFilter->create_filter(lowCut, hiCut);
        m_phaseDiscri.setFMScaling(channelSampleRate / m_fmExcursion);
        m_cnr.configure(channelSampleRate, 0.45 * m_settings.m_rfBandwidth);
        // discriminator response sinc(f / rate), compensated at 38 kHz
        double x = M_PI * 38000.0 / channelSampleRate;
        m_diffGain = 2.0 * x / std::sin(x);
    }

    m_channelSampleRate = channelSampleRate;
    m_channelFrequencyOffset = channelFrequencyOffset;
}

void BFMDemodSink::applySettings(const QStringList& settingsKeys, const BFMDemodSettings& settings, bool force)
{
    qDebug() << "BFMDemodSink::applySettings: MsgConfigureBFMDemod:" << settings.getDebugString(settingsKeys, force);

    if ((settingsKeys.contains("audioStereo") && (settings.m_audioStereo != m_settings.m_audioStereo)) || force)
    {
        m_pilotPLL.configure(19000.0/m_channelSampleRate, 50.0/m_channelSampleRate, 0.01);
        applyAudioSampleRate(m_audioSampleRate); // re-apply audio sample rate to reconfigure interpolators
    }

    if ((settingsKeys.contains("deEmphasis") && (settings.getDeEmphasisTimeConstant() != m_settings.getDeEmphasisTimeConstant())) || force)
    {
        m_deemphasisFilterX.configure(settings.getDeEmphasisTimeConstant() * m_channelSampleRate);
        m_deemphasisFilterY.configure(settings.getDeEmphasisTimeConstant() * m_channelSampleRate);
    }

    if ((settingsKeys.contains("afBandwidth") && (settings.m_afBandwidth != m_settings.m_afBandwidth)) || force)
    {
        createAudioFilter(m_interpolator, m_channelSampleRate, m_audioSampleRate, settings.m_afBandwidth);
        m_interpolatorDistanceRemain = (Real) m_channelSampleRate / m_audioSampleRate;
        m_interpolatorDistance =  (Real) m_channelSampleRate / (Real) m_audioSampleRate;

        m_interpolatorRDS.create(4, m_channelSampleRate, 600.0);
        m_interpolatorRDSDistanceRemain = (Real) m_channelSampleRate / 250000.0;
        m_interpolatorRDSDistance =  (Real) m_channelSampleRate / 250000.0;

        m_lowpass.create(21, m_audioSampleRate, settings.m_afBandwidth);
    }

    if ((settingsKeys.contains("rfBandwidth") && (settings.m_rfBandwidth != m_settings.m_rfBandwidth)) || force)
    {
        Real lowCut = -(settings.m_rfBandwidth / 2.0) / m_channelSampleRate;
        Real hiCut  = (settings.m_rfBandwidth / 2.0) / m_channelSampleRate;
        m_rfFilter->create_filter(lowCut, hiCut);
        m_phaseDiscri.setFMScaling(m_channelSampleRate / m_fmExcursion);
        // CNR bands within the flat part of the RF filter
        m_cnr.configure(m_channelSampleRate, 0.45 * settings.m_rfBandwidth);
    }

    if ((settingsKeys.contains("squelch") && (settings.m_squelch != m_settings.m_squelch)) || force) {
        m_squelchLevel = std::pow(10.0, settings.m_squelch / 10.0);
    }

    bool rfBandwidthChanged = settingsKeys.contains("rfBandwidth") && (settings.m_rfBandwidth != m_settings.m_rfBandwidth);

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }

    if (rfBandwidthChanged || force) { // the decimation follows the RF bandwidth
        applyChannelSettings(m_inputSampleRate, m_channelFrequencyOffset, true);
    }
}
