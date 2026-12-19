///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015, 2017-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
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

#ifndef _RTLSDR_RTLSDRSETTINGS_H_
#define _RTLSDR_RTLSDRSETTINGS_H_

#include <QString>
#include <QList>

struct RTLSDRSettings {
	typedef enum {
		FC_POS_INFRA = 0,
		FC_POS_SUPRA,
		FC_POS_CENTER
	} fcPos_t;

	// Which controls the GUI shows: Normal is the stock SDRangel RTL-SDR panel; Wide adds the
	// plugin's extra controls (level readout, Software AGC, tuner register fields).
	typedef enum {
		SHOW_NORMAL = 0,
		SHOW_WIDE = 1
	} showControls_t;

	int m_devSampleRate;
	bool m_lowSampleRate;
	quint64 m_centerFrequency;
	qint32 m_gain;
	qint32 m_loPpmCorrection;
	quint32 m_log2Decim;
	fcPos_t m_fcPos;
	bool m_dcBlock;
	bool m_iqImbalance;
	bool m_agc;
	bool m_tunerAgc; //!< R820T tuner AGC (LNA and mixer) instead of manual tuner gain
	// R82xx register fields, one control each. Nothing else writes these: the tuner gain
	// path is not used from here, so a field changes only when its own control moves.
	int m_lnaGain;       //!< R05[3:0] LNA_GAIN
	bool m_lnaGainMode;  //!< R05[4]   LNA_GAIN_MODE, 1 = manual
	int m_mixGain;       //!< R07[3:0] MIX_GAIN
	bool m_mixGainMode;  //!< R07[4]   MIXGAIN_MODE, 1 = AGC
	int m_vgaCode;       //!< R0C[3:0] VGA_CODE
	bool m_vgaMode;      //!< R0C[4]   VGA_MODE, 1 = driven from the VAGC pin
	int m_lnaVthHigh;    //!< R0D[7:4] LNA agc detector threshold, high
	int m_lnaVthLow;     //!< R0D[3:0] LNA agc detector threshold, low
	int m_mixVthHigh;    //!< R0E[7:4] mixer agc detector threshold, high
	int m_mixVthLow;     //!< R0E[3:0] mixer agc detector threshold, low
	bool m_rfFiltPwr;    //!< R25[7] PWD_RFFILT, RF tracking filter power (write-only)
	bool m_rfFiltBypass; //!< force R26[7:6] RFMUX bypass (write-only); set to the driver band default on tune
	bool m_swAgc;        //!< software AGC: plugin loop drives the RTL2832U IF_AGC pin (IF_AGC_MAN)
	int m_swAgcTargetDb; //!< Software AGC RMS target dBFS, whole-dB value for WebAPI compatibility
	int m_swAgcTargetTenths; //!< Software AGC RMS target in tenths of dBFS (default -100 = -10.0)
	typedef enum {
		SWAGC_PROFILE_FM_BROADCAST = 0, //!< constant-envelope FM broadcast
		SWAGC_PROFILE_NFM = 1,          //!< narrowband FM voice
		SWAGC_PROFILE_AM_BROADCAST = 2, //!< AM broadcast (slow average to avoid modulation pumping)
		SWAGC_PROFILE_SSB = 3,          //!< SSB voice (fast attack, slow release)
		SWAGC_PROFILE_DAGC = 4,         //!< matches measured DAGC response (~45 ms attack, ~75 ms release)
		SWAGC_PROFILE_ADSB = 5,         //!< ADS-B clip guard: max gain, back off only on clipping/near-full-scale peaks
		SWAGC_PROFILE_COUNT = 6
	} swAgcProfile_t;
	int m_swAgcProfile;  //!< SAGC loop constants profile (swAgcProfile_t)
	// AGC algorithm selector. Each algorithm we have tested stays available, so a mode that
	// works for one signal (FM, ADS-B, weak or strong) never removes another.
	typedef enum {
		AGC_MODE_OFF = 0,              //!< manual gain
		AGC_MODE_SOFTWARE = 1,         //!< SAGC: VGA pin loop, adjustable RMS target (default -10 dBFS)
		AGC_MODE_SOFTWARE_CENTER = 2,  //!< Software AGC plus front-end centring at 50% VGA code
		AGC_MODE_AUTO_SWEEP = 3,       //!< Auto gain sweep: highest peak below clipping
		AGC_MODE_ADSB_SLOW = 4,        //!< ADS-B slow VGA loop from 500 ms window levels
		AGC_MODE_SOFTWARE_PIN = 5      //!< Software AGC drives VGA pin only; LNA+MIX hardware AGCs on
	} agcMode_t;
	int m_agcMode;       //!< AGC algorithm selector (agcMode_t)
	int m_showControls;  //!< GUI view: 0 Normal (stock, default), 1 Wide (showControls_t)
	int m_firProfile;    //!< RTL2832U IF FIR taps: 0 default DAB/FM, 1 wide flat (2.4 MS/s), 2 custom
	QString m_firTaps;   //!< Custom 16 half-taps, CSV outer to inner (used when m_firProfile == 2)
	bool m_noModMode;
    bool m_transverterMode;
    bool m_iqOrder;
	qint64 m_transverterDeltaFrequency;
	quint32 m_rfBandwidth; //!< RF filter bandwidth in Hz
	bool m_offsetTuning;
    bool m_biasTee;
	float m_replayOffset; //!< Replay offset in seconds
	float m_replayLength; //!< Replay buffer size in seconds
	float m_replayStep;   //!< Replay forward/back step size in seconds
	bool m_replayLoop;    //!< Replay buffer repeatedly without recording new data
    bool m_useReverseAPI;
    QString m_reverseAPIAddress;
    uint16_t m_reverseAPIPort;
    uint16_t m_reverseAPIDeviceIndex;
	QString m_title;
    QString m_rtlAgc;     //!< RTL2832U AGC fields: packed key=value;... string

	RTLSDRSettings();
	void resetToDefaults();

	// Correct values the driver cannot use, and return the keys that were changed, so callers can
	// pass on exactly what was corrected.
	QList<QString> normalise();
	QByteArray serialize() const;
	bool deserialize(const QByteArray& data);
    void applySettings(const QStringList& settingsKeys, const RTLSDRSettings& settings);
    QString getDebugString(const QStringList& settingsKeys, bool force=false) const;
};

// Original R820T RF-mux/polymux values from librtlsdr tuner_r82xx.c freq_ranges[]:
//   < 310 MHz   tracking filter in circuit: RFMUX=00, polymux=02 -> 0x02
//   310..587    bypass:                     RFMUX=01, polymux=01 -> 0x41
//   >= 588 MHz  bypass:                     RFMUX=01, polymux=00 -> 0x40
// The driver re-applies this table on every frequency change; the plugin follows it and
// mirrors the resulting bypass state in the RF filter bypass switch (still user-overridable).
static inline quint8 rtlSdrDefaultRfMuxPloe(quint64 frequencyHz)
{
    const quint64 mhz = frequencyHz / 1000000ULL;
    if (mhz < 310) {
        return 0x02;
    }
    if (mhz < 588) {
        return 0x41;
    }
    return 0x40;
}

static inline bool rtlSdrDefaultRfFilterBypass(quint64 frequencyHz)
{
    return (rtlSdrDefaultRfMuxPloe(frequencyHz) & 0x40) != 0;
}





#endif /* _RTLSDR_RTLSDRSETTINGS_H_ */
