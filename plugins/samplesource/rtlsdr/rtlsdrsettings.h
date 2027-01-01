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
#include "rtlsdrgainmap.h"
#include "rtlsdrswagcprofile.h"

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
	quint64 m_centerFrequencyNormal; //!< saved non-DS frequency in Hz
	quint64 m_centerFrequencyDs;     //!< saved DS frequency in Hz (default 1000 kHz)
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
	typedef enum {
		AGC_CLOCK_1KHZ = 0,  //!< R1A[5:4] = 00: internal AGC loop update 1 kHz
		AGC_CLOCK_250HZ = 1, //!< R1A[5:4] = 11: internal AGC loop update 250 Hz
		AGC_CLOCK_60HZ = 2,  //!< R1A[5:4] = 10: internal AGC loop update 60 Hz (librtlsdr default)
		AGC_CLOCK_COUNT = 3
	} agcClock_t;
	int m_agcClock;      //!< R16[2] + R26[5:4] R820T internal LNA/MIX hardware AGC clock
	// R820T power detector / hardware AGC enable and detector controls (R1C..R1E write-only).
	bool m_pdet1Enable;     //!< R06[7] PWD_PDET1, 0 = power detector 1 on, 1 = off
	bool m_pdet3Enable;     //!< R06[6] PWD_PDET3, 1 = power detector 3 on, 0 = off (per R820T2 table)
	bool m_agcClockEnable;  //!< R0F[1] CLK_AGC_ENB, must stay true (0 = clock on; off breaks PLL lock)
	int m_pdet3Gain;        //!< R1C[7:4] PDET3_GAIN[3:0], 0 highest take-off, 15 lowest
	int m_pdet1Gain;        //!< R1D[5:3] PDET1_GAIN[2:0], 0 highest take-off, 7 lowest
	int m_pdet2Gain;        //!< R1D[2:0] PDET2_GAIN[2:0], 0 lowest take-off, 7 highest
	int m_pdetClock;        //!< R1E[5:0] PDET_CLK[5:0], 0 min, 63 max
	bool m_filterExt;       //!< R1E[6] FILTER_EXT, filter extension under weak signal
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
		SWAGC_PROFILE_ADSB = 5,         //!< Peak-sensor ADS-B profile (legacy name; formerly ADS-B clip guard)
		SWAGC_PROFILE_CUSTOM = 6,       //!< user-editable profile (m_swAgcCustom)
		SWAGC_PROFILE_COUNT = 7
	} swAgcProfile_t;
	int m_swAgcProfile;  //!< SAGC loop constants profile (swAgcProfile_t)
	QString m_swAgcCustom; //!< Legacy custom SAGC profile parameters; packed key=value string
	QString m_swAgcProfiles; //!< Per-profile edits: "index=params|index=params"; empty = factory defaults
	float m_swAgcGainDb; //!< last SAGC overall gain in dB; restored as the reopen/reload starting value (-1 = unset)
	int m_gainDistribution; //!< SAGC/manual ladder stage allocation plan (RtlSdrGainDist)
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
// The driver applies this table to the tuner LO frequency (RF + IF), not the RF frequency.
// Only the plugin's UI mirror and the legacy helper use RF frequency; use
// rtlSdrDefaultRfFilterBypassForTuning() when matching what the driver programs.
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

// Mirror of the IF offset chosen by librtlsdr r82xx_set_bandwidth() for an RF bandwidth
// request. Used only to predict the driver's band decision for the UI bypass switch.
static inline qint64 rtlSdrR82xxIntFreqHz(qint64 bw)
{
    if (bw > 7000000) {
        return 4570000;
    }
    if (bw > 6000000) {
        return 4570000;
    }
    if (bw > 1700000 + 350000 + 380000) {
        return 3570000;
    }

    static const qint64 lowPassBw[] = {
        1700000, 1600000, 1550000, 1450000, 1200000,
        900000, 700000, 550000, 450000, 350000
    };
    qint64 intFreq = 2300000;
    qint64 realBw = 0;

    if (bw > 1700000 + 350000) {
        bw -= 380000;
        intFreq += 380000;
        realBw += 380000;
    }
    if (bw > 1700000) {
        bw -= 350000;
        intFreq += 350000;
        realBw += 350000;
    }

    int i = 0;
    for (; i < (int) (sizeof(lowPassBw) / sizeof(lowPassBw[0])); ++i) {
        if (bw > lowPassBw[i]) {
            break;
        }
    }
    --i;
    if (i < 0) {
        i = 0;
    }
    realBw += lowPassBw[i];
    intFreq -= realBw / 2;
    return intFreq;
}

static inline bool rtlSdrDefaultRfFilterBypass(quint64 frequencyHz)
{
    return (rtlSdrDefaultRfMuxPloe(frequencyHz) & 0x40) != 0;
}

// Predict the bypass bit the driver chooses on a retune. blogV4 is true for RTL-SDR Blog
// V4/V4L dongles, which upconvert below 28.8 MHz and force tracking-filter bypass at HF.
static inline bool rtlSdrDefaultRfFilterBypassForTuning(quint64 frequencyHz, qint64 rfBandwidthHz, bool blogV4)
{
    if (blogV4 && (frequencyHz <= 28800000ULL)) {
        return true;
    }
    const quint64 tuningFreq = (blogV4 && (frequencyHz < 28800000ULL))
            ? (frequencyHz + 28800000ULL) : frequencyHz;
    const quint64 loFreq = tuningFreq + (quint64) rtlSdrR82xxIntFreqHz(rfBandwidthHz);
    return rtlSdrDefaultRfFilterBypass(loFreq);
}

// R26[5:4] `agc_clks1,s0` values. R16[2] (`agc_clk_s2`) is the third select bit and is
// written separately: librtlsdr leaves it 1, so 60 Hz is 110 and 250 Hz is 111; 1 kHz is
// 000 and needs R16[2] cleared as well as R26[5:4]=00.
static inline quint8 rtlSdrAgcClockBits(int agcClock)
{
    if (agcClock == RTLSDRSettings::AGC_CLOCK_1KHZ) return 0x00;
    if (agcClock == RTLSDRSettings::AGC_CLOCK_250HZ) return 0x30;
    return 0x20; // AGC_CLOCK_60HZ, the driver default
}





#endif /* _RTLSDR_RTLSDRSETTINGS_H_ */
