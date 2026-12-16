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

#ifndef INCLUDE_BFMDEMODSINK_H
#define INCLUDE_BFMDEMODSINK_H

#include <vector>
#include <memory>
#include <algorithm>
#include <cmath>

#include <QVector>
#include <QMutex>

#include "dsp/channelsamplesink.h"
#include "dsp/nco.h"
#include "dsp/interpolator.h"
#include "dsp/decimatorc.h"
#include "dsp/firfilter.h"
#include "dsp/fftfilt.h"
#include "dsp/phaselock.h"
#include "dsp/filterrc.h"
#include "dsp/phasediscri.h"
#include "audio/audiofifo.h"
#include "audio/audioblockwriter.h"

#include "bfmcnr.h"
#include "rdsparser.h"
#include "rdsdecoder.h"
#include "rdsdemod.h"
#include "bfmdemodsettings.h"

class ChannelAPI;
class BasebandSampleSink;

class BFMDemodSink : public ChannelSampleSink {
public:
    BFMDemodSink();
    ~BFMDemodSink();
    BFMDemodSink(const BFMDemodSink&) = delete;
    BFMDemodSink& operator=(const BFMDemodSink&) = delete;

    virtual void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end);

    void setSpectrumSink(BasebandSampleSink* spectrumSink) { m_spectrumSink = spectrumSink; }
    void setChannel(ChannelAPI *channel) { m_channel = channel; }

	double getMagSq() const { return m_magsq; }

	bool getPilotLock() const { return m_pilotPLL.locked(); }
	//! the carrier-to-noise ratio in 200 kHz (dB), negative while there is no estimate
	double getCNR() const { return m_cnr.valid() ? m_cnr.getCNRdB() : -1.0; }
	//! false when no CNR band fits inside the RF filter
	bool getCNRAvailable() const { return m_cnr.enabled(); }
	//! stereo blend below 3 kHz (0 mono .. 1 stereo)
	Real getStereoBlend() const { return m_settings.m_stereoBlend ? m_blendLo * m_stereoMix : m_stereoMix; }
	//! stereo blend above 3 kHz
	Real getHighBlend() const { return m_settings.m_stereoBlend ? m_blendHi * m_stereoMix : m_stereoMix; }
	//! soft mute attenuation (dB)
	Real getSoftMuteDB() const { return (m_settings.m_stereoBlend && m_settings.m_softMute) ? -20.0f * std::log10(std::max(m_muteGain, 1e-3f)) : 0.0f; }
	Real getPilotLevel() const { return m_pilotPLL.get_pilot_level(); }

	Real getDecoderQua() const { return m_rdsDecoder.m_qua; }
	bool getDecoderSynced() const { return m_rdsDecoder.synced(); }
	int getDecoderCorrectedBlocks() const { return m_rdsDecoder.getCorrectedBlocks(); }
	int getDecoderBadBlocks() const { return m_rdsDecoder.getBadBlocks(); }
	float getDecoderBER() const { return m_rdsDecoder.getBER(); }
	Real getDemodAcc() const { return m_rdsDemod.m_report.acc; }
	Real getDemodQua() const { return m_rdsDemod.m_report.qua; }
	Real getDemodFclk() const { return m_rdsDemod.m_report.fclk; }
    int getSquelchState() const { return m_squelchState; }
    bool getSquelchOpen() const { return m_squelchState > m_settings.m_rfBandwidth / 20; }

    void getMagSqLevels(double& avg, double& peak, int& nbSamples)
    {
        if (m_magsqCount > 0)
        {
            m_magsq = m_magsqSum / m_magsqCount;
            m_magSqLevelStore.m_magsq = m_magsq;
            m_magSqLevelStore.m_magsqPeak = m_magsqPeak;
        }

        avg = m_magSqLevelStore.m_magsq;
        peak = m_magSqLevelStore.m_magsqPeak;
        nbSamples = m_magsqCount == 0 ? 1 : m_magsqCount;

        m_magsqSum = 0.0f;
        m_magsqPeak = 0.0f;
        m_magsqCount = 0;
    }

    // The RDS parser is written by the decoder in the baseband thread (processRDS) and read from the GUI and
    // web API threads: both under m_rdsParserMutex, so a copy never sees a group half parsed
    void copyRDSParser(RDSParser& out) const
    {
        QMutexLocker locker(&m_rdsParserMutex);
        out = m_rdsParser;
    }

    bool takeRDSStationChanged()
    {
        QMutexLocker locker(&m_rdsParserMutex);
        const bool changed = m_rdsParser.m_stationChanged;
        m_rdsParser.m_stationChanged = false;
        return changed;
    }

    void clearRDSParser()
    {
        QMutexLocker locker(&m_rdsParserMutex);
        m_rdsParser.clearAllFields();
    }

    void applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force = false);
    void applySettings(const QStringList& keys, const BFMDemodSettings& settings, bool force = false);

    AudioFifo *getAudioFifo() { return &m_audioFifo; }
    void setAudioFifoLabel(const QString& label) { m_audioFifo.setLabel(label); }
    void applyAudioSampleRate(int sampleRate);
    int getAudioSampleRate() const { return m_audioSampleRate; }

    // SCA subcarrier receivers, each with its own audio FIFO and audio device
    AudioFifo *getSCAAudioFifo(int i) { return &m_scaFifo[i]; }
    void setSCAAudioFifoLabel(int i, const QString& label) { m_scaFifo[i].setLabel(label); }
    void applySCAAudioSampleRate(int i, int sampleRate);
    int getSCAAudioSampleRate(int i) const { return m_scaAudioRate[i]; }
    bool getSCADecoding(int i) const { return m_scaRx[i].ready(); }
    double getSCAInjection(int i) const { return m_scaRx[i].injectionPercent(); }
    double getSCAOffset(int i) const { return m_scaRx[i].offsetHz(); }
    double getSCADeviationRms(int i) const { return m_scaRx[i].deviationRmsHz(); }
    //! demodulator (and multiplex spectrum) sample rate
    int getDemodSampleRate() const { return m_channelSampleRate; }

private:
    struct MagSqLevelsStore
    {
        MagSqLevelsStore() :
            m_magsq(1e-12),
            m_magsqPeak(1e-12)
        {}
        double m_magsq;
        double m_magsqPeak;
    };

	enum RateState {
		RSInitialFill,
		RSRunning
	};

    ChannelAPI *m_channel;
    int m_channelSampleRate; //!< demodulator rate (after m_decimator)
    int m_inputSampleRate;   //!< channelizer output rate
    DecimatorC m_decimator;
    int m_channelFrequencyOffset;
	BFMDemodSettings m_settings;

    int m_audioSampleRate;
    AudioFifo m_audioFifo;
    AudioBlockWriter m_audioWriter;
    FMSubcarrierRx m_scaRx[BFMDemodSettings::m_nbSCA];
    AudioFifo m_scaFifo[BFMDemodSettings::m_nbSCA];
    std::vector<std::unique_ptr<AudioBlockWriter>> m_scaWriter;
    int m_scaAudioRate[BFMDemodSettings::m_nbSCA];
    bool m_scaOn = false; //!< At least one SCA receiver is running
    void applySCA(int i); //!< Starts or restarts SCA receiver i from its settings and the sample rates, or stops it
	SampleVector m_sampleBuffer;

	NCO m_nco;
	Interpolator m_interpolator; //!< Interpolator between fixed demod bandwidth and audio bandwidth (rational)
	Real m_interpolatorDistance;
	Real m_interpolatorDistanceRemain;


	Interpolator m_interpolatorRDS; //!< Twin Interpolator for stereo subcarrier
	Real m_interpolatorRDSDistance;
	Real m_interpolatorRDSDistanceRemain;

	Lowpass<Real> m_lowpass;
	fftfilt* m_rfFilter;
	// The SCA receivers need the whole FM signal, which is wider than the RF filter of the programme
	fftfilt* m_scaRfFilter;
	PhaseDiscriminators m_scaDiscri;
	void createSCARFFilter();
	void processSCA(const Complex& c);
	static const int filtFftLen = 1024;

	Real m_squelchLevel;
	int m_squelchState;

	Real m_m1Arg; //!> x^-1 real sample

    double m_magsq;
    double m_magsqSum;
    double m_magsqPeak;
    int    m_magsqCount;
    MagSqLevelsStore m_magSqLevelStore;

	RDSPhaseLock m_pilotPLL;
	Real m_pilotPLLSamples[4]{};

	RDSDemod m_rdsDemod;
	RDSDecoder m_rdsDecoder;
	RDSParser m_rdsParser;
	mutable QMutex m_rdsParserMutex; //!< Guards m_rdsParser: written in the baseband thread, copied from others

	LowPassFilterRC m_deemphasisFilterX;
	LowPassFilterRC m_deemphasisFilterY;

	Real m_fmExcursion;
	Real m_diffGain;  //!< stereo difference gain
	Real m_stereoMix; //!< pilot lock fade (0 mono .. 1 stereo)

	// stereo blend and soft mute
	static const int m_hiBlendTaps = 255;
	bool m_blendStarted; //!< the controls follow the CNR (since the pilot lock)
	Real m_blendCNR;
	Real m_hiBlendCNR;
	Real m_blendLo;      //!< difference below 3 kHz (0 .. 1)
	Real m_blendHi;      //!< difference above 3 kHz (0 .. 1)
	Real m_muteCNR;
	Real m_muteTarget;
	Real m_muteGain;
	Lowpass<Real> m_hiBlendFilter;
	std::vector<Real> m_blendDelaySum;
	std::vector<Real> m_blendDelayDiff;
	unsigned int m_blendDelayPtr;
	int m_controlPeriod; //!< audio samples per control update
	int m_controlCount;

	void initBlend();
	void processRDS(const Complex& sample);
	double m_rds57Phase; //!< fixed 57 kHz without pilot lock
	double m_rds57Step;
	void updateBlendControls();
	void processBlend(Real& sum, Real& diff);
	Real softMuteGain();
	static const int default_excursion;
	static const Real m_audioGain;

	//! volume, saturation, rounding
	qint16 audioSample(Real x) const
	{
		return (qint16) std::lrint(std::clamp(x * m_audioGain * m_settings.m_volume, -32767.0f, 32767.0f));
	}

	PhaseDiscriminators m_phaseDiscri;
	BFMCNR m_cnr;

    BasebandSampleSink *m_spectrumSink;

    QVector<qint16> m_demodBuffer;
    int m_demodBufferFill;
};

#endif // INCLUDE_BFMDEMODSINK_H
