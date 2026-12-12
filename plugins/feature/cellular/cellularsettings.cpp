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

#include <algorithm>

#include <QColor>
#include <QStringList>

#include "util/simpleserializer.h"
#include "settings/serializable.h"

#include "cellularsettings.h"

namespace
{

const int kMaxNetworkId = CellularNetworkSettings::kMaxId;
const int kMaxNetworks = CellularSettings::kMaxNetworks;
const int kMaxRules = CellularNetworkSettings::kMaxRules;

// The fields of a network, at the keys from first on (the controller of version 1 kept its one
// network at keys 1..13).
void writeNetwork(SimpleSerializer& s, const CellularNetworkSettings& n, quint32 first)
{
    s.writeS32(first + 0, n.m_system);
    s.writeString(first + 1, n.m_country);
    s.writeS32(first + 2, n.m_area);
    s.writeS32(first + 3, n.m_areaNo);
    s.writeS32(first + 4, n.m_msPower);
    s.writeString(first + 5, n.m_carriers);
    s.writeBool(first + 6, n.m_compandor);
    s.writeBool(first + 7, n.m_sendCallerId);
    s.writeBool(first + 8, n.m_sendClock);
    s.writeString(first + 9, n.m_smscNumber);
    s.writeS32(first + 11, n.m_rxDeviceSetIndex);
    s.writeS32(first + 12, n.m_txDeviceSetIndex);
}

void readNetwork(SimpleDeserializer& d, CellularNetworkSettings& n, quint32 first)
{
    d.readS32(first + 0, &n.m_system, 0);
    d.readString(first + 1, &n.m_country, "DK");
    d.readS32(first + 2, &n.m_area, 1);
    d.readS32(first + 3, &n.m_areaNo, 0);
    d.readS32(first + 4, &n.m_msPower, 1);
    d.readString(first + 5, &n.m_carriers, "1:cctc, 5:tc");
    d.readBool(first + 6, &n.m_compandor, true);
    d.readBool(first + 7, &n.m_sendCallerId, false);
    d.readBool(first + 8, &n.m_sendClock, false);
    d.readString(first + 9, &n.m_smscNumber, "");
    d.readS32(first + 11, &n.m_rxDeviceSetIndex, 0);
    d.readS32(first + 12, &n.m_txDeviceSetIndex, 1);
}

} // namespace

// ---- one network ----

CellularNetworkSettings::CellularNetworkSettings(int id) :
    m_id(id)
{
    resetToDefaults();
}

void CellularNetworkSettings::resetToDefaults()
{
    m_name = QString("Network %1").arg(m_id);
    m_enabled = true;
    m_system = 0;
    m_country = "DK";
    m_area = 1;
    m_y1 = -1;
    m_areaNo = 0;
    m_msPower = 1;
    m_ampsPower = 4;
    m_carriers = "1:cctc, 5:tc";
    m_compandor = true;
    m_sendCallerId = false;
    m_sendClock = false;
    m_smscNumber = "";
    m_smsCodepage = "";
    m_smsRetryS = 60;
    m_smsKeepS = 24 * 3600;
    m_callWaiting = false;
    m_sid = 0;
    m_dcc = 0;
    m_scc = 0;
    m_dialplan = CellularDialRule::defaults(true);
    m_callLimitS = 0;
    m_rxDeviceSetIndex = 0;
    m_txDeviceSetIndex = 1;
}

const QList<CellularNetworkSettings::Preset>& CellularNetworkSettings::presets()
{
    // AMPS: the dedicated control channels are 313 to 333 (system A) and 334 to 354 (system B); a
    // phone set to one system only looks there. TACS: 23 to 43 and 323 to 343.
    static const QList<Preset> list = {
        {"nmt450", "NMT-450", "Calling and traffic channel 1, traffic channel 5; the country and its traffic area in the dialog",
            SystemNmt450, "1:cctc, 5:tc", 0, 0, 0},
        {"nmt900", "NMT-900", "Calling and traffic channel 1, traffic channel 5; the country and its traffic area in the dialog",
            SystemNmt900, "1:cctc, 5:tc", 0, 0, 0},
        {"amps-a", "AMPS system A", "Control channel 313, voice channels 310, 307, 304; SID 1 (odd: system A)",
            SystemAmps, "313:cc, 310:vc, 307:vc, 304:vc", 1, 0, 0},
        {"amps-b", "AMPS system B", "Control channel 353, voice channels 356, 359, 362; SID 40 (even: system B); DCC 1 and SAT 1, so that it and system A on one receiver refuse each other's phones",
            SystemAmps, "353:cc, 356:vc, 359:vc, 362:vc", 40, 1, 1},
        {"tacs-a", "TACS band A", "Control channel 43, voice channels 46, 49, 52; AID 2051 (United Kingdom, band A)",
            SystemTacs, "43:cc, 46:vc, 49:vc, 52:vc", 2051, 0, 0},
        {"tacs-b", "TACS band B", "Control channel 343, voice channels 346, 349, 352; AID 3600 (United Kingdom, band B); DCC 1 and SAT 1 (band A has 0)",
            SystemTacs, "343:cc, 346:vc, 349:vc, 352:vc", 3600, 1, 1},
        {"jtacs", "JTACS", "Control channel 456, voice channels 458, 460, 462; AID 1",
            SystemJtacs, "456:cc, 458:vc, 460:vc, 462:vc", 0, 0, 0}
    };
    return list;
}

bool CellularNetworkSettings::applyPreset(const QString& key)
{
    for (const Preset& p : presets())
    {
        if (key == p.key)
        {
            m_system = p.system;
            m_carriers = p.carriers;
            m_sid = p.sid;
            m_dcc = p.dcc;
            m_scc = p.scc;
            m_dialplan = CellularDialRule::defaults(!isAmpsFamily());
            m_name = p.label;
            return true;
        }
    }
    return false;
}

QString CellularNetworkSettings::defaultCarriers(int system)
{
    for (const Preset& p : presets())
    {
        if (p.system == system) {
            return p.carriers;
        }
    }
    return QString();
}

bool CellularFarEnd::operator==(const CellularFarEnd& o) const
{
    return m_echoDelayMs == o.m_echoDelayMs && m_echoLevelDb == o.m_echoLevelDb && m_echoAnnounce == o.m_echoAnnounce
        && m_musicSource == o.m_musicSource && m_musicFile == o.m_musicFile && m_musicInput == o.m_musicInput
        && m_musicLevelDb == o.m_musicLevelDb && m_musicLoop == o.m_musicLoop;
}

// ---- a rule of a dialplan ----

CellularDialRule CellularDialRule::make(int match, int target)
{
    CellularDialRule r;
    r.m_match = match;
    r.m_target = target;
    return r;
}

QList<CellularDialRule> CellularDialRule::defaults(bool nmt)
{
    QList<CellularDialRule> rules;

    if (nmt) {
        rules.append(make(MatchSmsCentre, TargetSmsCentre));
    }
    rules.append(make(MatchConsole, TargetConsole));
    rules.append(make(MatchPhone, TargetPhone));
    rules.append(make(MatchAny, TargetEcho));
    return rules;
}

QByteArray CellularDialRule::serialize() const
{
    SimpleSerializer s(1);

    s.writeS32(1, m_match);
    s.writeString(2, m_pattern);
    s.writeS32(3, m_minLength);
    s.writeS32(4, m_maxLength);
    s.writeS32(5, m_dialStrip);
    s.writeString(6, m_dialAdd);
    s.writeS32(7, m_callerStrip);
    s.writeString(8, m_callerAdd);
    s.writeString(9, m_callerSet);
    s.writeS32(10, m_target);
    s.writeS32(11, m_cause);
    s.writeS32(20, m_farEnd.m_echoDelayMs);
    s.writeS32(21, m_farEnd.m_echoLevelDb);
    s.writeBool(22, m_farEnd.m_echoAnnounce);
    s.writeS32(23, m_farEnd.m_musicSource);
    s.writeString(24, m_farEnd.m_musicFile);
    s.writeString(25, m_farEnd.m_musicInput);
    s.writeS32(26, m_farEnd.m_musicLevelDb);
    s.writeBool(27, m_farEnd.m_musicLoop);
    return s.final();
}

bool CellularDialRule::deserialize(const QByteArray& data)
{
    SimpleDeserializer d(data);

    if (!d.isValid() || d.getVersion() != 1) {
        return false;
    }

    const CellularFarEnd defaults;
    d.readS32(1, &m_match, MatchAny);
    d.readString(2, &m_pattern, "");
    d.readS32(3, &m_minLength, 0);
    d.readS32(4, &m_maxLength, 0);
    d.readS32(5, &m_dialStrip, 0);
    d.readString(6, &m_dialAdd, "");
    d.readS32(7, &m_callerStrip, 0);
    d.readString(8, &m_callerAdd, "");
    d.readString(9, &m_callerSet, "");
    d.readS32(10, &m_target, TargetEcho);
    d.readS32(11, &m_cause, CauseUnknown);
    d.readS32(20, &m_farEnd.m_echoDelayMs, defaults.m_echoDelayMs);
    d.readS32(21, &m_farEnd.m_echoLevelDb, defaults.m_echoLevelDb);
    d.readBool(22, &m_farEnd.m_echoAnnounce, defaults.m_echoAnnounce);
    d.readS32(23, &m_farEnd.m_musicSource, defaults.m_musicSource);
    d.readString(24, &m_farEnd.m_musicFile, "");
    d.readString(25, &m_farEnd.m_musicInput, "");
    d.readS32(26, &m_farEnd.m_musicLevelDb, defaults.m_musicLevelDb);
    d.readBool(27, &m_farEnd.m_musicLoop, defaults.m_musicLoop);
    // the ranges of the web API and the dialog
    m_match = std::max(0, std::min(static_cast<int>(MatchSmsCentre), m_match));
    m_target = std::max(0, std::min(static_cast<int>(TargetSip), m_target));
    m_cause = std::max(0, std::min(static_cast<int>(CauseOutOfOrder), m_cause));
    m_minLength = std::max(0, std::min(32, m_minLength));
    m_maxLength = std::max(0, std::min(32, m_maxLength));
    m_dialStrip = std::max(0, std::min(32, m_dialStrip));
    m_callerStrip = std::max(0, std::min(32, m_callerStrip));
    m_farEnd.m_echoDelayMs = std::max(200, std::min(3000, m_farEnd.m_echoDelayMs));
    m_farEnd.m_echoLevelDb = std::max(-30, std::min(0, m_farEnd.m_echoLevelDb));
    m_farEnd.m_musicSource = std::max(0, std::min(2, m_farEnd.m_musicSource));
    m_farEnd.m_musicLevelDb = std::max(-30, std::min(0, m_farEnd.m_musicLevelDb));
    return true;
}

bool CellularDialRule::operator==(const CellularDialRule& o) const
{
    return m_match == o.m_match && m_pattern == o.m_pattern && m_minLength == o.m_minLength && m_maxLength == o.m_maxLength
        && m_dialStrip == o.m_dialStrip && m_dialAdd == o.m_dialAdd && m_callerStrip == o.m_callerStrip
        && m_callerAdd == o.m_callerAdd && m_callerSet == o.m_callerSet && m_target == o.m_target && m_cause == o.m_cause
        && m_farEnd == o.m_farEnd;
}

QByteArray CellularNetworkSettings::serialize() const
{
    SimpleSerializer s(1);

    s.writeS32(1, m_id);
    s.writeString(2, m_name);
    s.writeBool(3, m_enabled);
    s.writeS32(4, m_y1);
    writeNetwork(s, *this, 10);
    // the longest call (key 48 as before), the dialplan (its count at 60, its rules at 100..); the
    // keys 40..47 of the far ends of before stay unused
    s.writeS32(48, m_callLimitS);
    s.writeS32(60, std::min(static_cast<int>(m_dialplan.size()), kMaxRules));
    for (int i = 0; i < m_dialplan.size() && i < kMaxRules; i++) {
        s.writeBlob(100 + i, m_dialplan[i].serialize());
    }
    s.writeString(49, m_smsCodepage);
    // AMPS (keys 50..)
    s.writeS32(50, m_sid);
    s.writeS32(51, m_dcc);
    s.writeS32(52, m_scc);
    s.writeS32(53, m_ampsPower);
    // NMT: the queue of short messages
    s.writeS32(54, m_smsRetryS);
    s.writeS32(55, m_smsKeepS);
    s.writeBool(56, m_callWaiting);
    return s.final();
}

bool CellularNetworkSettings::deserialize(const QByteArray& data)
{
    SimpleDeserializer d(data);

    if (!d.isValid() || d.getVersion() != 1) {
        return false;
    }
    d.readS32(1, &m_id, 1);
    d.readString(2, &m_name, QString("Network %1").arg(m_id));
    d.readBool(3, &m_enabled, true);
    d.readS32(4, &m_y1, -1);
    readNetwork(d, *this, 10);
    d.readS32(48, &m_callLimitS, 0);
    int rules;
    d.readS32(60, &rules, -1);
    if (rules < 0)
    {
        m_dialplan = CellularDialRule::defaults(!isAmpsFamily());     // no rules stored: the defaults
    }
    else
    {
        m_dialplan.clear();
        for (int i = 0; i < rules && i < kMaxRules; i++)
        {
            QByteArray blob;
            CellularDialRule rule;
            d.readBlob(100 + i, &blob);
            if (rule.deserialize(blob)) {
                m_dialplan.append(rule);
            }
        }
    }
    d.readString(49, &m_smsCodepage, "");
    d.readS32(50, &m_sid, 0);
    d.readS32(51, &m_dcc, 0);
    d.readS32(52, &m_scc, 0);
    d.readS32(53, &m_ampsPower, 4);
    d.readS32(54, &m_smsRetryS, 60);
    d.readS32(55, &m_smsKeepS, 24 * 3600);
    d.readBool(56, &m_callWaiting, false);
    // the ranges of the web API and the dialog
    m_system = std::max(0, std::min(static_cast<int>(SystemJtacs), m_system));
    m_sid = std::max(0, std::min(32767, m_sid));
    m_dcc = std::max(0, std::min(3, m_dcc));
    m_scc = std::max(0, std::min(2, m_scc));
    m_msPower = std::max(0, std::min(3, m_msPower));
    m_ampsPower = std::max(0, std::min(7, m_ampsPower));
    m_smsRetryS = std::min(3600, std::max(5, m_smsRetryS));
    m_smsKeepS = std::max(m_smsRetryS, std::min(7 * 24 * 3600, m_smsKeepS));
    m_callLimitS = std::max(0, std::min(3600, m_callLimitS));
    return m_id >= 1 && m_id <= kMaxNetworkId;
}

bool CellularNetworkSettings::sameNetwork(const CellularNetworkSettings& o) const
{
    return m_id == o.m_id && m_system == o.m_system && m_country == o.m_country && m_area == o.m_area
        && m_y1 == o.m_y1 && m_areaNo == o.m_areaNo && m_msPower == o.m_msPower && m_carriers == o.m_carriers
        && m_compandor == o.m_compandor && m_sendCallerId == o.m_sendCallerId && m_sendClock == o.m_sendClock
        && m_smscNumber == o.m_smscNumber && m_smsCodepage == o.m_smsCodepage
        && m_smsRetryS == o.m_smsRetryS && m_smsKeepS == o.m_smsKeepS && m_callWaiting == o.m_callWaiting
        && m_sid == o.m_sid && m_dcc == o.m_dcc && m_scc == o.m_scc && m_ampsPower == o.m_ampsPower
        && m_rxDeviceSetIndex == o.m_rxDeviceSetIndex && m_txDeviceSetIndex == o.m_txDeviceSetIndex;
}

bool CellularNetworkSettings::parseCarriers(const QString& text, std::vector<modemnmt::NmtCarrierConfig>& carriers, QString& error)
{
    carriers.clear();
    bool anySupervisory = false;
    QString untoned;                    // the first traffic channel without a tone given
    const auto isTraffic = [](modemnmt::ChannelType type) {
        return type == modemnmt::ChannelType::Tc || type == modemnmt::ChannelType::AcTc || type == modemnmt::ChannelType::CcTc;
    };

    for (const QString& item : text.split(',', Qt::SkipEmptyParts))
    {
        const QStringList parts = item.trimmed().split(':');
        modemnmt::NmtCarrierConfig c;
        bool ok = false;

        if (parts.isEmpty() || parts.size() > 3)
        {
            error = QString("\"%1\": channel:type[:supervisory]").arg(item.trimmed());
            return false;
        }
        c.channel = parts[0].trimmed().toInt(&ok);
        if (!ok || c.channel <= 0 || c.channel >= modemnmt::NmtBaseStation::kIdStride)
        {
            error = QString("\"%1\": the channel is not a number").arg(item.trimmed());
            return false;
        }
        if (parts.size() < 2 || parts[1].trimmed().isEmpty())
        {
            error = QString("\"%1\": give the type of the channel (cc, cca, ccb, tc, actc, cctc or test), e.g. %2:tc")
                .arg(item.trimmed()).arg(c.channel);
            return false;
        }
        {
            const QString type = parts[1].trimmed().toLower();

            if (type == "cc") {
                c.type = modemnmt::ChannelType::Cc;
            } else if (type == "cca") {
                c.type = modemnmt::ChannelType::Cca;
            } else if (type == "ccb") {
                c.type = modemnmt::ChannelType::Ccb;
            } else if (type == "tc") {
                c.type = modemnmt::ChannelType::Tc;
            } else if (type == "actc") {
                c.type = modemnmt::ChannelType::AcTc;
            } else if (type == "cctc") {
                c.type = modemnmt::ChannelType::CcTc;
            } else if (type == "test") {
                c.type = modemnmt::ChannelType::Test;
            }
            else
            {
                error = QString("\"%1\": the type is cc, cca, ccb, tc, actc, cctc or test").arg(item.trimmed());
                return false;
            }
        }
        if (parts.size() > 2)
        {
            anySupervisory = true;
            c.supervisory = parts[2].trimmed().toInt(&ok);
            if (!ok || c.supervisory < 0 || c.supervisory > 4)
            {
                error = QString("\"%1\": the supervisory tone is 1..4").arg(item.trimmed());
                return false;
            }
        }
        else if (isTraffic(c.type))
        {
            untoned = untoned.isEmpty() ? item.trimmed() : untoned;
        }
        carriers.push_back(c);
    }

    if (carriers.empty())
    {
        error = "no carriers";
        return false;
    }
    // every call is supervised by a tone: the tones are given for all traffic channels (0 for
    // none) or for none of them
    if (anySupervisory && !untoned.isEmpty())
    {
        error = QString("\"%1\": give the supervisory tone of every traffic channel (1..4, 0 for none), or of none").arg(untoned);
        return false;
    }

    // the supervisory tones go round 1..4 on the channels that carry calls, as in the reference,
    // when none is given
    if (!anySupervisory)
    {
        int next = 0;
        for (modemnmt::NmtCarrierConfig& c : carriers)
        {
            // the tone is for channels that carry calls
            if (isTraffic(c.type)) {
                c.supervisory = (next++ % 4) + 1;
            }
        }
    }
    return true;
}

bool CellularNetworkSettings::networkConfig(modemnmt::NmtNetworkConfig& config, QString& error) const
{
    config = modemnmt::NmtNetworkConfig();
    config.id = m_id;
    config.system = m_system == 1 ? modemnmt::System::Nmt900 : modemnmt::System::Nmt450;
    config.country = m_country.trimmed().toStdString();
    config.area = m_area;
    config.y1 = m_y1;
    config.areaNo = m_areaNo;
    config.msPower = m_msPower;
    config.compandor = m_compandor;
    config.sendCallerId = m_sendCallerId;
    config.sendClock = m_sendClock;
    config.smscNumber = m_smscNumber.trimmed().toStdString();

    return parseCarriers(m_carriers, config.carriers, error);
}

bool CellularNetworkSettings::parseAmpsCarriers(const QString& text, int scc, std::vector<modemamps::AmpsCarrierConfig>& carriers,
    QString& error)
{
    carriers.clear();

    for (const QString& item : text.split(',', Qt::SkipEmptyParts))
    {
        const QStringList parts = item.trimmed().split(':');
        modemamps::AmpsCarrierConfig c;
        bool ok = false;

        if (parts.size() < 2 || parts.size() > 3)
        {
            error = QString("\"%1\": channel:type[:scc], the type cc, vc or ccvc, e.g. 353:cc").arg(item.trimmed());
            return false;
        }
        c.channel = parts[0].trimmed().toInt(&ok);
        if (!ok || c.channel <= 0 || c.channel >= modemamps::AmpsBaseStation::kIdStride)
        {
            error = QString("\"%1\": the channel is not a number").arg(item.trimmed());
            return false;
        }
        const QString type = parts[1].trimmed().toLower();
        if (type == "cc") {
            c.type = modemamps::AmpsChannelType::ControlPaging;
        } else if (type == "vc") {
            c.type = modemamps::AmpsChannelType::Voice;
        } else if (type == "ccvc") {
            c.type = modemamps::AmpsChannelType::ControlPagingVoice;
        }
        else
        {
            error = QString("\"%1\": the type is cc (control and paging), vc (voice) or ccvc (both, one transceiver)").arg(item.trimmed());
            return false;
        }
        c.scc = scc;
        if (parts.size() > 2)
        {
            c.scc = parts[2].trimmed().toInt(&ok);
            if (!ok || c.scc < 0 || c.scc > 2)
            {
                error = QString("\"%1\": the SAT colour code is 0..2").arg(item.trimmed());
                return false;
            }
        }
        carriers.push_back(c);
    }
    if (carriers.empty())
    {
        error = "no carriers";
        return false;
    }
    return true;
}

bool CellularNetworkSettings::ampsNetworkConfig(modemamps::AmpsNetworkConfig& config, QString& error) const
{
    config = modemamps::AmpsNetworkConfig();
    config.id = m_id;
    config.variant = ampsVariant();
    config.sid = static_cast<uint16_t>(std::max(0, std::min(m_sid, 32767)));
    config.dcc = std::max(0, std::min(m_dcc, 3));
    config.msPower = std::max(0, std::min(m_ampsPower, 7));
    config.sendCallerId = m_sendCallerId;
    if (m_scc < 0 || m_scc > 2)
    {
        error = "the SAT colour code is 0..2";
        return false;
    }
    return parseAmpsCarriers(m_carriers, m_scc, config.carriers, error);
}

// ---- the controller ----

CellularSettings::CellularSettings() :
    m_rollupState(nullptr)
{
    resetToDefaults();
}

void CellularSettings::resetToDefaults()
{
    m_networks.clear();
    m_networks.append(CellularNetworkSettings(1));
    m_leadMs = 100;
    m_logEnabled = false;
    m_logFilename = "cellular_log.csv";
    m_console = CellularConsole();
    m_sip = CellularSip();
    m_title = "Cellular";
    m_rgbColor = QColor(0, 160, 120).rgb();
    m_workspaceIndex = 0;
    m_networkColumnIndexes.clear();
    m_networkColumnSizes.clear();
    m_carrierColumnIndexes.clear();
    m_carrierColumnSizes.clear();
    for (int i = 0; i < kNetworkColumns; i++)
    {
        m_networkColumnIndexes.append(i);
        m_networkColumnSizes.append(-1);
    }
    for (int i = 0; i < kCarrierColumns; i++)
    {
        m_carrierColumnIndexes.append(i);
        m_carrierColumnSizes.append(-1);
    }
}

CellularNetworkSettings& CellularSettings::addNetwork()
{
    int id = 1;

    for (const CellularNetworkSettings& n : m_networks) {
        id = std::max(id, n.m_id + 1);
    }
    m_networks.append(CellularNetworkSettings(id));
    m_networks.last().m_enabled = false;
    return m_networks.last();
}

const CellularNetworkSettings *CellularSettings::network(int id) const
{
    for (const CellularNetworkSettings& n : m_networks)
    {
        if (n.m_id == id) {
            return &n;
        }
    }
    return nullptr;
}

QByteArray CellularSip::serialize() const
{
    SimpleSerializer s(1);

    s.writeBool(1, m_enabled);
    s.writeS32(2, m_mode);
    s.writeString(3, m_server);
    s.writeString(4, m_user);
    s.writeString(5, m_authUser);
    s.writeString(6, m_password);
    s.writeString(7, m_displayName);
    s.writeBool(8, m_registerTrunk);
    s.writeS32(9, m_registerSeconds);
    s.writeString(10, m_localAddress);
    s.writeS32(11, m_localPort);
    s.writeS32(12, m_rtpPortMin);
    s.writeS32(13, m_rtpPortMax);
    s.writeString(14, m_allowed);
    s.writeBool(15, m_numberFromTo);
    s.writeString(16, m_incomingNumber);
    s.writeS32(17, m_incomingNetwork);
    s.writeString(18, m_codecs);
    s.writeS32(19, m_keepAliveSeconds);

    return s.final();
}

bool CellularSip::deserialize(const QByteArray& data)
{
    SimpleDeserializer d(data);
    const CellularSip defaults;

    if (!d.isValid() || d.getVersion() != 1)
    {
        *this = defaults;
        return false;
    }
    d.readBool(1, &m_enabled, defaults.m_enabled);
    d.readS32(2, &m_mode, defaults.m_mode);
    d.readString(3, &m_server, "");
    d.readString(4, &m_user, "");
    d.readString(5, &m_authUser, "");
    d.readString(6, &m_password, "");
    d.readString(7, &m_displayName, "");
    d.readBool(8, &m_registerTrunk, defaults.m_registerTrunk);
    d.readS32(9, &m_registerSeconds, defaults.m_registerSeconds);
    d.readString(10, &m_localAddress, "");
    d.readS32(11, &m_localPort, defaults.m_localPort);
    d.readS32(12, &m_rtpPortMin, defaults.m_rtpPortMin);
    d.readS32(13, &m_rtpPortMax, defaults.m_rtpPortMax);
    d.readString(14, &m_allowed, "");
    d.readBool(15, &m_numberFromTo, defaults.m_numberFromTo);
    d.readString(16, &m_incomingNumber, "");
    d.readS32(17, &m_incomingNetwork, defaults.m_incomingNetwork);
    d.readString(18, &m_codecs, defaults.m_codecs);
    d.readS32(19, &m_keepAliveSeconds, defaults.m_keepAliveSeconds);
    // the ranges of the web API and the dialog
    m_mode = m_mode == ModeAccount ? ModeAccount : ModeTrunk;
    m_registerSeconds = std::max(60, std::min(86400, m_registerSeconds));
    m_localPort = std::max(0, std::min(65535, m_localPort));
    m_rtpPortMin = std::max(1024, std::min(65535, m_rtpPortMin));
    m_rtpPortMax = std::max(1024, std::min(65535, m_rtpPortMax));
    m_keepAliveSeconds = std::max(0, std::min(3600, m_keepAliveSeconds));
    return true;
}

QByteArray CellularSettings::serialize() const
{
    SimpleSerializer s(2);

    s.writeS32(1, m_leadMs);
    s.writeS32(2, m_networks.size());
    s.writeBool(3, m_logEnabled);
    s.writeString(4, m_logFilename);
    // the console (keys 5..10)
    s.writeString(5, m_console.m_number);
    s.writeString(6, m_console.m_speaker);
    s.writeString(7, m_console.m_microphone);
    s.writeS32(8, m_console.m_volumeDb);
    s.writeS32(9, m_console.m_micGainDb);
    s.writeBool(10, m_console.m_autoAnswer);
    s.writeBool(11, m_console.m_speakerMute);
    s.writeBool(12, m_console.m_micMute);
    s.writeString(20, m_title);
    s.writeU32(21, m_rgbColor);
    s.writeS32(22, m_workspaceIndex);
    s.writeBlob(23, m_geometryBytes);
    s.writeBlob(25, m_book);
    s.writeBlob(26, m_sip.serialize());
    if (m_rollupState) {
        s.writeBlob(24, m_rollupState->serialize());
    }
    for (int i = 0; i < m_networks.size(); i++) {
        s.writeBlob(static_cast<quint32>(100 + i), m_networks[i].serialize());
    }
    for (int i = 0; i < kNetworkColumns; i++)
    {
        s.writeS32(static_cast<quint32>(30 + i), m_networkColumnIndexes[i]);
        s.writeS32(static_cast<quint32>(40 + i), m_networkColumnSizes[i]);
    }
    for (int i = 0; i < kCarrierColumns; i++)
    {
        s.writeS32(static_cast<quint32>(50 + i), m_carrierColumnIndexes[i]);
        s.writeS32(static_cast<quint32>(60 + i), m_carrierColumnSizes[i]);
    }

    return s.final();
}

bool CellularSettings::deserialize(const QByteArray& data)
{
    SimpleDeserializer d(data);

    if (!d.isValid() || (d.getVersion() != 1 && d.getVersion() != 2))
    {
        resetToDefaults();
        return false;
    }

    QByteArray bytetmp;

    m_networks.clear();
    if (d.getVersion() == 1)
    {
        // one network
        CellularNetworkSettings n(1);
        readNetwork(d, n, 1);
        m_networks.append(n);
        d.readS32(14, &m_leadMs, 100);
        m_logEnabled = false;
        m_logFilename = "cellular_log.csv";
        m_console = CellularConsole();
    }
    else
    {
        int count = 0;

        d.readS32(1, &m_leadMs, 100);
        d.readS32(2, &count, 0);
        d.readBool(3, &m_logEnabled, false);
        d.readString(4, &m_logFilename, "cellular_log.csv");
        const CellularConsole console;
        d.readString(5, &m_console.m_number, console.m_number);
        d.readString(6, &m_console.m_speaker, "");
        d.readString(7, &m_console.m_microphone, "");
        d.readS32(8, &m_console.m_volumeDb, console.m_volumeDb);
        d.readS32(9, &m_console.m_micGainDb, console.m_micGainDb);
        d.readBool(10, &m_console.m_autoAnswer, console.m_autoAnswer);
        d.readBool(11, &m_console.m_speakerMute, console.m_speakerMute);
        d.readBool(12, &m_console.m_micMute, console.m_micMute);
        for (int i = 0; i < count && i < kMaxNetworks; i++)
        {
            CellularNetworkSettings n;

            d.readBlob(static_cast<quint32>(100 + i), &bytetmp);
            if (n.deserialize(bytetmp) && !network(n.m_id)) {
                m_networks.append(n);
            }
        }
    }

    d.readString(20, &m_title, "Cellular");
    d.readU32(21, &m_rgbColor, QColor(0, 160, 120).rgb());
    d.readS32(22, &m_workspaceIndex, 0);
    d.readBlob(23, &m_geometryBytes);
    d.readBlob(25, &m_book);
    d.readBlob(26, &bytetmp);
    m_sip.deserialize(bytetmp);
    for (int i = 0; i < kNetworkColumns; i++)
    {
        d.readS32(static_cast<quint32>(30 + i), &m_networkColumnIndexes[i], i);
        d.readS32(static_cast<quint32>(40 + i), &m_networkColumnSizes[i], -1);
    }
    for (int i = 0; i < kCarrierColumns; i++)
    {
        d.readS32(static_cast<quint32>(50 + i), &m_carrierColumnIndexes[i], i);
        d.readS32(static_cast<quint32>(60 + i), &m_carrierColumnSizes[i], -1);
    }
    if (m_rollupState)
    {
        d.readBlob(24, &bytetmp);
        m_rollupState->deserialize(bytetmp);
    }
    // the ranges of the web API and the dialogs
    m_leadMs = std::max(20, std::min(1000, m_leadMs));
    m_console.m_volumeDb = std::min(0, m_console.m_volumeDb);
    m_console.m_micGainDb = std::max(-20, std::min(20, m_console.m_micGainDb));

    return true;
}
