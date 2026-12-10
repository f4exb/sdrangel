///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2024 Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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
#include <algorithm>

#include <QTime>
#include <QDebug>

#include "dsp/spectrumvis.h"
#include "dsp/datafifo.h"
#include "util/db.h"
#include "util/messagequeue.h"
#include "maincore.h"
#include "RXA.hpp"
#include "meter.hpp"
#include "patchpanel.hpp"
#include "wcpAGC.hpp"
#include "anr.hpp"
#include "emnr.hpp"
#include "snba.hpp"
#include "anf.hpp"
#include "anb.hpp"
#include "nob.hpp"
#include "amd.hpp"
#include "fmd.hpp"
#include "ssql.hpp"
#include "amsq.hpp"
#include "fmsq.hpp"
#include "eqp.hpp"
#include "shift.hpp"
#include "speak.hpp"

#include "wdsprxsink.h"

const int WDSPRxSink::m_ssbFftLen = 2048;
const int WDSPRxSink::m_wdspSampleRate = 48000;
const int WDSPRxSink::m_wdspBufSize = 512;

WDSPRxSink::SpectrumProbe::SpectrumProbe(SampleVector& sampleVector) :
    m_sampleVector(sampleVector),
    m_spanLog2(0),
    m_dsb(false),
    m_usb(true),
    m_undersampleCount(0),
    m_sum(0)
{}

void WDSPRxSink::SpectrumProbe::setSpanLog2(int spanLog2)
{
    m_spanLog2 = spanLog2;
}

void WDSPRxSink::SpectrumProbe::proceed(const float *in, int nb_samples)
{
    int decim = 1<<(m_spanLog2 - 1);
    unsigned char decim_mask = decim - 1; // counter LSB bit mask for decimation by 2^(m_scaleLog2 - 1)

    for (int i = 0; i < nb_samples; i++)
    {
        float cr = in[2*i+1];
        float ci = in[2*i];
        m_sum += std::complex<float>{cr, ci};

        if (decim == 1)
        {
            m_sampleVector.push_back(Sample(cr*SDR_RX_SCALEF, ci*SDR_RX_SCALEF));
        }
        else
        {
            if (!(m_undersampleCount++ & decim_mask))
            {
                float avgr = m_sum.real() / (float) decim;
                float avgi = m_sum.imag() / (float) decim;

                if (!m_dsb && !m_usb)
                { // invert spectrum for LSB
                    m_sampleVector.push_back(Sample(avgi*SDR_RX_SCALEF, avgr*SDR_RX_SCALEF));
                }
                else
                {
                    m_sampleVector.push_back(Sample(avgr*SDR_RX_SCALEF, avgi*SDR_RX_SCALEF));
                }

                m_sum = 0;
            }
        }
    }
}

WDSPRxSink::WDSPRxSink() :
        m_channel(nullptr),
        m_squelchDelayLine(2*48000),
        m_audioActive(false),
        m_spectrumSink(nullptr),
        m_spectrumProbe(m_sampleBuffer),
        m_inCount(0),
        m_audioWriter(&m_audioFifo, 1.0),
        m_audioSampleRate(48000),
        m_audioResample(false),
        m_audioInterpolatorDistance(1.0f),
        m_audioInterpolatorDistanceRemain(0.0f)
{
	m_Bandwidth = 5000;
	m_channelSampleRate = 48000;
	m_channelFrequencyOffset = 0;

	m_undersampleCount = 0;

    m_demodBuffer.resize(1<<12);
    m_demodBufferFill = 0;

    m_sAvg = 0.0;
    m_sPeak = 0.0;
    m_sCount = m_wdspBufSize;

    m_rxa = new WDSP::RXA(
        m_wdspSampleRate, // input samplerate
        m_wdspSampleRate, // output samplerate
        m_wdspSampleRate, // sample rate for mainstream dsp processing (dsp)
        m_wdspBufSize     // number complex samples processed per buffer in mainstream dsp processing
    );
    m_rxa->setSpectrumProbe(&m_spectrumProbe);
    m_rxa->setPassband(0, m_Bandwidth);

    applyChannelSettings(m_channelSampleRate, m_channelFrequencyOffset, true);
	applySettings(QStringList(), m_settings, true);
}

WDSPRxSink::~WDSPRxSink()
{
    delete m_rxa;
}

void WDSPRxSink::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end)
{
    if (m_channelSampleRate == 0) {
        return;
    }

    Complex ci;
    QList<ObjectPipe*> dataPipes;
    MainCore::instance()->getDataPipes().getDataPipes(m_channel, "demod", dataPipes);

	for(SampleVector::const_iterator it = begin; it < end; ++it)
	{
		Complex c(it->real(), it->imag());
		c *= m_nco.nextIQ();

        if (m_interpolatorDistance < 1.0f) // interpolate
        {
            while (!m_interpolator.interpolate(&m_interpolatorDistanceRemain, c, &ci))
            {
                processOneSample(ci, dataPipes);
                m_interpolatorDistanceRemain += m_interpolatorDistance;
            }
        }
        else
        {
            if (m_interpolator.decimate(&m_interpolatorDistanceRemain, c, &ci))
            {
                processOneSample(ci, dataPipes);
                m_interpolatorDistanceRemain += m_interpolatorDistance;
            }
        }
    }
}

void WDSPRxSink::getMagSqLevels(double& avg, double& peak, int& nbSamples) const
{
    avg = m_sAvg;
    peak = m_sPeak;
    nbSamples = m_sCount;
}

void WDSPRxSink::processOneSample(const Complex &ci, QList<ObjectPipe*>& dataPipes)
{
    m_rxa->get_inbuff()[2*m_inCount] = ci.imag() / SDR_RX_SCALEF;
    m_rxa->get_inbuff()[2*m_inCount+1] = ci.real() / SDR_RX_SCALEF;

    if (++m_inCount == m_rxa->get_insize())
    {
        m_rxa->execute();

        m_sCount = m_wdspBufSize;
        m_sAvg = m_rxa->smeter->getMeter(WDSP::RXA::RXA_S_AV);
        m_sPeak = m_rxa->smeter->getMeter(WDSP::RXA::RXA_S_PK);

        for (int i = 0; i < m_rxa->get_outsize(); i++)
        {
            Complex z(m_rxa->get_outbuff()[2*i+1] * 32768.0, m_rxa->get_outbuff()[2*i] * 32768.0); // (right, left)

            if (!m_audioResample)
            {
                outputSample(z, dataPipes);
            }
            else if (m_audioInterpolatorDistance < 1.0f) // to a higher audio rate
            {
                Complex zo;

                while (!m_audioInterpolator.interpolate(&m_audioInterpolatorDistanceRemain, z, &zo))
                {
                    outputSample(zo, dataPipes);
                    m_audioInterpolatorDistanceRemain += m_audioInterpolatorDistance;
                }
            }
            else
            {
                Complex zo;

                if (m_audioInterpolator.decimate(&m_audioInterpolatorDistanceRemain, z, &zo))
                {
                    outputSample(zo, dataPipes);
                    m_audioInterpolatorDistanceRemain += m_audioInterpolatorDistance;
                }
            }
        } // result loop

        if (m_spectrumSink && (m_sampleBuffer.size() != 0))
        {
            m_spectrumSink->feed(m_sampleBuffer.begin(), m_sampleBuffer.end(), !m_settings.m_dsb);
            m_sampleBuffer.clear();
        }

        m_inCount = 0;
    }
}

void WDSPRxSink::outputSample(const Complex &z, QList<ObjectPipe*>& dataPipes)
{
    qint16 zr = (qint16) std::clamp(z.real(), -32768.0f, 32767.0f);
    qint16 zi = (qint16) std::clamp(z.imag(), -32768.0f, 32767.0f);

    if (!dataPipes.empty())
    {
        if (m_settings.m_audioBinaural)
        {
            m_demodBuffer[m_demodBufferFill++] = zr;
            m_demodBuffer[m_demodBufferFill++] = zi;
        }
        else
        {
            Real demod = (zr + zi) * 0.7;
            auto sample = (qint16)(demod);
            m_demodBuffer[m_demodBufferFill++] = sample;
        }

        if (m_demodBufferFill >= m_demodBuffer.size())
        {
            for (auto dataPipe : dataPipes)
            {
                DataFifo *fifo = qobject_cast<DataFifo*>(dataPipe->m_element);

                if (fifo)
                {
                    fifo->write(
                        (quint8*) &m_demodBuffer[0],
                        m_demodBuffer.size() * sizeof(qint16),
                        m_settings.m_audioBinaural ? DataFifo::DataTypeCI16 : DataFifo::DataTypeI16
                    );
                }
            }

            m_demodBufferFill = 0;
        }
    }

    if (m_settings.m_audioMute) {
        m_audioWriter.push(AudioSample{0, 0});
    } else {
        m_audioWriter.push(AudioSample{zi, zr}); // l, r
    }
}

void WDSPRxSink::applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force)
{
    qDebug() << "WDSPRxSink::applyChannelSettings:"
            << " channelSampleRate: " << channelSampleRate
            << " channelFrequencyOffset: " << channelFrequencyOffset;

    if ((m_channelFrequencyOffset != channelFrequencyOffset) ||
        (m_channelSampleRate != channelSampleRate) || force)
    {
        m_nco.setFreq(-channelFrequencyOffset, channelSampleRate);
    }

    if ((m_channelSampleRate != channelSampleRate) || force)
    {
        Real interpolatorBandwidth = (m_Bandwidth * 1.5f) > channelSampleRate ? channelSampleRate : (m_Bandwidth * 1.5f);
        m_interpolator.create(16, channelSampleRate, interpolatorBandwidth, 2.0f);
        m_interpolatorDistanceRemain = 0;
        m_interpolatorDistance = (Real) channelSampleRate / (Real) m_wdspSampleRate;
    }

    m_channelSampleRate = channelSampleRate;
    m_channelFrequencyOffset = channelFrequencyOffset;
}

void WDSPRxSink::applyAudioSampleRate(int sampleRate)
{
    qDebug("WDSPRxSink::applyAudioSampleRate: %d", sampleRate);

    Real interpolatorBandwidth = (m_Bandwidth * 1.5f) > m_channelSampleRate ? m_channelSampleRate : (m_Bandwidth * 1.5f);
    m_interpolator.create(16, m_channelSampleRate, interpolatorBandwidth, 2.0f);
    m_interpolatorDistanceRemain = 0;
    m_interpolatorDistance = (Real) m_channelSampleRate / (Real) m_wdspSampleRate;

    // WDSP's blocks need whole-number rate ratios (48000 to 44100 would keep the 48000 block size): its output
    // stays at m_wdspSampleRate and is resampled here. 80 dB from the lower Nyquist up; flat to 4 kHz under it,
    // or to 0.8 of it at low rates (3.2 kHz at an 8 kHz output).
    m_audioResample = (sampleRate != m_wdspSampleRate);

    if (m_audioResample)
    {
        double stop = 0.5 * std::min(sampleRate, m_wdspSampleRate);
        double pass = stop - std::min(4000.0, 0.2 * stop);
        m_audioInterpolator.createKaiser(128, m_wdspSampleRate, pass, stop, 80.0);
        m_audioInterpolatorDistance = (Real) m_wdspSampleRate / (Real) sampleRate;
        m_audioInterpolatorDistanceRemain = 0;
    }

    m_audioWriter.setSampleRate(sampleRate); // FIFO and 20 ms blocks: only when the rate changes
    m_audioSampleRate = sampleRate;

    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(m_channel, "reportdemod", pipes);

    if (!pipes.empty())
    {
        for (const auto& pipe : pipes)
        {
            MessageQueue* messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);

            if (messageQueue)
            {
                MainCore::MsgChannelDemodReport *msg = MainCore::MsgChannelDemodReport::create(m_channel, sampleRate);
                messageQueue->push(msg);
            }
        }
    }
}

void WDSPRxSink::applySettings(const QStringList& settingsKeys, const WDSPRxSettings& settings, bool force)
{
    qDebug() << "WDSPRxSink::applySettings:" << settings.getDebugString(settingsKeys, force);


    // RIT

    if ((settingsKeys.contains("rit") && (m_settings.m_rit != settings.m_rit)) ||
        (settingsKeys.contains("ritFrequency") && (m_settings.m_ritFrequency != settings.m_ritFrequency)) || force)
    {
        m_rxa->shift->SetFreq(settings.m_ritFrequency);
        m_rxa->shift->SetRun(settings.m_rit ? 1 : 0);
    }

    // Filter and mode

    if((settingsKeys.contains("highCutoff") && (m_settings.m_profiles[m_settings.m_profileIndex].m_highCutoff != settings.m_profiles[settings.m_profileIndex].m_highCutoff)) ||
        (settingsKeys.contains("lowCutoff") && (m_settings.m_profiles[m_settings.m_profileIndex].m_lowCutoff != settings.m_profiles[settings.m_profileIndex].m_lowCutoff)) ||
        (settingsKeys.contains("fftWindow") && (m_settings.m_profiles[m_settings.m_profileIndex].m_fftWindow != settings.m_profiles[settings.m_profileIndex].m_fftWindow)) ||
        (settingsKeys.contains("demod") && (m_settings.m_demod != settings.m_demod)) ||
        (settingsKeys.contains("dsb") && (m_settings.m_dsb != settings.m_dsb)) || force)
    {
        float band;
        float low;
        float high;
        float fLow;
        float fHigh;
        bool usb;
        bool dsb;

        band = settings.m_profiles[settings.m_profileIndex].m_highCutoff;
        high = band;
        low = settings.m_profiles[settings.m_profileIndex].m_lowCutoff;

        if (band < 0)
        {
            band = -band;
            m_spectrumProbe.setUSB(false);
            usb = false;
        }
        else
        {
            m_spectrumProbe.setUSB(true);
            usb = true;
        }

        m_Bandwidth = band;

        if (high < low)
        {
            if (settings.m_dsb)
            {
                fLow = high;
                fHigh = -high;
                m_spectrumProbe.setDSB(true);
                dsb = true;
            }
            else
            {
                fLow = high;
                fHigh = low;
                m_spectrumProbe.setDSB(false);
                dsb = false;
            }
        }
        else
        {
            if (settings.m_dsb)
            {
                fLow = -high;
                fHigh = high;
                m_spectrumProbe.setDSB(true);
                dsb = true;
            }
            else
            {
                fLow = low;
                fHigh = high;
                m_spectrumProbe.setDSB(false);
                dsb = false;
            }
        }

        Real interpolatorBandwidth = (m_Bandwidth * 1.5f) > m_channelSampleRate ? m_channelSampleRate : (m_Bandwidth * 1.5f);
        m_interpolator.create(16, m_channelSampleRate, interpolatorBandwidth, 2.0f);
        m_interpolatorDistanceRemain = 0;
        m_interpolatorDistance = (Real) m_channelSampleRate / (Real) m_wdspSampleRate; // WDSP input is at its own rate

        m_rxa->setPassband(fLow, fHigh);
        // Only when this update carries a window: a snapshot built before a queued
    // window change would otherwise put the old one back.
    if (settingsKeys.contains("fftWindow") || force) {
        m_rxa->nbpSetWindow(settings.m_profiles[settings.m_profileIndex].m_fftWindow);
    }

        if (settings.m_demod == WDSPRxProfile::DemodSSB)
        {
            if (dsb) {
                m_rxa->setMode(WDSP::RXA::RXA_DSB);
            } else {
                m_rxa->setMode(usb ? WDSP::RXA::RXA_USB : WDSP::RXA::RXA_LSB);
            }
        }
        else if (settings.m_demod == WDSPRxProfile::DemodAM)
        {
            m_rxa->setMode(WDSP::RXA::RXA_AM);
        }
        else if (settings.m_demod == WDSPRxProfile::DemodSAM)
        {
            m_rxa->setMode(WDSP::RXA::RXA_SAM);

            if (dsb) {
                m_rxa->amd->setSBMode(0);
            } else {
                m_rxa->amd->setSBMode(usb ? 2 : 1);
            }
        }
        else if (settings.m_demod == WDSPRxProfile::DemodFMN)
        {
            m_rxa->setMode(WDSP::RXA::RXA_FM);
        }
    }

    if ((settingsKeys.contains("spanLog2") && (m_settings.m_profiles[settings.m_profileIndex].m_spanLog2 != settings.m_profiles[settings.m_profileIndex].m_spanLog2)) || force) {
        m_spectrumProbe.setSpanLog2(settings.m_profiles[settings.m_profileIndex].m_spanLog2);
    }

    // Noise Reduction

    if ((settingsKeys.contains("dnr") && (m_settings.m_dnr != settings.m_dnr))
    || (settingsKeys.contains("nrScheme") && (m_settings.m_nrScheme != settings.m_nrScheme)) || force)
    {
        m_rxa->setANRRun(0);
        m_rxa->setEMNRRun(0);

        if (settings.m_dnr)
        {
            switch (settings.m_nrScheme)
            {
            case WDSPRxProfile::NRSchemeNR:
                m_rxa->setANRRun(1);
                break;
            case WDSPRxProfile::NRSchemeNR2:
                m_rxa->setEMNRRun(1);
                break;
            default:
                break;
            }
        }
    }

    if ((settingsKeys.contains("nrPosition") && (m_settings.m_nrPosition != settings.m_nrPosition)) || force)
    {
        switch (settings.m_nrPosition)
        {
        case WDSPRxProfile::NRPositionPreAGC:
            m_rxa->setANRPosition(0);
            m_rxa->setEMNRPosition(0);
            break;
        case WDSPRxProfile::NRPositionPostAGC:
            m_rxa->setANRPosition(1);
            m_rxa->setEMNRPosition(1);
            break;
        default:
            break;
        }
    }

    if ((settingsKeys.contains("nr2Gain") && (m_settings.m_nr2Gain != settings.m_nr2Gain)) || force)
    {
        switch (settings.m_nr2Gain)
        {
        case WDSPRxProfile::NR2GainLinear:
            m_rxa->emnr->setGainMethod(0);
            break;
        case WDSPRxProfile::NR2GainLog:
            m_rxa->emnr->setGainMethod(1);
            break;
        case WDSPRxProfile::NR2GainGamma:
            m_rxa->emnr->setGainMethod(2);
            break;
        default:
            break;
        }
    }

    if ((settingsKeys.contains("nr2NPE") && (m_settings.m_nr2NPE != settings.m_nr2NPE)) || force)
    {
        switch (settings.m_nr2NPE)
        {
        case WDSPRxProfile::NR2NPEOSMS:
            m_rxa->emnr->setNpeMethod(0);
            break;
        case WDSPRxProfile::NR2NPEMMSE:
            m_rxa->emnr->setNpeMethod(1);
            break;
        default:
            break;
        }
    }

    if ((settingsKeys.contains("nr2ArtifactReduction") && (m_settings.m_nr2ArtifactReduction != settings.m_nr2ArtifactReduction)) || force) {
        m_rxa->emnr->setAeRun(settings.m_nr2ArtifactReduction ? 1 : 0);
    }

    if ((settingsKeys.contains("anf") && (m_settings.m_anf != settings.m_anf)) || force) {
        m_rxa->setANFRun(settings.m_anf ? 1 : 0);
    }

    // Caution: Causes corruption
    if ((settingsKeys.contains("snb") && (m_settings.m_snb != settings.m_snb)) || force) {
        m_rxa->setSNBARun(settings.m_snb ? 1 : 0);
    }

    // CW Peaking

    if ((settingsKeys.contains("cwPeaking") && (m_settings.m_cwPeaking != settings.m_cwPeaking)) || force) {
        m_rxa->speak->setRun(settings.m_cwPeaking ? 1 : 0);
    }

    if ((settingsKeys.contains("cwPeakFrequency") && (m_settings.m_cwPeakFrequency != settings.m_cwPeakFrequency)) || force) {
        m_rxa->speak->setFreq(settings.m_cwPeakFrequency);
    }

    if ((settingsKeys.contains("cwBandwidth") && (m_settings.m_cwBandwidth != settings.m_cwBandwidth)) || force) {
        m_rxa->speak->setBandwidth(settings.m_cwBandwidth);
    }

    if ((settingsKeys.contains("cwGain") && (m_settings.m_cwGain != settings.m_cwGain)) || force) {
        m_rxa->speak->setGain(settings.m_cwGain);
    }

    // Noise Blanker

    if ((settingsKeys.contains("dnb") && (m_settings.m_dnb != settings.m_dnb))
    || (settingsKeys.contains("nbScheme") && (m_settings.m_nbScheme != settings.m_nbScheme)) || force)
    {
        m_rxa->anb->setRun(0);
        m_rxa->nob->setRun(0);

        if (settings.m_dnb)
        {
            switch(settings.m_nbScheme)
            {
            case WDSPRxProfile::NBSchemeNB:
                m_rxa->anb->setRun(1);
                break;
            case WDSPRxProfile::NBSchemeNB2:
                m_rxa->nob->setRun(1);
                break;
            default:
                break;
            }
        }
    }

    if ((settingsKeys.contains("nbSlewTime") && (m_settings.m_nbSlewTime != settings.m_nbSlewTime)) || force)
    {
        m_rxa->anb->setTau(settings.m_nbSlewTime * 0.001);
        m_rxa->nob->setTau(settings.m_nbSlewTime * 0.001);
    }

    if ((settingsKeys.contains("nbLeadTime") && (m_settings.m_nbLeadTime != settings.m_nbLeadTime)) || force)
    {
        m_rxa->anb->setAdvtime(settings.m_nbLeadTime * 0.001);
        m_rxa->nob->setAdvtime(settings.m_nbLeadTime * 0.001);
    }

    if ((settingsKeys.contains("nbLagTime") && (m_settings.m_nbLagTime != settings.m_nbLagTime)) || force)
    {
        m_rxa->anb->setHangtime(settings.m_nbLagTime * 0.001);
        m_rxa->nob->setHangtime(settings.m_nbLagTime * 0.001);
    }

    if ((settingsKeys.contains("nbThreshold") && (m_settings.m_nbThreshold != settings.m_nbThreshold)) || force)
    {
        m_rxa->anb->setThreshold(settings.m_nbThreshold);
        m_rxa->nob->setThreshold(settings.m_nbThreshold);
    }

    if ((settingsKeys.contains("nbAvgTime") && (m_settings.m_nbAvgTime != settings.m_nbAvgTime)) || force)
    {
        m_rxa->anb->setBacktau(settings.m_nbAvgTime * 0.001);
        m_rxa->nob->setBacktau(settings.m_nbAvgTime * 0.001);
    }

    // AM option

    if ((settingsKeys.contains("amFadeLevel") && (m_settings.m_amFadeLevel != settings.m_amFadeLevel)) || force) {
        m_rxa->amd->setFadeLevel(settings.m_amFadeLevel);
    }

    // FM options

    if ((settingsKeys.contains("fmDeviation") && (m_settings.m_fmDeviation != settings.m_fmDeviation)) || force) {
        m_rxa->fmd->setDeviation(settings.m_fmDeviation);
    }

    if ((settingsKeys.contains("fmAFLow") && (m_settings.m_fmAFLow != settings.m_fmAFLow))
    || (settingsKeys.contains("fmAFHigh") && (m_settings.m_fmAFHigh != settings.m_fmAFHigh)) || force)
    {
        m_rxa->fmd->setAFFilter(settings.m_fmAFLow, settings.m_fmAFHigh);
    }

    if ((settingsKeys.contains("fmAFLimiter") && (m_settings.m_fmAFLimiter != settings.m_fmAFLimiter)) || force) {
        m_rxa->fmd->setLimRun(settings.m_fmAFLimiter ? 1 : 0);
    }

    if ((settingsKeys.contains("fmAFLimiterGain") && (m_settings.m_fmAFLimiterGain != settings.m_fmAFLimiterGain)) || force) {
        m_rxa->fmd->setLimGain(settings.m_fmAFLimiterGain);
    }

    if ((settingsKeys.contains("fmCTCSSNotch") && (m_settings.m_fmCTCSSNotch != settings.m_fmCTCSSNotch)) || force) {
        m_rxa->fmd->setCTCSSRun(settings.m_fmCTCSSNotch ? 1 : 0);
    }

    if ((settingsKeys.contains("fmCTCSSNotchFrequency") && (m_settings.m_fmCTCSSNotchFrequency != settings.m_fmCTCSSNotchFrequency)) || force) {
        m_rxa->fmd->setCTCSSFreq(settings.m_fmCTCSSNotchFrequency);
    }

    // Squelch

    if ((settingsKeys.contains("squelch") && (m_settings.m_squelch != settings.m_squelch))
    || (settingsKeys.contains("squelchThreshold") && (m_settings.m_squelchThreshold != settings.m_squelchThreshold))
    || (settingsKeys.contains("squelchMode") && (m_settings.m_squelchMode != settings.m_squelchMode)) || force)
    {
        m_rxa->ssql->setRun(0);
        m_rxa->amsq->setRun(0);
        m_rxa->fmsq->setRun(0);

        if (settings.m_squelch)
        {
            switch(settings.m_squelchMode)
            {
            case WDSPRxProfile::SquelchModeVoice:
            {
                m_rxa->ssql->setRun(1);
                double threshold = 0.0075 * settings.m_squelchThreshold;
                m_rxa->ssql->setThreshold(threshold);
            }
                break;
            case WDSPRxProfile::SquelchModeAM:
            {
                m_rxa->amsq->setRun(1);
                double threshold = ((settings.m_squelchThreshold / 100.0) * 160.0) - 160.0;
                m_rxa->amsq->setThreshold(threshold);
            }
                break;
            case WDSPRxProfile::SquelchModeFM:
            {
                m_rxa->fmsq->setRun(1);
                double threshold = pow(10.0, -2.0 * ((double) settings.m_squelchThreshold) / 100.0);
                qDebug("WDSPRxSink::applySettings: FM squelch %lf", threshold);
                m_rxa->fmsq->setThreshold(threshold);
            }
                break;
            default:
                break;
            }
        }
    }

    if ((settingsKeys.contains("ssqlTauMute") && (m_settings.m_ssqlTauMute != settings.m_ssqlTauMute)) || force) {
        m_rxa->ssql->setTauMute(settings.m_ssqlTauMute);
    }

    if ((settingsKeys.contains("ssqlTauUnmute") && (m_settings.m_ssqlTauUnmute != settings.m_ssqlTauUnmute)) || force) {
        m_rxa->ssql->setTauUnMute(settings.m_ssqlTauUnmute);
    }

    if ((settingsKeys.contains("amsqMaxTail") && (m_settings.m_amsqMaxTail != settings.m_amsqMaxTail)) || force) {
        m_rxa->amsq->setMaxTail(settings.m_amsqMaxTail);
    }

    // Equalizer

    if ((settingsKeys.contains("equalizer") && (m_settings.m_equalizer != settings.m_equalizer)) || force) {
        m_rxa->eqp->setRun(settings.m_equalizer ? 1 : 0);
    }

    if ((settingsKeys.contains("eqF") && (m_settings.m_eqF != settings.m_eqF))
    || (settingsKeys.contains("eqG") && (m_settings.m_eqG != settings.m_eqG)) || force)
    {
        m_rxa->eqp->setProfile(10, settings.m_eqF.data(), settings.m_eqG.data());
    }

    // Audio panel

    if ((settingsKeys.contains("volume") && (m_settings.m_volume != settings.m_volume)) || force) {
        m_rxa->panel->setGain1(settings.m_volume);
    }

    if ((settingsKeys.contains("audioBinaural") && (m_settings.m_audioBinaural != settings.m_audioBinaural))
    || (settingsKeys.contains("audioPan") && (m_settings.m_audioPan != settings.m_audioPan))
    || (settingsKeys.contains("audioFlipChannels") && (m_settings.m_audioFlipChannels != settings.m_audioFlipChannels)) || force)
    {
        if (settings.m_audioBinaural)
        {
            m_rxa->panel->setCopy(settings.m_audioFlipChannels ? 3 : 0);
            m_rxa->panel->setPan(settings.m_audioPan);
        }
        else
        {
            m_rxa->panel->setCopy(settings.m_audioFlipChannels ? 2 : 1);
            m_rxa->panel->setPan(0.5);
        }
    }

    // AGC

    if ((settingsKeys.contains("agc") && (m_settings.m_agc != settings.m_agc))
    || (settingsKeys.contains("agcMode") && (m_settings.m_agcMode != settings.m_agcMode))
    || (settingsKeys.contains("agcSlope") && (m_settings.m_agcSlope != settings.m_agcSlope))
    || (settingsKeys.contains("agcHangThreshold") && (m_settings.m_agcHangThreshold != settings.m_agcHangThreshold))
    || (settingsKeys.contains("agcGain") && (m_settings.m_agcGain != settings.m_agcGain)) || force)
    {
        m_rxa->agc->setSlope(settings.m_agcSlope);
        m_rxa->agc->setTop((float) settings.m_agcGain);

        if (settings.m_agc)
        {
            switch (settings.m_agcMode)
            {
            case WDSPRxProfile::WDSPRxAGCMode::AGCLong:
                m_rxa->agc->setMode(1);
                m_rxa->agc->setAttack(2);
                m_rxa->agc->setHang(2000);
                m_rxa->agc->setDecay(2000);
                m_rxa->agc->setHangThreshold(settings.m_agcHangThreshold);
                break;
            case WDSPRxProfile::WDSPRxAGCMode::AGCSlow:
                m_rxa->agc->setMode(2);
                m_rxa->agc->setAttack(2);
                m_rxa->agc->setHang(1000);
                m_rxa->agc->setDecay(500);
                m_rxa->agc->setHangThreshold(settings.m_agcHangThreshold);
                break;
            case WDSPRxProfile::WDSPRxAGCMode::AGCMedium:
                m_rxa->agc->setMode(3);
                m_rxa->agc->setAttack(2);
                m_rxa->agc->setHang(0);
                m_rxa->agc->setDecay(250);
                m_rxa->agc->setHangThreshold(settings.m_agcHangThreshold);
                break;
            case WDSPRxProfile::WDSPRxAGCMode::AGCFast:
                m_rxa->agc->setMode(4);
                m_rxa->agc->setAttack(2);
                m_rxa->agc->setHang(0);
                m_rxa->agc->setDecay(50);
                m_rxa->agc->setHangThreshold(settings.m_agcHangThreshold);
                break;
            }
        }
        else
        {
            m_rxa->agc->setMode(0);
            m_rxa->agc->setFixed(0.0);
        }
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }
}
