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

#ifndef INCLUDE_FEATURE_CELLULARSETTINGS_H_
#define INCLUDE_FEATURE_CELLULARSETTINGS_H_

#include <QByteArray>
#include <QList>
#include <QString>

#include "ampsbasestation.h"
#include "nmtbasestation.h"

class Serializable;

// The echo or music of a dialplan rule, and how it plays.
struct CellularFarEnd
{
    enum MusicSource
    {
        MusicMelody = 0,        // the built-in melody
        MusicFile = 1,          // a sound file (WAV)
        MusicInput = 2          // an SDRangel audio input
    };

    int m_echoDelayMs = 1000;   // 200..3000
    int m_echoLevelDb = 0;      // at most 0
    bool m_echoAnnounce = false;    // a short tone when the echo answers
    int m_musicSource = MusicMelody;
    QString m_musicFile;
    QString m_musicInput;       // the audio input device by name, empty: the default
    int m_musicLevelDb = 0;     // at most 0
    bool m_musicLoop = true;    // false: plays once, then the call ends

    bool operator==(const CellularFarEnd& o) const;
    bool operator!=(const CellularFarEnd& o) const { return !(*this == o); }
};

// One rule of a network's dialplan (modemcellular::DialRule): which dialled numbers it takes,
// the rewrite of the dialled and the calling number, where the call goes.
struct CellularDialRule
{
    enum Match
    {
        MatchExact = 0,
        MatchPrefix = 1,
        MatchAny = 2,
        MatchConsole = 3,       // the console's number
        MatchPhone = 4,         // a phone of the network (registered or of its form)
        MatchSmsCentre = 5      // NMT: the caller's SMS centre, its own or the network's
    };
    enum Target
    {
        TargetPhone = 0,
        TargetConsole = 1,
        TargetSmsCentre = 2,    // NMT
        TargetEcho = 3,
        TargetMusic = 4,
        TargetRefuse = 5,
        TargetSip = 6           // out by the SIP connection
    };
    enum Cause
    {
        CauseUnknown = 0,       // unknown number
        CauseBusy = 1,
        CauseCongestion = 2,
        CauseOutOfOrder = 3
    };

    int m_match = MatchAny;
    QString m_pattern;          // MatchExact, MatchPrefix
    int m_minLength = 0;        // digits of the dialled number, 0: no limit
    int m_maxLength = 0;
    int m_dialStrip = 0;        // the dialled number: strip so many first digits, then add in front
    QString m_dialAdd;
    int m_callerStrip = 0;      // the calling number the same way, or set in its place
    QString m_callerAdd;
    QString m_callerSet;
    int m_target = TargetEcho;
    int m_cause = CauseUnknown; // TargetRefuse
    CellularFarEnd m_farEnd;    // TargetEcho, TargetMusic

    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);
    bool operator==(const CellularDialRule& o) const;
    bool operator!=(const CellularDialRule& o) const { return !(*this == o); }

    // the rules of a new network: what the exchange did before the dialplans (NMT: the SMS centre
    // first; the console's number, a phone, any other number to echo)
    static QList<CellularDialRule> defaults(bool nmt);
    static CellularDialRule make(int match, int target);
};

// One network (one base station, NMT or of the AMPS family: AMPS, TACS, JTACS) and the radios it runs on.
struct CellularNetworkSettings
{
    enum System
    {
        SystemNmt450 = 0,
        SystemNmt900 = 1,
        SystemAmps = 2,
        SystemTacs = 3,
        SystemJtacs = 4
    };
    static constexpr int kMaxId = 200000;       // the carrier ids are id * 10000 + channel and are int
    static constexpr int kMaxRules = 200;       // of one dialplan, as many as the settings keep

    int m_id;                   // 1..: stable, the carrier ids are id * 10000 + channel
    QString m_name;
    bool m_enabled;             // on the air while the controller runs

    int m_system;               // System: NMT-450, NMT-900, AMPS, TACS, JTACS
    QString m_country;          // NMT: short name of the plan: DK, SE, NO, FI, NL, HU ...
    int m_area;                 // NMT: traffic area Y2 within the country
    int m_y1;                   // NMT: country digit Y1 in place of the country's (test network), -1: the country's
    int m_areaNo;               // NMT: area number 1..4, 0 for none
    int m_msPower;              // NMT: the highest power level of the phones 0..3
    int m_ampsPower;            // AMPS: the power level of the phones 0..7, 0 the strongest
    QString m_carriers;         // NMT "1:cctc:1, 5:tc:2" (see parseCarriers), AMPS "353:cc, 356:vc" (parseAmpsCarriers)
    int m_sid;                  // AMPS: the system identification 0..32767
    int m_dcc;                  // AMPS: the digital colour code 0..3
    int m_scc;                  // AMPS: the SAT colour code 0..2 of the voice channels (a carrier may give its own)
    bool m_compandor;
    bool m_sendCallerId;
    bool m_sendClock;
    QString m_smscNumber;
    QString m_smsCodepage;      // "vendor/model/codepage" of protocol nmt (CellularSmsText), empty: GSM default
    int m_smsRetryS;            // NMT: a message the phone did not take is tried again after so many seconds
    int m_smsKeepS;             // NMT: and kept so long, then dropped (its time to live)
    bool m_callWaiting;         // a call to a phone in a call waits (call waiting tone, the phone takes it)
    QList<CellularDialRule> m_dialplan;     // in order, the first that matches takes the call
    int m_callLimitS;           // the longest call of the network in seconds (any call), 0: no limit

    // the device sets that carry the Cellular Rx and the Cellular Tx channel of this network
    int m_rxDeviceSetIndex;
    int m_txDeviceSetIndex;

    explicit CellularNetworkSettings(int id = 1);
    void resetToDefaults();

    // A network to start from: a system with carriers that work on one device at the least rate (a
    // control channel and three voice or traffic channels next to it) and the identification of
    // its band. The rest is as it was.
    struct Preset
    {
        const char *key;        // "amps-a", for the API
        const char *label;      // "AMPS system A"
        const char *about;      // one line: what it sets
        int system;
        const char *carriers;
        int sid;                // AMPS family: SID or AID (0: the default of the band)
        int dcc;                // AMPS family: the colour codes; system B differs from A, so that
        int scc;                // the two on one receiver refuse each other's phones (and images)
    };
    static const QList<Preset>& presets();
    // false: no preset of this key
    bool applyPreset(const QString& key);
    // the carriers a system starts with (those of its first preset)
    static QString defaultCarriers(int system);
    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);

    // The carriers, comma separated: channel:type[:supervisory]. The type has to be given: cc, tc,
    // cctc, actc (NMT-900), cca, ccb (NMT-900) or test. The supervisory tone is 1..4 on a traffic
    // channel; when no carrier gives one, the traffic channels get 1, 2, 3, 4, 1 ... in turn.
    // False with a reason if the text cannot be read.
    static bool parseCarriers(const QString& text, std::vector<modemnmt::NmtCarrierConfig>& carriers, QString& error);
    // The network as the base station takes it; false with a reason if the carriers cannot be read.
    bool networkConfig(modemnmt::NmtNetworkConfig& config, QString& error) const;

    // AMPS, TACS or JTACS: the base station of modemamps
    bool isAmpsFamily() const { return m_system == SystemAmps || m_system == SystemTacs || m_system == SystemJtacs; }
    modemamps::AmpsVariant ampsVariant() const
    {
        return m_system == SystemTacs ? modemamps::AmpsVariant::Tacs
            : m_system == SystemJtacs ? modemamps::AmpsVariant::Jtacs : modemamps::AmpsVariant::Amps;
    }
    // the standard of its phones: their key in the book
    modemcellular::Standard standard() const { return standardOf(m_system); }
    static modemcellular::Standard standardOf(int system)
    {
        switch (system)
        {
        case SystemAmps: return modemcellular::Standard::Amps;
        case SystemTacs: return modemcellular::Standard::Tacs;
        case SystemJtacs: return modemcellular::Standard::Jtacs;
        case SystemNmt900: return modemcellular::Standard::Nmt900;
        default: break;
        }
        return modemcellular::Standard::Nmt450;
    }
    static int systemOf(modemcellular::Standard standard)
    {
        switch (standard)
        {
        case modemcellular::Standard::Amps: return SystemAmps;
        case modemcellular::Standard::Tacs: return SystemTacs;
        case modemcellular::Standard::Jtacs: return SystemJtacs;
        case modemcellular::Standard::Nmt900: return SystemNmt900;
        case modemcellular::Standard::Nmt450: break;
        }
        return SystemNmt450;
    }
    // the system's name: NMT-450, NMT-900, AMPS, TACS, JTACS
    static const char *systemName(int system) { return modemcellular::standardName(standardOf(system)); }
    // The AMPS carriers, comma separated: channel:type[:scc]. The type is cc (the control and paging
    // channel) or vc (a voice channel); the SAT colour code 0..2 of a voice channel, if not given,
    // is the network's (scc). False with a reason if the text cannot be read.
    static bool parseAmpsCarriers(const QString& text, int scc, std::vector<modemamps::AmpsCarrierConfig>& carriers, QString& error);
    // The AMPS network as its base station takes it.
    bool ampsNetworkConfig(modemamps::AmpsNetworkConfig& config, QString& error) const;
    // What the base station has to start again for (everything but the name and the switch).
    bool sameNetwork(const CellularNetworkSettings& other) const;
};

// The console: the operator's own phone, one for all networks.
struct CellularConsole
{
    QString m_number = "1000001";   // the number the phones call it on, registered on every network
    QString m_speaker;              // the audio output by name, empty or SDRangel's default name: the default (also for listening in)
    QString m_microphone;           // the audio input by name, empty or SDRangel's default name: the default
    int m_volumeDb = 0;             // the speaker, at most 0
    int m_micGainDb = 0;            // the microphone, -20..+20 dB
    bool m_autoAnswer = false;      // a call to it is answered at once
    bool m_speakerMute = false;     // the speaker plays nothing (listening in too)
    bool m_micMute = false;         // the far end hears silence (touch tones still go)

    bool operator==(const CellularConsole& o) const
    {
        return m_number == o.m_number && m_speaker == o.m_speaker && m_microphone == o.m_microphone
            && m_volumeDb == o.m_volumeDb && m_micGainDb == o.m_micGainDb && m_autoAnswer == o.m_autoAnswer
            && m_speakerMute == o.m_speakerMute && m_micMute == o.m_micMute;
    }
    bool operator!=(const CellularConsole& o) const { return !(*this == o); }
};

// The SIP connection of the networks (one for all): an account of a provider or a PBX, or a
// trunk to a PBX. A network's dialplan sends calls to it with a rule to SIP.
struct CellularSip
{
    enum Mode
    {
        ModeAccount = 0,
        ModeTrunk = 1
    };

    bool m_enabled = false;
    int m_mode = ModeTrunk;
    QString m_server;               // Account: the registrar; Trunk: the peer (host[:port])
    QString m_user;                 // Account: its user (number); Trunk: the user to register, empty: none
    QString m_authUser;             // empty: the user
    QString m_password;
    QString m_displayName;
    bool m_registerTrunk = false;   // Trunk: register at the peer too
    int m_registerSeconds = 600;
    QString m_localAddress;         // empty: the one routed to the server
    int m_localPort = 5060;
    int m_rtpPortMin = 16384;
    int m_rtpPortMax = 32767;
    QString m_allowed;              // addresses calls may come from, separated by spaces or commas; empty: the server's
    bool m_numberFromTo = false;    // Trunk: the called number from To, else the request URI
    QString m_incomingNumber;       // Account: the number an incoming call dials, empty: the user
    int m_incomingNetwork = 0;      // the network incoming calls go to, 0: the first whose dialplan takes the number
    QString m_codecs = "L16 PCMU PCMA";     // in the order offered
    int m_keepAliveSeconds = 0;     // Trunk: OPTIONS to the peer every so many seconds (a PBX's qualify), 0: none

    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);
    bool operator==(const CellularSip& o) const { return serialize() == o.serialize(); }
    bool operator!=(const CellularSip& o) const { return !(*this == o); }
};

// The networks of the controller.
struct CellularSettings
{
    static constexpr int kMaxNetworks = 64;     // as many as the settings keep

    QList<CellularNetworkSettings> m_networks;
    CellularConsole m_console;
    CellularSip m_sip;
    int m_leadMs;               // lead of the transmitters over the receivers
    bool m_logEnabled;          // the log also into the .csv file m_logFilename
    QString m_logFilename;

    QString m_title;
    quint32 m_rgbColor;
    int m_workspaceIndex;
    QByteArray m_geometryBytes;
    // The book of phones (CellularBook) as it was saved. Read only when settings are loaded (a
    // preset): the feature keeps the book itself and ignores this in ordinary settings messages.
    QByteArray m_book;
    Serializable *m_rollupState;
    // order and sizes of the columns of the networks and carriers tables (size 0: hidden, -1: auto)
    static constexpr int kNetworkColumns = 8;          // keys 30-37 and 40-47
    static constexpr int kCarrierColumns = 10;
    QList<int> m_networkColumnIndexes;
    QList<int> m_networkColumnSizes;
    QList<int> m_carrierColumnIndexes;
    QList<int> m_carrierColumnSizes;

    CellularSettings();
    void resetToDefaults();
    void setRollupState(Serializable *rollupState) { m_rollupState = rollupState; }
    QByteArray serialize() const;
    bool deserialize(const QByteArray& data);

    // a new network with the next free id, not on the air
    CellularNetworkSettings& addNetwork();
    const CellularNetworkSettings *network(int id) const;
};

#endif // INCLUDE_FEATURE_CELLULARSETTINGS_H_
