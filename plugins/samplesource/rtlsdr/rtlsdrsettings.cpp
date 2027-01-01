///////////////////////////////////////////////////////////////////////////////////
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

#include <QtGlobal>
#include "util/simpleserializer.h"
#include "rtlsdrfields.h"
#include "rtlsdrfir.h"
#include "rtlsdrsettings.h"
#include "rtlsdrvgain.h"

RTLSDRSettings::RTLSDRSettings()
{
	resetToDefaults();
}

// Correct values the driver cannot use. Returned keys are the ones that changed, so a caller can
// pass on exactly those and leave everything else - including edits made in the meantime - alone.
//
// Gain is deliberately not touched: some tuners (FC0013) report their attenuation settings as
// negative gain values, and clamping those to zero would remove settings the hardware supports.
QList<QString> RTLSDRSettings::normalise()
{
	QList<QString> changed;

	// librtlsdr rejects the whole interval (300000 ... 900000], so a rate inside it would be
	// stored and used for the DSP rate while the device kept whatever it was already set to.
	const bool inGap = (m_devSampleRate > 300000) && (m_devSampleRate <= 900000);

	if ((m_devSampleRate < 225001) || (m_devSampleRate > 3200000) || inGap)
	{
		qWarning("RTLSDRSettings: sample rate %d not usable by the driver, using 2400000", m_devSampleRate);
		m_devSampleRate = 2400000;
		changed.append("devSampleRate");

		// 2400000 is a high-range rate. Leaving the GUI in low-range mode would make its
		// dial clamp the display to 300000, and the next edit there would send that.
		if (m_lowSampleRate)
		{
			m_lowSampleRate = false;
			changed.append("lowSampleRate");
		}
	}

	if (m_log2Decim > 6)
	{
		qWarning("RTLSDRSettings: decimation %u out of range, using 6", m_log2Decim);
		m_log2Decim = 6;
		changed.append("log2Decim");
	}

	if ((int) m_fcPos > (int) FC_POS_CENTER)
	{
		qWarning("RTLSDRSettings: frequency position %d out of range, using centre", (int) m_fcPos);
		m_fcPos = FC_POS_CENTER;
		changed.append("fcPos");
	}

	// Register field widths are hard limits on the chip. Masking oversized values in the thread
	// would silently turn a corrupt API/UI value into a different setting, so clamp them here
	// and report the keys that changed.
	{
		const int oldLna = m_lnaGain;
		const int oldMix = m_mixGain;
		const int oldVga = m_vgaCode;
		m_lnaGain = qBound(0, m_lnaGain, 15);
		m_mixGain = qBound(0, m_mixGain, 15);
		m_vgaCode = qBound(0, m_vgaCode, 15);
		if (m_lnaGain != oldLna) changed.append("lnaGain");
		if (m_mixGain != oldMix) changed.append("mixGain");
		if (m_vgaCode != oldVga) changed.append("vgaCode");
	}

	// RTL2832U AGC fields are packed into a single string. Clamp every field to the range in
	// kRtl2832AgcFields. The two halves of IF_AGC_MAN_VAL form one signed 14-bit word: keep the
	// combined word inside the signed 14-bit encoding range (-8192..8191). The full range is
	// supported by the measured R820T VGA response (rtlsdrvgain.h); there is no 0.6..2.5 V clamp.
	// Order matters: the value bytes are written before the manual-enable bit by the thread.
	{
		const QMap<QString, int> parsed = parseFieldString(m_rtlAgc);
		QMap<QString, int> fixed = parsed;
		bool stringChanged = false;

		for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
			const Rtl2832AgcField &sp = kRtl2832AgcFields[f];
			const QString key = QString::fromLatin1(sp.key);
			if (!fixed.contains(key)) continue;
			const int v = qBound(sp.minVal, fixed.value(key), sp.maxVal);
			if (v != fixed.value(key)) {
				fixed.insert(key, v);
				stringChanged = true;
			}
		}

		// Manual RTL2832U IF NCO bytes (page 1 registers 0x19[5:0], 0x1A, 0x1B).
		// These are an explicit one-shot register control for experiments, not an automatic
		// frequency correction.
		{
			const struct { const char *key; int minVal; int maxVal; } ncoFields[] = {
				{ "p1_19", 0, 63 },
				{ "p1_1a", 0, 255 },
				{ "p1_1b", 0, 255 },
			};
			for (const auto &nf : ncoFields) {
				const QString key = QString::fromLatin1(nf.key);
				if (!fixed.contains(key)) continue;
				const int v = qBound(nf.minVal, fixed.value(key), nf.maxVal);
				if (v != fixed.value(key)) {
					fixed.insert(key, v);
					stringChanged = true;
				}
			}
		}

		const QString hiKey = QStringLiteral("if_agc_man_hi");
		const QString loKey = QStringLiteral("if_agc_man_lo");
		if (fixed.contains(hiKey) && fixed.contains(loKey)) {
			int raw = ((fixed.value(hiKey) & 0x3f) << 8) | (fixed.value(loKey) & 0xff);
			if (raw & 0x2000) raw -= 0x4000;
			const int safe = r82xxClampIfAgcRaw(raw);
			if (safe != raw) {
				const int enc = safe & 0x3fff;
				fixed.insert(hiKey, (enc >> 8) & 0x3f);
				fixed.insert(loKey, enc & 0xff);
				stringChanged = true;
			}
		}

		if (stringChanged) {
			QStringList parts;
			for (QMap<QString, int>::const_iterator it = fixed.constBegin(); it != fixed.constEnd(); ++it) {
				parts << QStringLiteral("%1=%2").arg(it.key()).arg(it.value());
			}
			m_rtlAgc = parts.join(QLatin1Char(';'));
			changed.append("rtlAgc");
		}
	}

	// AGC detector thresholds are 4-bit nibbles and hysteresis needs high > low. Values outside
	// 0..15 (or a reversed pair) made the chip's own AGC loop hunt continuously.
	{
		int oldHi = m_lnaVthHigh, oldLo = m_lnaVthLow;
		m_lnaVthHigh = qBound(0, m_lnaVthHigh, 15);
		m_lnaVthLow = qBound(0, m_lnaVthLow, 15);
		if (m_lnaVthHigh <= m_lnaVthLow) {
			m_lnaVthHigh = qMin(15, m_lnaVthLow + 1);
			if (m_lnaVthHigh <= m_lnaVthLow) m_lnaVthLow = m_lnaVthHigh - 1;
		}
		if (m_lnaVthHigh != oldHi) changed.append("lnaVthHigh");
		if (m_lnaVthLow != oldLo) changed.append("lnaVthLow");
	}
	{
		int oldHi = m_mixVthHigh, oldLo = m_mixVthLow;
		m_mixVthHigh = qBound(0, m_mixVthHigh, 15);
		m_mixVthLow = qBound(0, m_mixVthLow, 15);
		if (m_mixVthHigh <= m_mixVthLow) {
			m_mixVthHigh = qMin(15, m_mixVthLow + 1);
			if (m_mixVthHigh <= m_mixVthLow) m_mixVthLow = m_mixVthHigh - 1;
		}
		if (m_mixVthHigh != oldHi) changed.append("mixVthHigh");
		if (m_mixVthLow != oldLo) changed.append("mixVthLow");
	}

	if ((m_showControls < SHOW_NORMAL) || (m_showControls > SHOW_WIDE))
	{
		// Old three-view values (Std = 1, All = 2) both become Wide.
		m_showControls = (m_showControls > SHOW_WIDE) ? SHOW_WIDE : SHOW_NORMAL;
		changed.append("showControls");
	}

	if (m_agcClock < AGC_CLOCK_1KHZ || m_agcClock >= AGC_CLOCK_COUNT)
	{
		m_agcClock = AGC_CLOCK_60HZ;
		changed.append("agcClock");
	}
	// R820T/R828D: R15 (0x0F) bit1 CLK_AGC_ENB = 1 stops the internal clock and makes
	// PLL lock fail intermittently after a retune. Keep the clock running.
	if (!m_agcClockEnable)
	{
		qWarning("RTLSDRSettings: AGC clock cannot be disabled on R820T/R828D; keeping it on");
		m_agcClockEnable = true;
		changed.append("agcClockEnable");
	}
	{
		const int old3 = m_pdet3Gain, old1 = m_pdet1Gain, old2 = m_pdet2Gain, oldClk = m_pdetClock;
		const bool oldFilt = m_filterExt;
		m_pdet3Gain = qBound(0, m_pdet3Gain, 15);
		m_pdet1Gain = qBound(0, m_pdet1Gain, 7);
		m_pdet2Gain = qBound(0, m_pdet2Gain, 7);
		m_pdetClock = qBound(0, m_pdetClock, 63);
		if (m_pdet3Gain != old3) changed.append("pdet3Gain");
		if (m_pdet1Gain != old1) changed.append("pdet1Gain");
		if (m_pdet2Gain != old2) changed.append("pdet2Gain");
		if (m_pdetClock != oldClk) changed.append("pdetClock");
		if (m_filterExt != oldFilt) changed.append("filterExtEnable");
	}
	if (m_gainDistribution < RTL_SDR_GAIN_DIST_AUTO || m_gainDistribution >= RTL_SDR_GAIN_DIST_COUNT)
	{
		m_gainDistribution = RTL_SDR_GAIN_DIST_AUTO;
		changed.append("gainDistribution");
	}
	{
		const QString canonical = RtlSdrSwAgcCustomProfile::parse(m_swAgcCustom).toString();
		if (canonical != m_swAgcCustom) {
			m_swAgcCustom = canonical;
			changed.append("swAgcCustom");
		}
	}
	if (m_firProfile < 0 || m_firProfile > 2)
	{
		m_firProfile = qBound(0, m_firProfile, 2);
		changed.append("firProfile");
	}
	if (m_firProfile == 2 && m_firTaps.trimmed().isEmpty())
	{
		int taps[RtlSdrFir::kTapCount];
		for (int i = 0; i < RtlSdrFir::kTapCount; i++) taps[i] = RtlSdrFir::kDefaultTaps[i];
		m_firTaps = RtlSdrFir::formatTaps(taps);
		changed.append("firTaps");
	}
	else if (!m_firTaps.trimmed().isEmpty())
	{
		int taps[RtlSdrFir::kTapCount];
		if (RtlSdrFir::parseTapsClamped(m_firTaps, taps))
		{
			const QString canonical = RtlSdrFir::formatTaps(taps);
			if (canonical != m_firTaps) {
				m_firTaps = canonical;
				changed.append("firTaps");
			}
		}
		else if (m_firProfile == 2)
		{
			for (int i = 0; i < RtlSdrFir::kTapCount; i++) taps[i] = RtlSdrFir::kDefaultTaps[i];
			m_firTaps = RtlSdrFir::formatTaps(taps);
			changed.append("firTaps");
		}
		else
		{
			m_firTaps.clear();
			changed.append("firTaps");
		}
	}

	return changed;
}

void RTLSDRSettings::resetToDefaults()
{
	m_devSampleRate = 1024*1000;
	m_lowSampleRate = false;
	m_centerFrequency = 435000*1000;
	m_centerFrequencyNormal = 435000*1000;
	m_centerFrequencyDs = 1000*1000; // AM broadcast default for direct sampling
	m_gain = 0;
	m_loPpmCorrection = 0;
	m_log2Decim = 4;
	m_fcPos = FC_POS_CENTER;
	m_dcBlock = false;
	m_iqImbalance = false;
	// Defaults chosen by measurement: the three tuner stages are manual at a low index, the
	// RTL2832U +18 dB digital gain is on, and nothing clips. The LNA/mixer AGC modes and the
	// software AGC remain available and read back the gain indices the loops choose live.
	m_agc = true;
	m_tunerAgc = false;
	m_lnaGain = 0;
	m_lnaGainMode = true;   // 1 = manual LNA, which is what the tuner is initialised to
	m_mixGain = 0;
	m_mixGainMode = false;  // 0 = manual mixer
	m_vgaCode = 8;          // set by the driver's manual gain path (16.3 dB)
	m_vgaMode = false;      // 0 = VGA_CODE drives the IF gain
	m_lnaVthHigh = 5;       // 0x53 after librtlsdr r82xx_sysfreq_sel sets lna_vth_l; its init array starts at 0x63
	m_lnaVthLow = 3;
	m_mixVthHigh = 7;       // R0E as the driver leaves it: 0x75
	m_mixVthLow = 5;
	m_agcClock = AGC_CLOCK_60HZ; // R16[2]=1 + R26[5:4]=10 as the driver leaves it (60 Hz)
	m_pdet1Enable = true;   // R06[7]=0: PDET1 is on after librtlsdr init (R06=0x30/0x32)
	m_pdet3Enable = false;  // R06[6]=0: PDET3 is off (use_predetect=0 in librtlsdr)
	m_agcClockEnable = true; // R0F[1]=0: internal AGC clock is on after librtlsdr init (R0F=0x68)
	m_pdet3Gain = 2;        // R1C[7:4] after librtlsdr r82xx_sysfreq_sel (mixer_top=0x24)
	m_pdet1Gain = 3;        // R1D[5:3] after librtlsdr r82xx_sysfreq_sel (LNA TOP=3)
	m_pdet2Gain = 5;        // R1D[2:0] after librtlsdr r82xx_sysfreq_sel (initial lna_top=0xe5 low bits)
	m_pdetClock = 46;       // R1E[5:0] after librtlsdr r82xx_sysfreq_sel (ext_enable=0x60, discharge=14)
	m_filterExt = true;     // R1E[6] after librtlsdr r82xx_sysfreq_sel (ext_enable=0x60)
	m_rfFiltPwr = true;   // R25 as the driver leaves it: bit 7 set, signal path on
	m_rfFiltBypass = false;  // set from the driver band table on tune: bypass >= 310 MHz, filter in circuit below
	m_swAgc = false;
	m_swAgcTargetDb = -10;
	m_swAgcTargetTenths = -100;
	m_swAgcProfile = SWAGC_PROFILE_FM_BROADCAST;
	m_swAgcCustom = RtlSdrSwAgcCustomProfile::defaults().toString();
	m_swAgcProfiles.clear();
	m_swAgcGainDb = -1.0f;
	m_gainDistribution = RTL_SDR_GAIN_DIST_AUTO;
	m_agcMode = AGC_MODE_OFF;
	m_showControls = SHOW_NORMAL;
	m_firProfile = 0;
	m_firTaps = QString();
	m_noModMode = false;
    m_transverterMode = false;
    m_iqOrder = true;
	m_transverterDeltaFrequency = 0;
	m_rfBandwidth = 2500 * 1000; // Hz
	m_offsetTuning = false;
    m_biasTee = false;
    m_replayOffset = 0.0f;
    m_replayLength = 20.0f;
    m_replayStep = 5.0f;
    m_replayLoop = false;
    m_useReverseAPI = false;
    m_reverseAPIAddress = "127.0.0.1";
    m_reverseAPIPort = 8888;
    m_reverseAPIDeviceIndex = 0;
    m_title = "RTL-SDR";
    m_rtlAgc = "";
}

// Builds between 7a912a98c and the fix wrote m_swAgcProfiles with id 67 (which had also been
// used by the removed raw register override string). SimpleDeserializer rejects duplicate ids,
// so those blobs fell back to defaults on load. Remap the first duplicate to the new id (69)
// before parsing.
static QByteArray repairLegacySwAgcProfileId(const QByteArray& data)
{
    int count67 = 0;
    int ofs = 0;

    while (ofs < data.size())
    {
        quint8 tag = static_cast<quint8>(data[ofs++]);
        int idLen = ((tag >> 2) & 3) + 1;
        int lenLen = (tag & 3) + 1;
        if (ofs + idLen + lenLen > data.size()) {
            break;
        }
        quint32 id = 0;
        for (int i = 0; i < idLen; ++i) {
            id = (id << 8) | static_cast<quint8>(data[ofs++]);
        }
        quint32 len = 0;
        for (int i = 0; i < lenLen; ++i) {
            len = (len << 8) | static_cast<quint8>(data[ofs++]);
        }
        if (id == 67) {
            ++count67;
        }
        if (ofs + static_cast<int>(len) > data.size()) {
            break;
        }
        ofs += static_cast<int>(len);
    }

    if (count67 < 2) {
        return data;
    }

    QByteArray out(data);
    ofs = 0;
    bool first = true;

    while (ofs < out.size())
    {
        quint8 tag = static_cast<quint8>(out[ofs++]);
        int idLen = ((tag >> 2) & 3) + 1;
        int lenLen = (tag & 3) + 1;
        if (ofs + idLen + lenLen > out.size()) {
            break;
        }
        int idOfs = ofs;
        quint32 id = 0;
        for (int i = 0; i < idLen; ++i) {
            id = (id << 8) | static_cast<quint8>(out[ofs++]);
        }
        quint32 len = 0;
        for (int i = 0; i < lenLen; ++i) {
            len = (len << 8) | static_cast<quint8>(out[ofs++]);
        }
        if ((id == 67) && first) {
            out[idOfs + idLen - 1] = 69;
            first = false;
        }
        if (ofs + static_cast<int>(len) > out.size()) {
            break;
        }
        ofs += static_cast<int>(len);
    }

    return out;
}

QByteArray RTLSDRSettings::serialize() const
{
	SimpleSerializer s(1);

	s.writeS32(2, m_gain);
	s.writeS32(3, m_loPpmCorrection);
	s.writeU32(4, m_log2Decim);
	s.writeBool(5, m_dcBlock);
	s.writeBool(6, m_iqImbalance);
	s.writeS32(7, (int) m_fcPos);
    s.writeS32(8, m_devSampleRate);
    s.writeBool(9, m_lowSampleRate);
    s.writeBool(10, m_agc);
    s.writeBool(27, m_tunerAgc);
    s.writeS32(34, m_lnaGain);
    s.writeBool(35, m_lnaGainMode);
    s.writeS32(36, m_mixGain);
    s.writeBool(37, m_mixGainMode);
    s.writeS32(38, m_vgaCode);
    s.writeBool(39, m_vgaMode);
    s.writeS32(40, m_lnaVthHigh);
    s.writeS32(41, m_lnaVthLow);
    s.writeS32(42, m_mixVthHigh);
    s.writeS32(43, m_mixVthLow);
    s.writeBool(44, m_rfFiltPwr);
    s.writeBool(45, m_rfFiltBypass);
    s.writeBool(47, m_swAgc);
    s.writeS32(51, m_swAgcTargetDb);
    s.writeS32(52, m_swAgcProfile);
    s.writeS32(53, m_swAgcTargetTenths);
    s.writeS32(50, m_agcMode);
    s.writeS32(48, m_showControls);
    s.writeS32(49, m_firProfile);
    s.writeString(54, m_firTaps);
    s.writeS32(55, m_agcClock);
    s.writeBool(59, m_pdet1Enable);
    s.writeBool(60, m_pdet3Enable);
    s.writeBool(61, m_agcClockEnable);
    s.writeS32(62, m_pdet3Gain);
    s.writeS32(63, m_pdet1Gain);
    s.writeS32(64, m_pdet2Gain);
    s.writeS32(65, m_pdetClock);
    s.writeBool(66, m_filterExt);
    s.writeS32(56, m_gainDistribution);
    s.writeFloat(57, m_swAgcGainDb);
    s.writeString(58, m_swAgcCustom);
    s.writeString(69, m_swAgcProfiles);
    s.writeBool(11, m_noModMode);
    s.writeBool(12, m_transverterMode);
    s.writeS64(13, m_transverterDeltaFrequency);
    s.writeU32(14, m_rfBandwidth);
    s.writeBool(15, m_offsetTuning);
    s.writeBool(16, m_useReverseAPI);
    s.writeString(17, m_reverseAPIAddress);
    s.writeU32(18, m_reverseAPIPort);
    s.writeU32(19, m_reverseAPIDeviceIndex);
    s.writeBool(20, m_iqOrder);
    s.writeBool(21, m_biasTee);
    s.writeFloat(22, m_replayOffset);
    s.writeFloat(23, m_replayLength);
    s.writeFloat(24, m_replayStep);
    s.writeBool(25, m_replayLoop);
    s.writeString(26, m_title);
    s.writeString(46, m_rtlAgc);

	return s.final();
}

bool RTLSDRSettings::deserialize(const QByteArray& data)
{
	SimpleDeserializer d(repairLegacySwAgcProfileId(data));

	if (!d.isValid())
	{
		resetToDefaults();
		return false;
	}

	if (d.getVersion() == 1)
	{
		int intval;
		uint32_t utmp;

		d.readS32(2, &m_gain, 0);
		d.readS32(3, &m_loPpmCorrection, 0);
		d.readU32(4, &m_log2Decim, 4);
		d.readBool(5, &m_dcBlock, false);
		d.readBool(6, &m_iqImbalance, false);
		d.readS32(7, &intval, 0);
		m_fcPos = (fcPos_t) intval;
        d.readS32(8, &m_devSampleRate, 1024*1000);
        d.readBool(9, &m_lowSampleRate, false);
        d.readBool(10, &m_agc, false);
        d.readBool(27, &m_tunerAgc, false);
        d.readS32(34, &m_lnaGain, 0);
        d.readBool(35, &m_lnaGainMode, true);
        d.readS32(36, &m_mixGain, 0);
        d.readBool(37, &m_mixGainMode, false);
        d.readS32(38, &m_vgaCode, 8);
        d.readBool(39, &m_vgaMode, false);
        d.readS32(40, &m_lnaVthHigh, 5);
        d.readS32(41, &m_lnaVthLow, 3);
        d.readS32(42, &m_mixVthHigh, 7);
        d.readS32(43, &m_mixVthLow, 5);
        d.readBool(44, &m_rfFiltPwr, true);
        d.readBool(45, &m_rfFiltBypass, false);
        d.readBool(47, &m_swAgc, false);
        d.readS32(51, &m_swAgcTargetDb, -10);
        if (m_swAgcTargetDb < -60) m_swAgcTargetDb = -60;
        if (m_swAgcTargetDb > 0) m_swAgcTargetDb = 0;
        d.readS32(53, &m_swAgcTargetTenths, -9999);
        if (m_swAgcTargetTenths < -600 || m_swAgcTargetTenths > 0) {
            m_swAgcTargetTenths = m_swAgcTargetDb * 10; // older config: integer dB only
        }
        m_swAgcTargetDb = (m_swAgcTargetTenths >= 0) ? 0 : (m_swAgcTargetTenths - 5) / 10;
        d.readS32(52, &m_swAgcProfile, SWAGC_PROFILE_FM_BROADCAST);
        if (m_swAgcProfile < 0 || m_swAgcProfile > 255) {
            m_swAgcProfile = SWAGC_PROFILE_FM_BROADCAST;
        }
        d.readS32(50, &m_agcMode, -1);
        if (m_agcMode < AGC_MODE_OFF || m_agcMode > AGC_MODE_SOFTWARE_PIN) {
            // Older configs only stored the Software AGC checkbox.
            m_agcMode = m_swAgc ? AGC_MODE_SOFTWARE : AGC_MODE_OFF;
        }
        m_swAgc = (m_agcMode == AGC_MODE_SOFTWARE || m_agcMode == AGC_MODE_SOFTWARE_CENTER
                || m_agcMode == AGC_MODE_SOFTWARE_PIN);
        d.readS32(48, &m_showControls, SHOW_NORMAL);
        if (m_showControls > SHOW_WIDE) m_showControls = SHOW_WIDE;
        if (m_showControls < SHOW_NORMAL) m_showControls = SHOW_NORMAL;
        d.readS32(49, &m_firProfile, 0);
        if (m_firProfile < 0) m_firProfile = 0;
        if (m_firProfile > 2) m_firProfile = 2;
        d.readString(54, &m_firTaps, "");
        d.readS32(55, &m_agcClock, AGC_CLOCK_60HZ);
        if (m_agcClock < AGC_CLOCK_1KHZ || m_agcClock >= AGC_CLOCK_COUNT) {
            m_agcClock = AGC_CLOCK_60HZ;
        }
        d.readBool(59, &m_pdet1Enable, true);
        d.readBool(60, &m_pdet3Enable, false);
        d.readBool(61, &m_agcClockEnable, true);
        d.readS32(62, &m_pdet3Gain, 2);
        d.readS32(63, &m_pdet1Gain, 3);
        d.readS32(64, &m_pdet2Gain, 5);
        d.readS32(65, &m_pdetClock, 46);
        d.readBool(66, &m_filterExt, true);
        m_pdet3Gain = qBound(0, m_pdet3Gain, 15);
        m_pdet1Gain = qBound(0, m_pdet1Gain, 7);
        m_pdet2Gain = qBound(0, m_pdet2Gain, 7);
        m_pdetClock = qBound(0, m_pdetClock, 63);
        d.readS32(56, &m_gainDistribution, RTL_SDR_GAIN_DIST_AUTO);
        if (m_gainDistribution < RTL_SDR_GAIN_DIST_AUTO || m_gainDistribution >= RTL_SDR_GAIN_DIST_COUNT) {
            m_gainDistribution = RTL_SDR_GAIN_DIST_AUTO;
        }
        d.readFloat(57, &m_swAgcGainDb, -1.0f);
        d.readString(58, &m_swAgcCustom, RtlSdrSwAgcCustomProfile::defaults().toString());
        m_swAgcCustom = RtlSdrSwAgcCustomProfile::parse(m_swAgcCustom).toString();
        d.readString(69, &m_swAgcProfiles, "");
        d.readBool(11, &m_noModMode, false);
        d.readBool(12, &m_transverterMode, false);
        d.readS64(13, &m_transverterDeltaFrequency, 0);
        d.readU32(14, &m_rfBandwidth, 2500 * 1000);
        d.readBool(15, &m_offsetTuning, false);
        d.readBool(16, &m_useReverseAPI, false);
        d.readString(17, &m_reverseAPIAddress, "127.0.0.1");
        d.readU32(18, &utmp, 0);

        if ((utmp > 1023) && (utmp < 65535)) {
            m_reverseAPIPort = utmp;
        } else {
            m_reverseAPIPort = 8888;
        }

        d.readU32(19, &utmp, 0);
        m_reverseAPIDeviceIndex = utmp > 99 ? 99 : utmp;
        d.readBool(20, &m_iqOrder, true);
        d.readBool(21, &m_biasTee, false);
        d.readFloat(22, &m_replayOffset, 0.0f);
        d.readFloat(23, &m_replayLength, 20.0f);
        d.readFloat(24, &m_replayStep, 5.0f);
        d.readBool(25, &m_replayLoop, false);
        d.readString(26, &m_title, "RTL-SDR");
        d.readString(46, &m_rtlAgc, "");

		return true;
	}
	else
	{
		resetToDefaults();
		return false;
	}
}

void RTLSDRSettings::applySettings(const QStringList& settingsKeys, const RTLSDRSettings& settings)
{
    if (settingsKeys.contains("centerFrequency")) {
        m_centerFrequency = settings.m_centerFrequency;
    }
    if (settingsKeys.contains("devSampleRate")) {
        m_devSampleRate = settings.m_devSampleRate;
    }
    if (settingsKeys.contains("lowSampleRate")) {
        m_lowSampleRate = settings.m_lowSampleRate;
    }
    if (settingsKeys.contains("gain")) {
        m_gain = settings.m_gain;
    }
    if (settingsKeys.contains("loPpmCorrection")) {
        m_loPpmCorrection = settings.m_loPpmCorrection;
    }
    if (settingsKeys.contains("log2Decim")) {
        m_log2Decim = settings.m_log2Decim;
    }
    if (settingsKeys.contains("fcPos")) {
        m_fcPos = settings.m_fcPos;
    }
    if (settingsKeys.contains("dcBlock")) {
        m_dcBlock = settings.m_dcBlock;
    }
    if (settingsKeys.contains("iqImbalance")) {
        m_iqImbalance = settings.m_iqImbalance;
    }
    if (settingsKeys.contains("agc")) {
        m_agc = settings.m_agc;
    }

    if (settingsKeys.contains("tunerAgc")) {
        m_tunerAgc = settings.m_tunerAgc;
    }

    if (settingsKeys.contains("lnaGain")) {
        m_lnaGain = settings.m_lnaGain;
    }
    if (settingsKeys.contains("lnaGainMode")) {
        m_lnaGainMode = settings.m_lnaGainMode;
    }
    if (settingsKeys.contains("mixGain")) {
        m_mixGain = settings.m_mixGain;
    }
    if (settingsKeys.contains("mixGainMode")) {
        m_mixGainMode = settings.m_mixGainMode;
    }
    if (settingsKeys.contains("vgaCode")) {
        m_vgaCode = settings.m_vgaCode;
    }
    if (settingsKeys.contains("vgaMode")) {
        m_vgaMode = settings.m_vgaMode;
    }
    if (settingsKeys.contains("lnaVthHigh")) {
        m_lnaVthHigh = settings.m_lnaVthHigh;
    }
    if (settingsKeys.contains("lnaVthLow")) {
        m_lnaVthLow = settings.m_lnaVthLow;
    }
    if (settingsKeys.contains("mixVthHigh")) {
        m_mixVthHigh = settings.m_mixVthHigh;
    }
    if (settingsKeys.contains("mixVthLow")) {
        m_mixVthLow = settings.m_mixVthLow;
    }
    if (settingsKeys.contains("rfFiltPwr")) {
        m_rfFiltPwr = settings.m_rfFiltPwr;
    }
    if (settingsKeys.contains("rfFiltBypass")) {
        m_rfFiltBypass = settings.m_rfFiltBypass;
    }
    if (settingsKeys.contains("swAgcTarget")) {
        m_swAgcTargetTenths = settings.m_swAgcTargetTenths;
        if (m_swAgcTargetTenths < -600) m_swAgcTargetTenths = -600;
        if (m_swAgcTargetTenths > 0) m_swAgcTargetTenths = 0;
        m_swAgcTargetDb = (m_swAgcTargetTenths >= 0) ? 0 : (m_swAgcTargetTenths - 5) / 10;
    }
    if (settingsKeys.contains("swAgcProfile")) {
        m_swAgcProfile = settings.m_swAgcProfile;
        if (m_swAgcProfile < 0 || m_swAgcProfile > 255) {
            m_swAgcProfile = SWAGC_PROFILE_FM_BROADCAST;
        }
    }
    if (settingsKeys.contains("swAgcCustom")) {
        m_swAgcCustom = RtlSdrSwAgcCustomProfile::parse(settings.m_swAgcCustom).toString();
    }
    if (settingsKeys.contains("swAgcProfiles")) {
        m_swAgcProfiles = settings.m_swAgcProfiles;
    }
    if (settingsKeys.contains("gainDistribution")) {
        m_gainDistribution = settings.m_gainDistribution;
        if (m_gainDistribution < RTL_SDR_GAIN_DIST_AUTO || m_gainDistribution >= RTL_SDR_GAIN_DIST_COUNT) {
            m_gainDistribution = RTL_SDR_GAIN_DIST_AUTO;
        }
    }
    if (settingsKeys.contains("agcMode")) {
        m_agcMode = settings.m_agcMode;
        if (m_agcMode < AGC_MODE_OFF) m_agcMode = AGC_MODE_OFF;
        if (m_agcMode > AGC_MODE_SOFTWARE_PIN) m_agcMode = AGC_MODE_SOFTWARE_PIN;
        m_swAgc = (m_agcMode == AGC_MODE_SOFTWARE || m_agcMode == AGC_MODE_SOFTWARE_CENTER
                || m_agcMode == AGC_MODE_SOFTWARE_PIN);
    } else if (settingsKeys.contains("swAgc")) {
        m_swAgc = settings.m_swAgc;
        if (m_swAgc) {
            if (m_agcMode != AGC_MODE_SOFTWARE_CENTER && m_agcMode != AGC_MODE_SOFTWARE_PIN) {
                m_agcMode = AGC_MODE_SOFTWARE;
            }
        } else if (m_agcMode == AGC_MODE_SOFTWARE || m_agcMode == AGC_MODE_SOFTWARE_CENTER
                   || m_agcMode == AGC_MODE_SOFTWARE_PIN) {
            m_agcMode = AGC_MODE_OFF;
        }
    }
    if (settingsKeys.contains("showControls")) {
        m_showControls = settings.m_showControls;
    }
    if (settingsKeys.contains("firProfile")) {
        m_firProfile = qBound(0, settings.m_firProfile, 2);
    }
    if (settingsKeys.contains("firTaps")) {
        m_firTaps = settings.m_firTaps;
    }
    if (settingsKeys.contains("agcClock")) {
        m_agcClock = settings.m_agcClock;
        if (m_agcClock < AGC_CLOCK_1KHZ || m_agcClock >= AGC_CLOCK_COUNT) {
            m_agcClock = AGC_CLOCK_60HZ;
        }
    }
    if (settingsKeys.contains("pdet1Enable")) {
        m_pdet1Enable = settings.m_pdet1Enable;
    }
    if (settingsKeys.contains("pdet3Enable")) {
        m_pdet3Enable = settings.m_pdet3Enable;
    }
    if (settingsKeys.contains("agcClockEnable")) {
        m_agcClockEnable = settings.m_agcClockEnable;
    }
    if (settingsKeys.contains("pdet3Gain")) {
        m_pdet3Gain = qBound(0, settings.m_pdet3Gain, 15);
    }
    if (settingsKeys.contains("pdet1Gain")) {
        m_pdet1Gain = qBound(0, settings.m_pdet1Gain, 7);
    }
    if (settingsKeys.contains("pdet2Gain")) {
        m_pdet2Gain = qBound(0, settings.m_pdet2Gain, 7);
    }
    if (settingsKeys.contains("pdetClock")) {
        m_pdetClock = qBound(0, settings.m_pdetClock, 63);
    }
    if (settingsKeys.contains("filterExtEnable")) {
        m_filterExt = settings.m_filterExt;
    }
    if (settingsKeys.contains("noModMode")) {
        m_noModMode = settings.m_noModMode;
    }
    if (settingsKeys.contains("transverterMode")) {
        m_transverterMode = settings.m_transverterMode;
    }
    if (settingsKeys.contains("iqOrder")) {
        m_iqOrder = settings.m_iqOrder;
    }
    if (settingsKeys.contains("centerFrequency")) {
        m_centerFrequency = settings.m_centerFrequency;
    }
    if (settingsKeys.contains("centerFrequencyNormal")) {
        m_centerFrequencyNormal = settings.m_centerFrequencyNormal;
    }
    if (settingsKeys.contains("centerFrequencyDs")) {
        m_centerFrequencyDs = settings.m_centerFrequencyDs;
    }
    if (settingsKeys.contains("transverterDeltaFrequency")) {
        m_transverterDeltaFrequency = settings.m_transverterDeltaFrequency;
    }
    if (settingsKeys.contains("rfBandwidth")) {
        m_rfBandwidth = settings.m_rfBandwidth;
    }
    if (settingsKeys.contains("offsetTuning")) {
        m_offsetTuning = settings.m_offsetTuning;
    }
    if (settingsKeys.contains("biasTee")) {
        m_biasTee = settings.m_biasTee;
    }
    if (settingsKeys.contains("replayOffset")) {
        m_replayOffset = settings.m_replayOffset;
    }
    if (settingsKeys.contains("replayLength")) {
        m_replayLength = settings.m_replayLength;
    }
    if (settingsKeys.contains("replayStep")) {
        m_replayStep = settings.m_replayStep;
    }
    if (settingsKeys.contains("replayLoop")) {
        m_replayLoop = settings.m_replayLoop;
    }
    if (settingsKeys.contains("useReverseAPI")) {
        m_useReverseAPI = settings.m_useReverseAPI;
    }
    if (settingsKeys.contains("reverseAPIAddress")) {
        m_reverseAPIAddress = settings.m_reverseAPIAddress;
    }
    if (settingsKeys.contains("reverseAPIPort")) {
        m_reverseAPIPort = settings.m_reverseAPIPort;
    }
    if (settingsKeys.contains("reverseAPIDeviceIndex")) {
        m_reverseAPIDeviceIndex = settings.m_reverseAPIDeviceIndex;
    }
    if (settingsKeys.contains("title")) {
        m_title = settings.m_title;
    }
    if (settingsKeys.contains("rtlAgc")) {
        m_rtlAgc = settings.m_rtlAgc;
    }
}

QString RTLSDRSettings::getDebugString(const QStringList& settingsKeys, bool force) const
{
    std::ostringstream ostr;

    if (settingsKeys.contains("title") || force) {
        ostr << " m_title: " << m_title.toStdString();
    }
    if (settingsKeys.contains("rtlAgc") || force) {
        ostr << " m_rtlAgc: " << m_rtlAgc.toStdString();
    }
    if (settingsKeys.contains("centerFrequency") || force) {
        ostr << " m_centerFrequency: " << m_centerFrequency;
    }
    if (settingsKeys.contains("centerFrequencyNormal") || force) {
        ostr << " m_centerFrequencyNormal: " << m_centerFrequencyNormal;
    }
    if (settingsKeys.contains("centerFrequencyDs") || force) {
        ostr << " m_centerFrequencyDs: " << m_centerFrequencyDs;
    }
    if (settingsKeys.contains("devSampleRate") || force) {
        ostr << " m_devSampleRate: " << m_devSampleRate;
    }
    if (settingsKeys.contains("lowSampleRate") || force) {
        ostr << " m_lowSampleRate: " << m_lowSampleRate;
    }
    if (settingsKeys.contains("gain") || force) {
        ostr << " m_gain: " << m_gain;
    }
    if (settingsKeys.contains("loPpmCorrection") || force) {
        ostr << " m_loPpmCorrection: " << m_loPpmCorrection;
    }
    if (settingsKeys.contains("log2Decim") || force) {
        ostr << " m_log2Decim: " << m_log2Decim;
    }
    if (settingsKeys.contains("fcPos") || force) {
        ostr << " m_fcPos: " << m_fcPos;
    }
    if (settingsKeys.contains("dcBlock") || force) {
        ostr << " m_dcBlock: " << m_dcBlock;
    }
    if (settingsKeys.contains("iqImbalance") || force) {
        ostr << " m_iqImbalance: " << m_iqImbalance;
    }
    if (settingsKeys.contains("mgc") || force) {
        ostr << " m_agc: " << m_agc;
    }
    if (settingsKeys.contains("tunerAgc") || force) {
        ostr << " m_tunerAgc: " << m_tunerAgc;
    }
    if (settingsKeys.contains("noModMode") || force) {
        ostr << " m_noModMode: " << m_noModMode;
    }
    if (settingsKeys.contains("transverterMode") || force) {
        ostr << " m_transverterMode: " << m_transverterMode;
    }
    if (settingsKeys.contains("iqOrder") || force) {
        ostr << " m_iqOrder: " << m_iqOrder;
    }
    if (settingsKeys.contains("transverterDeltaFrequency") || force) {
        ostr << " m_transverterDeltaFrequency: " << m_transverterDeltaFrequency;
    }
    if (settingsKeys.contains("rfBandwidth") || force) {
        ostr << " m_rfBandwidth: " << m_rfBandwidth;
    }
    if (settingsKeys.contains("offsetTuning") || force) {
        ostr << " m_offsetTuning: " << m_offsetTuning;
    }
    if (settingsKeys.contains("biasTee") || force) {
        ostr << " m_biasTee: " << m_biasTee;
    }
    if (settingsKeys.contains("rfFiltPwr") || force) {
        ostr << " m_rfFiltPwr: " << m_rfFiltPwr;
    }
    if (settingsKeys.contains("rfFiltBypass") || force) {
        ostr << " m_rfFiltBypass: " << m_rfFiltBypass;
    }
    if (settingsKeys.contains("swAgc") || force) {
        ostr << " m_swAgc: " << m_swAgc;
    }
    if (settingsKeys.contains("swAgcTarget") || force) {
        ostr << " m_swAgcTargetDb: " << m_swAgcTargetDb;
    }
    if (settingsKeys.contains("swAgcProfile") || force) {
        ostr << " m_swAgcProfile: " << m_swAgcProfile;
    }
    if (settingsKeys.contains("swAgcCustom") || force) {
        ostr << " m_swAgcCustom: " << m_swAgcCustom.toStdString();
    }
    if (settingsKeys.contains("swAgcProfiles") || force) {
        ostr << " m_swAgcProfiles: " << m_swAgcProfiles.toStdString();
    }
    if (settingsKeys.contains("gainDistribution") || force) {
        ostr << " m_gainDistribution: " << m_gainDistribution;
    }
    if (settingsKeys.contains("agcMode") || force) {
        ostr << " m_agcMode: " << m_agcMode;
    }
    if (settingsKeys.contains("showControls") || force) {
        ostr << " m_showControls: " << m_showControls;
    }
    if (settingsKeys.contains("firProfile") || force) {
        ostr << " m_firProfile: " << m_firProfile;
    }
    if (settingsKeys.contains("firTaps") || force) {
        ostr << " m_firTaps: " << m_firTaps.toStdString();
    }
    if (settingsKeys.contains("agcClock") || force) {
        ostr << " m_agcClock: " << m_agcClock;
    }
    if (settingsKeys.contains("pdet1Enable") || force) {
        ostr << " m_pdet1Enable: " << m_pdet1Enable;
    }
    if (settingsKeys.contains("pdet3Enable") || force) {
        ostr << " m_pdet3Enable: " << m_pdet3Enable;
    }
    if (settingsKeys.contains("agcClockEnable") || force) {
        ostr << " m_agcClockEnable: " << m_agcClockEnable;
    }
    if (settingsKeys.contains("pdet3Gain") || force) {
        ostr << " m_pdet3Gain: " << m_pdet3Gain;
    }
    if (settingsKeys.contains("pdet1Gain") || force) {
        ostr << " m_pdet1Gain: " << m_pdet1Gain;
    }
    if (settingsKeys.contains("pdet2Gain") || force) {
        ostr << " m_pdet2Gain: " << m_pdet2Gain;
    }
    if (settingsKeys.contains("pdetClock") || force) {
        ostr << " m_pdetClock: " << m_pdetClock;
    }
    if (settingsKeys.contains("filterExtEnable") || force) {
        ostr << " m_filterExt: " << m_filterExt;
    }
    if (settingsKeys.contains("replayOffset") || force) {
        ostr << " m_replayOffset: " << m_replayOffset;
    }
    if (settingsKeys.contains("replayLength") || force) {
        ostr << " m_replayLength: " << m_replayLength;
    }
    if (settingsKeys.contains("replayStep") || force) {
        ostr << " m_replayStep: " << m_replayStep;
    }
    if (settingsKeys.contains("replayLoop") || force) {
        ostr << " m_replayLoop: " << m_replayLoop;
    }
    if (settingsKeys.contains("useReverseAPI") || force) {
        ostr << " m_useReverseAPI: " << m_useReverseAPI;
    }
    if (settingsKeys.contains("reverseAPIAddress") || force) {
        ostr << " m_reverseAPIAddress: " << m_reverseAPIAddress.toStdString();
    }
    if (settingsKeys.contains("reverseAPIPort") || force) {
        ostr << " m_reverseAPIPort: " << m_reverseAPIPort;
    }
    if (settingsKeys.contains("reverseAPIDeviceIndex") || force) {
        ostr << " m_reverseAPIDeviceIndex: " << m_reverseAPIDeviceIndex;
    }

    return QString(ostr.str().c_str());
}
