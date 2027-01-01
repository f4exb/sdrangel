///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 SDRangel contributors                                    //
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

#ifndef INCLUDE_FEATURE_MIDICONTROLLER_H_
#define INCLUDE_FEATURE_MIDICONTROLLER_H_

#include <QHash>
#include <QList>
#include <QMutex>
#include <QNetworkRequest>
#include <QTimer>
#include <memory>
#include <vector>

#include <rtmidi/RtMidi.h>

#include "feature/feature.h"
#include "util/message.h"

#include "midicontrollersettings.h"

class WebAPIAdapterInterface;
class QNetworkAccessManager;
class QNetworkReply;

namespace SWGSDRangel {
    class SWGDeviceState;
    class SWGFeatureSettings;
    class SWGFeatureReport;
}

class MIDIController : public Feature
{
	Q_OBJECT
public:
    class MsgConfigureMIDIController : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        const MIDIControllerSettings& getSettings() const { return m_settings; }
        const QList<QString>& getSettingsKeys() const { return m_settingsKeys; }
        bool getForce() const { return m_force; }

        static MsgConfigureMIDIController* create(const MIDIControllerSettings& settings, const QList<QString>& settingsKeys, bool force) {
            return new MsgConfigureMIDIController(settings, settingsKeys, force);
        }

    private:
        MIDIControllerSettings m_settings;
        QList<QString> m_settingsKeys;
        bool m_force;

        MsgConfigureMIDIController(const MIDIControllerSettings& settings, const QList<QString>& settingsKeys, bool force) :
            Message(),
            m_settings(settings),
            m_settingsKeys(settingsKeys),
            m_force(force)
        { }
    };

    class MsgStartStop : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        bool getStartStop() const { return m_startStop; }

        static MsgStartStop* create(bool startStop) {
            return new MsgStartStop(startStop);
        }

    protected:
        bool m_startStop;

        MsgStartStop(bool startStop) :
            Message(),
            m_startStop(startStop)
        { }
    };

    class MsgLearn : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int getMapping() const { return m_mapping; }

        static MsgLearn* create(int mapping) {
            return new MsgLearn(mapping);
        }

    private:
        int m_mapping;

        MsgLearn(int mapping) :
            Message(),
            m_mapping(mapping)
        { }
    };

    class MsgClearBinding : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int getMapping() const { return m_mapping; }

        static MsgClearBinding* create(int mapping) {
            return new MsgClearBinding(mapping);
        }

    private:
        int m_mapping;

        MsgClearBinding(int mapping) :
            Message(),
            m_mapping(mapping)
        { }
    };

    class MsgLearned : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int getMapping() const { return m_mapping; }
        int getKind() const { return m_kind; }
        int getChannel() const { return m_channel; }
        int getNumber() const { return m_number; }

        static MsgLearned* create(int mapping, int kind, int channel, int number) {
            return new MsgLearned(mapping, kind, channel, number);
        }

    private:
        int m_mapping;
        int m_kind;
        int m_channel;
        int m_number;

        MsgLearned(int mapping, int kind, int channel, int number) :
            Message(),
            m_mapping(mapping),
            m_kind(kind),
            m_channel(channel),
            m_number(number)
        { }
    };

    // Sent when a mapping row fired. value is the event detail: relative delta for relative
    // mode, +1/-1 for step up/down, new state 0/1 for toggle, 0 for commands; applied is true
    // when the target setting was patched (2xx) or the command did something.
    class MsgFired : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int getMapping() const { return m_mapping; }
        int getValue() const { return m_value; }
        bool getApplied() const { return m_applied; }

        static MsgFired* create(int mapping, int value, bool applied) {
            return new MsgFired(mapping, value, applied);
        }

    private:
        int m_mapping;
        int m_value;
        bool m_applied;

        MsgFired(int mapping, int value, bool applied) :
            Message(),
            m_mapping(mapping),
            m_value(value),
            m_applied(applied)
        { }
    };

    // Sent for every channel-voice event received while running. mapping is the first mapping
    // matching the control (or -1), firedMapping is the mapping that acted (or -1), pending marks
    // a relative event waiting for its coalesced settings write.
    class MsgEvent : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int getKind() const { return m_kind; }
        int getChannel() const { return m_channel; }
        int getNumber() const { return m_number; }
        int getValue() const { return m_value; }
        int getMapping() const { return m_mapping; }
        int getFiredMapping() const { return m_firedMapping; }
        bool isPending() const { return m_pending; }
        int getDetail() const { return m_detail; }
        bool getApplied() const { return m_applied; }
        const QString& getPort() const { return m_port; }

        static MsgEvent* create(int kind, int channel, int number, int value,
                int mapping, int firedMapping, bool pending, int detail, bool applied,
                const QString& port) {
            return new MsgEvent(kind, channel, number, value, mapping, firedMapping, pending, detail, applied, port);
        }

    private:
        int m_kind;
        int m_channel;
        int m_number;
        int m_value;
        int m_mapping;
        int m_firedMapping;
        bool m_pending;
        int m_detail;
        bool m_applied;
        QString m_port; // input port the event came from

        MsgEvent(int kind, int channel, int number, int value,
                int mapping, int firedMapping, bool pending, int detail, bool applied,
                const QString& port) :
            Message(),
            m_kind(kind),
            m_channel(channel),
            m_number(number),
            m_value(value),
            m_mapping(mapping),
            m_firedMapping(firedMapping),
            m_pending(pending),
            m_detail(detail),
            m_applied(applied),
            m_port(port)
        { }
    };

    class MsgMidiEvent : public Message {
        MESSAGE_CLASS_DECLARATION

    public:
        int getKind() const { return m_kind; }
        int getChannel() const { return m_channel; }
        int getNumber() const { return m_number; }
        int getValue() const { return m_value; }
        int getPortIndex() const { return m_portIndex; }
        const QString& getPortName() const { return m_portName; }

        static MsgMidiEvent* create(int kind, int channel, int number, int value,
                int portIndex, const QString& portName) {
            return new MsgMidiEvent(kind, channel, number, value, portIndex, portName);
        }

    private:
        int m_kind;    // 1: note, 2: cc, 3: poly key pressure, 4: program change, 5: channel pressure, 6: pitch bend
        int m_channel; // MIDI channel 1-16
        int m_number;  // note, controller, key or program number 0-127
        int m_value;   // velocity, pressure, controller or program value, or pitch bend 0-16383
        int m_portIndex; // index of the input port in the opened list (per-input press state)
        QString m_portName; // name of the input port the message came from

        MsgMidiEvent(int kind, int channel, int number, int value, int portIndex, const QString& portName) :
            Message(),
            m_kind(kind),
            m_channel(channel),
            m_number(number),
            m_value(value),
            m_portIndex(portIndex),
            m_portName(portName)
        { }
    };

    MIDIController(WebAPIAdapterInterface *webAPIAdapterInterface);
    virtual ~MIDIController();
    virtual void destroy() { delete this; }
    virtual bool handleMessage(const Message& cmd);

    virtual void getIdentifier(QString& id) const { id = objectName(); }
    virtual QString getIdentifier() const { return objectName(); }
    virtual void getTitle(QString& title) const { title = m_settings.m_title; }

    virtual QByteArray serialize() const;
    virtual bool deserialize(const QByteArray& data);

    virtual int webapiRun(bool run,
            SWGSDRangel::SWGDeviceState& response,
            QString& errorMessage);

    virtual int webapiSettingsGet(
            SWGSDRangel::SWGFeatureSettings& response,
            QString& errorMessage);

    virtual int webapiSettingsPutPatch(
            bool force,
            const QStringList& featureSettingsKeys,
            SWGSDRangel::SWGFeatureSettings& response,
            QString& errorMessage);

    virtual int webapiReportGet(
            SWGSDRangel::SWGFeatureReport& response,
            QString& errorMessage);

    static void webapiFormatFeatureSettings(
        SWGSDRangel::SWGFeatureSettings& response,
        const MIDIControllerSettings& settings);

    static void webapiUpdateFeatureSettings(
            MIDIControllerSettings& settings,
            const QStringList& featureSettingsKeys,
            SWGSDRangel::SWGFeatureSettings& response);

    void webapiFormatFeatureReport(SWGSDRangel::SWGFeatureReport& response);

    static const char* const m_featureIdURI;
    static const char* const m_featureId;

    // MsgLearn mapping value requesting a learn for the Add mapping dialog: the result is
    // sent back as MsgLearned with mapping -1 and no existing mapping is touched.
    static const int LearnDialogMapping = -2;

    static void midiCallback(double timeStamp, std::vector<unsigned char> *message, void *userData);

    // Decode a relative CC value using the selected format; the centre value (64) is a no-op
    // in the 1/127 and binary offset formats.
    int decodeRelative(int value) const;

    // Names of the MIDI input ports that are actually open, empty when no port is open.
    const QStringList& getOpenedPorts() const { return m_openedPorts; }

private:
    // One callback context per opened input: RtMidi needs the user data to stay valid until
    // the port is closed, so the contexts are owned here and freed after the ports close.
    struct MidiPortContext
    {
        MIDIController *controller = nullptr;
        int index = 0;
        QString name;
    };

    MIDIControllerSettings m_settings;
    QList<RtMidiIn*> m_midiIns;
    QStringList m_openedPorts;
    std::vector<std::unique_ptr<MidiPortContext>> m_portContexts;
    QString m_portError;
    int m_learningMapping;
    // Per-input last value: [port][kind][channel-1][number], flattened. Separate per input so two
    // controllers sending the same control number keep their own press and release pairing.
    std::vector<std::vector<int>> m_lastValue;
    int& lastValue(int port, int kind, int channel, int number);

    // The monitor: the same events the Last events list shows, newest last, at most 100.
    struct EventRecord
    {
        qint64 timestampMs = 0;
        int kind = 0;
        int channel = 0;
        int number = 0;
        int value = 0;
        QString port;
        int mapping = 0;
        int firedMapping = 0;
        bool pending = false;
        int detail = 0;
        bool applied = false;
    };

    mutable QMutex m_eventsMutex;
    QList<EventRecord> m_events;

    void recordEvent(int kind, int channel, int number, int value, const QString& port,
            int mapping, int firedMapping, bool pending, int detail, bool applied);
    void markEventApplied(int mapping, bool applied);
    void clearEvents();
    int m_lastMappingDetail; // toggle new state (0/1) reported by executeMapping
    QTimer *m_flushTimer; // coalesces fast wheel, step and fader events into one settings write

    struct PendingWrite
    {
        int delta = 0; // relative delta or signed step count
        int absolute = 0; // latest absolute source value (control position, velocity or program number)
        bool hasAbsolute = false;
    };

    QHash<int, PendingWrite> m_pendingWrites; // mapping index -> pending coalesced write
    QNetworkAccessManager *m_networkManager;
    QNetworkRequest m_networkRequest;

    void start();
    void stop();
    bool openMidiPorts();
    void closeMidiPorts();
    void resetInputState();
    void handleMidiEvent(int kind, int channel, int number, int value, int port, const QString& portName);
    bool executeMapping(const MIDIControllerMapping& mapping, int delta);
    void flushPendingWrites();
    bool resolveMappingTarget(const MIDIControllerMapping& mapping, int& deviceIndex, int& channelIndex) const;
    bool applyMappingSetting(const MIDIControllerMapping& mapping, int delta, int absoluteValue, bool hasAbsolute);
    bool computeNewValue(const MIDIControllerMapping& mapping, int delta, int absoluteValue, bool hasAbsolute, double current, double& newValue, const QString& schemaKey);
    void applySettings(const MIDIControllerSettings& settings, const QList<QString>& settingsKeys, bool force = false);
    void webapiReverseSendSettings(const QList<QString>& featureSettingsKeys, const MIDIControllerSettings& settings, bool force);
    void networkManagerFinished(QNetworkReply *reply);
};

#endif // INCLUDE_FEATURE_MIDICONTROLLER_H_
