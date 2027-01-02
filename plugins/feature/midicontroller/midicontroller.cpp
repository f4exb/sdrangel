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

#include <QBuffer>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QMutexLocker>
#include <QTimer>
#include <QFile>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTextStream>
#include <QUrl>

#include <cmath>
#include <cstring>

#include "SWGFeatureSettings.h"
#include "SWGDeviceState.h"
#include "SWGDeviceSettings.h"
#include "SWGChannelSettings.h"
#include "SWGErrorResponse.h"
#include "SWGFeatureReport.h"
#include "SWGMIDIControllerEvent.h"
#include "SWGMIDIControllerMapping.h"
#include "SWGMIDIControllerReport.h"

#include "channel/channelapi.h"
#include "channel/channelwebapiutils.h"
#include "device/deviceapi.h"
#include "device/deviceset.h"
#include "dsp/devicesamplesink.h"
#include "dsp/devicesamplemimo.h"
#include "dsp/devicesamplesource.h"
#include "webapi/webapiutils.h"
#include "settings/serializable.h"
#include "maincore.h"

#include "midicontroller.h"

MESSAGE_CLASS_DEFINITION(MIDIController::MsgConfigureMIDIController, Message)
MESSAGE_CLASS_DEFINITION(MIDIController::MsgStartStop, Message)
MESSAGE_CLASS_DEFINITION(MIDIController::MsgLearn, Message)
MESSAGE_CLASS_DEFINITION(MIDIController::MsgClearBinding, Message)
MESSAGE_CLASS_DEFINITION(MIDIController::MsgLearned, Message)
MESSAGE_CLASS_DEFINITION(MIDIController::MsgFired, Message)
MESSAGE_CLASS_DEFINITION(MIDIController::MsgEvent, Message)
MESSAGE_CLASS_DEFINITION(MIDIController::MsgMidiEvent, Message)

namespace {

// Find the key in the first-level sub-objects of a settings JSON tree (same walk as
// WebAPIUtils::getSubObject*) and read a numeric value. Booleans count as 0/1; strings,
// arrays, objects and missing keys are skipped so a later sub-object can still supply it.
bool readNumericSetting(const QJsonObject& json, const QString& key, double& value)
{
    for (QJsonObject::const_iterator it = json.begin(); it != json.end(); ++it)
    {
        const QJsonValue jsonValue = it.value();

        if (!jsonValue.isObject()) {
            continue;
        }

        const QJsonObject subObject = jsonValue.toObject();

        if (!subObject.contains(key)) {
            continue;
        }

        const QJsonValue subValue = subObject[key];

        if (subValue.isDouble()) {
            value = subValue.toDouble();
            return true;
        }
        if (subValue.isBool()) {
            value = subValue.toBool() ? 1.0 : 0.0;
            return true;
        }
    }

    return false;
}

// Write a numeric value into the first-level sub-object that holds the key, keeping the JSON
// type of the existing value so a boolean setting stays a JSON boolean.
bool writeNumericSetting(QJsonObject& json, const QString& key, double value)
{
    for (QJsonObject::iterator it = json.begin(); it != json.end(); ++it)
    {
        if (!it.value().isObject()) {
            continue;
        }

        QJsonObject subObject = it.value().toObject();

        if (!subObject.contains(key)) {
            continue;
        }

        const QJsonValue current = subObject[key];

        if (current.isBool()) {
            subObject[key] = (value != 0.0);
        } else if (current.isDouble()) {
            subObject[key] = value;
        } else {
            return false;
        }

        it.value() = subObject;
        return true;
    }

    return false;
}

// Name of the first-level sub-object that holds the settings of the target, e.g.
// "plutoSdrInputSettings" or "amDemodSettings". Its lowercase matches the WebAPI schema
// name (PlutoSdrInputSettings, AMDemodSettings) used to look up schema descriptions and
// ranges, which is more reliable than deriving it from the hardware or channel id.
QString settingsObjectKey(const QJsonObject& json)
{
    for (QJsonObject::const_iterator it = json.begin(); it != json.end(); ++it)
    {
        if (!it.value().isObject()) {
            continue;
        }

        const QJsonObject subObject = it.value().toObject();

        for (QJsonObject::const_iterator sub = subObject.begin(); sub != subObject.end(); ++sub)
        {
            if (sub.value().isDouble() || sub.value().isBool()) {
                return it.key();
            }
        }
    }

    return QString();
}

// Numeric range of a setting key from the bundled WebAPI schema (minimum / maximum), kept
// per settings class (e.g. KiwiSDRSettings, AMDemodSettings). Ranges from other plugin types
// sharing a key are only a fallback for unknown schemas.
struct SettingRange
{
    bool hasMin = false;
    bool hasMax = false;
    double min = 0.0;
    double max = 0.0;
};

struct SettingRanges
{
    QHash<QString, QHash<QString, SettingRange>> bySchema;
};

const SettingRanges& webapiSchemaSettingRanges()
{
    static const SettingRanges ranges = []() {
        SettingRanges result;
        const QRegularExpression schemaRe(QStringLiteral("^([A-Za-z_][A-Za-z0-9_]*):"));
        const QRegularExpression fieldRe(QStringLiteral("^ {4}([A-Za-z_][A-Za-z0-9_]*):"));
        const QRegularExpression minRe(QStringLiteral("^ +minimum:[ ]*([-+0-9.eE]+)"));
        const QRegularExpression maxRe(QStringLiteral("^ +maximum:[ ]*([-+0-9.eE]+)"));
        const QDir dir(QStringLiteral(":/webapi/doc/swagger/include"));
        const QStringList files = dir.entryList(QStringList() << QStringLiteral("*.yaml"), QDir::Files);

        for (const QString& file : files)
        {
            QFile f(dir.filePath(file));

            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }

            QTextStream in(&f);
            QString line;
            QString schema;
            QString currentKey;

            const auto updateMin = [&result](const QString& schemaName, const QString& key, double value) {
                SettingRange& schemaRange = result.bySchema[schemaName.toLower()][key];
                if (!schemaRange.hasMin || (value < schemaRange.min)) {
                    schemaRange.min = value;
                    schemaRange.hasMin = true;
                }
            };

            const auto updateMax = [&result](const QString& schemaName, const QString& key, double value) {
                SettingRange& schemaRange = result.bySchema[schemaName.toLower()][key];
                if (!schemaRange.hasMax || (value > schemaRange.max)) {
                    schemaRange.max = value;
                    schemaRange.hasMax = true;
                }
            };

            while (!(line = in.readLine()).isNull())
            {
                const QRegularExpressionMatch schemaMatch = schemaRe.match(line);

                if (schemaMatch.hasMatch())
                {
                    schema = schemaMatch.captured(1);
                    currentKey.clear();
                    continue;
                }

                const QRegularExpressionMatch field = fieldRe.match(line);

                if (field.hasMatch())
                {
                    currentKey = field.captured(1);
                    continue;
                }

                if (currentKey.isEmpty() || schema.isEmpty()) {
                    continue;
                }

                const QRegularExpressionMatch minMatch = minRe.match(line);

                if (minMatch.hasMatch())
                {
                    bool ok = false;
                    const double value = minMatch.captured(1).toDouble(&ok);
                    if (ok) {
                        updateMin(schema, currentKey, value);
                    }
                    continue;
                }

                const QRegularExpressionMatch maxMatch = maxRe.match(line);

                if (maxMatch.hasMatch())
                {
                    bool ok = false;
                    const double value = maxMatch.captured(1).toDouble(&ok);
                    if (ok) {
                        updateMax(schema, currentKey, value);
                    }
                }
            }
        }

        return result;
    }();

    return ranges;
}

// Range of a setting key in the schema of its own settings class only. Without a known
// schema no range is returned so a setting is never clamped with another plugin's bounds.
SettingRange settingRangeFor(const QString& schemaKey, const QString& key)
{
    if (schemaKey.isEmpty()) {
        return SettingRange();
    }

    const SettingRanges& ranges = webapiSchemaSettingRanges();
    const auto schemaIt = ranges.bySchema.constFind(schemaKey.toLower());

    if (schemaIt == ranges.bySchema.constEnd()) {
        return SettingRange();
    }

    const auto fieldIt = schemaIt->constFind(key);
    return (fieldIt != schemaIt->constEnd()) ? *fieldIt : SettingRange();
}

double clampToSettingRange(const QString& schemaKey, const QString& key, bool clamp, double value, bool& changed)
{
    changed = false;

    if (!clamp) {
        return value;
    }

    const SettingRange range = settingRangeFor(schemaKey, key);
    double clamped = value;

    if (range.hasMin && (clamped < range.min)) {
        clamped = range.min;
    }
    if (range.hasMax && (clamped > range.max)) {
        clamped = range.max;
    }

    changed = clamped != value;
    return clamped;
}

// Fill the mappings list of a SWG settings object from the plugin settings.
void formatMidiMappings(SWGSDRangel::SWGMIDIControllerSettings *swgSettings, const QList<MIDIControllerMapping>& mappingsList)
{
    if (!swgSettings) {
        return;
    }

    QList<SWGSDRangel::SWGMIDIControllerMapping*> *mappings = swgSettings->getMappings();

    if (mappings == nullptr)
    {
        mappings = new QList<SWGSDRangel::SWGMIDIControllerMapping*>();
        swgSettings->setMappings(mappings);
    }
    else
    {
        for (auto *mapping : *mappings) {
            delete mapping;
        }
        mappings->clear();
    }

    for (const MIDIControllerMapping& mapping : mappingsList)
    {
        SWGSDRangel::SWGMIDIControllerMapping *swgMapping = new SWGSDRangel::SWGMIDIControllerMapping();
        swgMapping->setKind(mapping.m_kind);
        swgMapping->setChannel(mapping.m_channel);
        swgMapping->setNumber(mapping.m_number);
        swgMapping->setTarget(mapping.m_target);
        swgMapping->setDeviceIndex(mapping.m_deviceIndex);
        swgMapping->setChannelIndex(mapping.m_channelIndex);
        swgMapping->setSetting(new QString(mapping.m_setting));
        swgMapping->setMode(mapping.m_mode);
        swgMapping->setEvent(mapping.m_event);
        swgMapping->setStep(mapping.m_step);
        swgMapping->setClamp(mapping.m_clamp);
        swgMapping->setRangeMin(mapping.m_rangeMin);
        swgMapping->setRangeMax(mapping.m_rangeMax);
        mappings->append(swgMapping);
    }
}

} // namespace

const char* const MIDIController::m_featureIdURI = "sdrangel.feature.midicontroller";
const char* const MIDIController::m_featureId = "MIDIController";

MIDIController::MIDIController(WebAPIAdapterInterface *webAPIAdapterInterface) :
    Feature(m_featureIdURI, webAPIAdapterInterface),
    m_learningMapping(-1),
    m_lastMappingDetail(0),
    m_flushTimer(nullptr),
    m_networkManager(nullptr)
{
    qDebug("MIDIController::MIDIController: webAPIAdapterInterface: %p", webAPIAdapterInterface);
    setObjectName(m_featureId);
    setState(StIdle);
    m_errorMessage = "MIDIController error";

    // A fast endless knob or a held step button sends dozens of events a second; each settings
    // write is a full get+patch on this (the GUI) thread. Coalesce a short burst into one write
    // so the panel and the settings keep up with the control.
    m_flushTimer = new QTimer(this);
    m_flushTimer->setSingleShot(true);
    connect(m_flushTimer, &QTimer::timeout, this, [this]() { flushPendingWrites(); });

    m_networkManager = new QNetworkAccessManager(this);
    connect(m_networkManager, &QNetworkAccessManager::finished, this, &MIDIController::networkManagerFinished);
}

MIDIController::~MIDIController()
{
    stop();
}

void MIDIController::resetInputState()
{
    m_learningMapping = -1; // no capture survives a stop or a restart
    m_lastMappingDetail = 0;
    m_pendingWrites.clear();

    if (m_flushTimer) {
        m_flushTimer->stop();
    }

    // -1 marks a control that has not been seen yet, so the first value of a fader or
    // velocity pad is always taken (a fader resting at zero still writes From).
    for (std::vector<int>& values : m_lastValue) {
        std::fill(values.begin(), values.end(), -1);
    }
}

int& MIDIController::lastValue(int port, int kind, int channel, int number)
{
    if (m_lastValue.empty()) {
        m_lastValue.assign(1, std::vector<int>(7 * 16 * 128, -1));
    }

    const int portIndex = (port >= 0 && port < static_cast<int>(m_lastValue.size())) ? port : 0;
    std::vector<int>& values = m_lastValue[portIndex];
    const int index = ((kind * 16) + (channel - 1)) * 128 + number;
    return values[index];
}

void MIDIController::start()
{
	qDebug("MIDIController::start");

    if (getState() == StRunning) {
        return; // already listening: do not close and reopen the port
    }

    resetInputState();

    if (!openMidiPorts())
    {
        m_errorMessage = m_portError.isEmpty() ? QString("No MIDI input port available") : m_portError;
        setState(StError);
        return;
    }

    setState(StRunning);
}

void MIDIController::stop()
{
    qDebug("MIDIController::stop");
    resetInputState();
    closeMidiPorts();
    setState(StIdle);
}

bool MIDIController::openMidiPorts()
{
    closeMidiPorts();
    m_portError.clear();

    try
    {
        QStringList available;

        {
            RtMidiIn probe;
            const unsigned int count = probe.getPortCount();

            for (unsigned int i = 0; i < count; i++) {
                available.append(QString::fromStdString(probe.getPortName(i)));
            }
        }

        if (available.isEmpty())
        {
            qWarning("MIDIController::openMidiPorts: no MIDI input ports available");
            m_portError = "No MIDI input port available";
            return false;
        }

        // An empty selection means every available input; named inputs must all be present,
        // otherwise another controller would silently drive the SDR.
        QStringList wanted;

        for (const QString& name : m_settings.m_midiPorts)
        {
            if (!name.isEmpty() && !wanted.contains(name)) {
                wanted.append(name);
            }
        }

        QList<int> wantedIndices;

        if (wanted.isEmpty())
        {
            // no selection: every input, by index so two devices with the same name both open
            for (int i = 0; i < available.size(); i++) {
                wantedIndices.append(i);
            }
        }
        else
        {
            bool missingAny = false;
            QStringList missing;

            for (const QString& name : wanted)
            {
                if (!available.contains(name)) {
                    missing.append(name);
                    missingAny = true;
                }
            }

            if (missingAny)
            {
                qWarning("MIDIController::openMidiPorts: ports not found: %s", qPrintable(missing.join(", ")));
                m_portError = (missing.size() == 1)
                    ? QString("MIDI input port '%1' not found").arg(missing.first())
                    : QString("MIDI input ports not found: %1").arg(missing.join(", "));
                return false;
            }

            for (const QString& name : wanted)
            {
                const int index = available.indexOf(name);

                if (!wantedIndices.contains(index)) {
                    wantedIndices.append(index);
                }
            }
        }

        for (int index : wantedIndices)
        {
            const QString& name = available[index];
            std::unique_ptr<RtMidiIn> midiIn(new RtMidiIn());
            midiIn->ignoreTypes(true, true, true);

            std::unique_ptr<MidiPortContext> context(new MidiPortContext{
                this, static_cast<int>(m_openedPorts.size()), name});
            midiIn->setCallback(&MIDIController::midiCallback, context.get());

            qDebug("MIDIController::openMidiPorts: opening port %d (%s)", index, qPrintable(name));
            midiIn->openPort(static_cast<unsigned int>(index));

            m_portContexts.push_back(std::move(context));
            m_midiIns.append(midiIn.release());
            m_openedPorts.append(name);
        }

        m_lastValue.assign(m_openedPorts.size(), std::vector<int>(7 * 16 * 128, -1));
        return true;
    }
    catch (const RtMidiError& error)
    {
        qWarning("MIDIController::openMidiPorts: RtMidiError: %s", error.what());
        closeMidiPorts();
        m_portError = QString("MIDI input error: %1").arg(error.what());
        return false;
    }
}

void MIDIController::closeMidiPorts()
{
    m_learningMapping = -1; // closing and reopening the port does not keep a learn armed
    m_openedPorts.clear();

    // closePort joins the input thread, so the callback contexts must stay valid until after it
    for (RtMidiIn *midiIn : m_midiIns)
    {
        try
        {
            midiIn->cancelCallback();
            midiIn->closePort();
        }
        catch (const RtMidiError& error)
        {
            qWarning("MIDIController::closeMidiPorts: RtMidiError: %s", error.what());
        }

        delete midiIn;
    }

    m_midiIns.clear();
    m_portContexts.clear();
}

void MIDIController::midiCallback(double timeStamp, std::vector<unsigned char> *message, void *userData)
{
    (void) timeStamp;

    if (!userData || !message || message->empty())
    {
        return;
    }

    const unsigned char status = (*message)[0];

    if (!(status & 0x80)) {
        return; // not a status byte: no channel-voice message starts here
    }

    const unsigned char cmd = status & 0xF0;
    const size_t size = message->size();
    const bool dataBytesValid = ((size < 2) || ((*message)[1] < 0x80))
        && ((size < 3) || ((*message)[2] < 0x80));

    if (!dataBytesValid) {
        return; // a data byte with bit 7 set is malformed
    }

    int kind = 0;
    int number = 0;
    int value = 0;

    switch (cmd)
    {
    case 0x80: // Note-Off
        if (size != 3) {
            return;
        }
        kind = 1;
        number = (*message)[1];
        // Note-Off is never a note-on trigger, regardless of its release velocity.
        value = 0;
        break;
    case 0x90: // Note-On
        if (size != 3) {
            return;
        }
        kind = 1;
        number = (*message)[1];
        value = (*message)[2];
        break;
    case 0xA0: // Poly Key Pressure
        if (size != 3) {
            return;
        }
        kind = 3;
        number = (*message)[1];
        value = (*message)[2];
        break;
    case 0xB0: // Control Change
        if (size != 3) {
            return;
        }
        kind = 2;
        number = (*message)[1];
        value = (*message)[2];
        break;
    case 0xC0: // Program Change
        if (size != 2) {
            return;
        }
        kind = 4;
        number = (*message)[1];
        value = 127; // a press
        break;
    case 0xD0: // Channel Pressure
        if (size != 2) {
            return;
        }
        kind = 5;
        number = 0;
        value = (*message)[1];
        break;
    case 0xE0: // Pitch Bend
        if (size != 3) {
            return;
        }
        kind = 6;
        number = 0;
        value = (((*message)[2] << 7) | (*message)[1]); // 0..16383, centre 8192
        break;
    default:
        return; // SysEx, timing, active sensing and other non-channel-voice messages
    }

    const int channel = (status & 0x0F) + 1;

    MidiPortContext *context = static_cast<MidiPortContext*>(userData);
    context->controller->getInputMessageQueue()->push(
        MsgMidiEvent::create(kind, channel, number, value, context->index, context->name));
}

int MIDIController::decodeRelative(int value) const
{
    if (m_settings.m_relativeFormat == 1) {
        return value - 64; // binary offset: 64 is centre, 65..127 steps up, 0..63 steps down
    }

    if (m_settings.m_relativeFormat == 2) {
        return value < 64 ? value : value - 128; // two's complement: 127 is -1, 64 is -64
    }

    // 1/127 format: 64 is centre, 65..127 steps down, 1..63 steps up.
    if (value == 64) {
        return 0;
    }

    return value >= 64 ? value - 128 : value;
}

void MIDIController::handleMidiEvent(int kind, int channel, int number, int value, int port, const QString& portName)
{
    if (getState() != StRunning) {
        m_learningMapping = -1;
        return;
    }

    if ((kind < 1) || (kind > 6) || (channel < 1) || (channel > 16) || (number < 0) || (number > 127)) {
        return;
    }

    const auto pushGuiEvent = [this, kind, channel, number, value, &portName](
            int mapping, int firedMapping, bool pending, int detail, bool applied) {
        // the monitor ring and the GUI list carry the same events
        recordEvent(kind, channel, number, value, portName, mapping, firedMapping, pending, detail, applied);

        if (m_guiMessageQueue) {
            m_guiMessageQueue->push(MsgEvent::create(kind, channel, number, value,
                mapping, firedMapping, pending, detail, applied, portName));
        }
    };

    // CC 120-127 are Channel Mode messages (MIDI 1.0 Table IV), not controls: a receiver that
    // does not implement them ignores them, so they can neither be learnt nor mapped.
    if ((kind == 2) && (number >= 120))
    {
        pushGuiEvent(-1, -1, false, 0, false);
        return;
    }

    // CC 96/97 are Data Increment/Decrement (MIDI 1.0 Table III): the data byte is a dummy and
    // each message is a single step up or down.
    const bool dataIncrement = (kind == 2) && (number == 96);
    const bool dataDecrement = (kind == 2) && (number == 97);

    if (m_learningMapping != -1)
    {
        // A Note-On with velocity greater than zero, or any other channel-voice event, is a learn trigger.
        // Note-Off and a Note-On with velocity 0 resolve to value == 0 and are ignored.
        if ((kind == 1) && (value <= 0)) {
            return;
        }

        if (m_learningMapping == LearnDialogMapping)
        {
            lastValue(port, kind, channel, number) = value;
            m_learningMapping = -1;

            qDebug("MIDIController::handleMidiEvent: dialog learnt control: kind %d channel %d number %d",
                kind, channel, number);

            if (m_guiMessageQueue)
            {
                m_guiMessageQueue->push(MsgLearned::create(-1, kind, channel, number));
            }

            return;
        }

        if (m_learningMapping >= m_settings.m_mappings.size())
        {
            m_learningMapping = -1;
            return;
        }

        MIDIControllerMapping& mapping = m_settings.m_mappings[m_learningMapping];
        mapping.m_kind = kind;
        mapping.m_channel = channel;
        mapping.m_number = number;
        // target, setting, mode and step are left unchanged

        // Remember the value this control already had: a control held while it is being
        // learnt must not look like a fresh press on its next repeat.
        lastValue(port, kind, channel, number) = value;

        const int index = m_learningMapping;
        m_learningMapping = -1;

        qDebug("MIDIController::handleMidiEvent: learnt mapping %d: kind %d channel %d number %d",
            index, kind, channel, number);

        if (m_guiMessageQueue)
        {
            m_guiMessageQueue->push(MsgLearned::create(index, kind, channel, number));
        }

        return;
    }

    // Work out the press and release edges of this event, then match the mappings. A note
    // release is a Note-Off or a Note-On with velocity zero (MIDI 1.0 p.10), and only counts
    // when the note was held: a stray Note-Off must not fire a release mapping.
    const int previous = lastValue(port, kind, channel, number);
    bool press = false;
    bool release = false;

    switch (kind)
    {
    case 1: // note
        press = value > 0;
        release = (value <= 0) && (previous > 0);
        break;
    case 2: // cc
        if (dataIncrement || dataDecrement) {
            press = true; // independent of the data byte
        } else {
            press = (previous < 64) && (value >= 64);
        }
        release = (previous >= 64) && (value < 64);
        break;
    case 3: // poly key pressure
    case 5: // channel pressure
        press = (previous < 64) && (value >= 64);
        release = (previous >= 64) && (value < 64);
        break;
    case 4: // program change
        press = true; // no release
        break;
    case 6: // pitch bend
        press = (previous < 8192) && (value >= 8192);
        release = (previous >= 8192) && (value < 8192);
        break;
    default:
        break;
    }

    lastValue(port, kind, channel, number) = value;

    int firstMatching = -1;
    int firedMapping = -1;
    bool pendingEvent = false;
    int eventDetail = 0;
    bool eventApplied = false;

    for (int i = 0; i < m_settings.m_mappings.size(); i++)
    {
        const MIDIControllerMapping& mapping = m_settings.m_mappings[i];

        if ((mapping.m_kind != kind) || (mapping.m_channel != channel) || (mapping.m_number != number)) {
            continue;
        }

        if (firstMatching < 0) {
            firstMatching = i;
        }

        // The relative mode acts on every value and the program change has no release:
        // both ignore the trigger and act on a press
        const bool useRelease = (mapping.m_event == EventRelease)
            && (mapping.m_mode != ModeRelative) && (mapping.m_mode != ModeAbsolute) && (kind != 4);
        const bool edge = useRelease ? release : press;

        int delta = 0;
        bool fire = false;

        if (mapping.m_target == TargetCommand)
        {
            fire = edge;
        }
        else if (mapping.m_mode == ModeRelative)
        {
            if (kind == 2)
            {
                if (dataIncrement) {
                    delta = 1;
                } else if (dataDecrement) {
                    delta = -1;
                } else {
                    delta = decodeRelative(value);
                }
                fire = delta != 0;
            }
            else if (kind == 6)
            {
                delta = value - 8192;
                fire = delta != 0;
            }
        }
        else if (mapping.m_mode == ModeAbsolute)
        {
            bool changed = false;
            int source = 0;

            if (kind == 4) {
                changed = false; // a program change has no value range
            } else if (kind == 1) {
                changed = press; // note velocity 1..127
                source = value;
            } else {
                changed = value != previous; // cc, pressure 0..127, pitch bend 0..16383
                source = value;
            }

            if (changed)
            {
                // a fader sends a stream of positions: the latest position wins
                PendingWrite& pending = m_pendingWrites[i];
                pending.absolute = source;
                pending.hasAbsolute = true;

                if (!m_flushTimer->isActive()) {
                    m_flushTimer->start(25);
                }

                if (firedMapping < 0)
                {
                    firedMapping = i;
                    pendingEvent = true;
                    eventDetail = source;
                    eventApplied = false;
                }
            }

            continue;
        }
        else
        {
            fire = edge; // toggle, step up, step down

            if (edge && (mapping.m_mode == ModeStepUp)) {
                delta = 1;
            } else if (edge && (mapping.m_mode == ModeStepDown)) {
                delta = -1;
            }
        }

        if (!fire) {
            continue;
        }

        if ((mapping.m_target != TargetCommand) && (mapping.m_mode != ModeToggle))
        {
            // accumulate rapid wheel movement and held step repeat into one settings write
            m_pendingWrites[i].delta += delta;

            if (!m_flushTimer->isActive()) {
                m_flushTimer->start(25);
            }

            if (firedMapping < 0)
            {
                firedMapping = i;
                pendingEvent = true;
                eventDetail = delta;
                eventApplied = false;
            }
            continue;
        }

        const bool applied = executeMapping(mapping, delta);
        int detail = 0;

        if (mapping.m_target == TargetCommand) {
            detail = 0;
        } else if (mapping.m_mode == ModeRelative) {
            detail = delta;
        } else if (mapping.m_mode == ModeStepUp) {
            detail = 1;
        } else if (mapping.m_mode == ModeStepDown) {
            detail = -1;
        } else if (mapping.m_mode == ModeToggle) {
            detail = m_lastMappingDetail;
        }

        if (m_guiMessageQueue) {
            m_guiMessageQueue->push(MsgFired::create(i, detail, applied));
        }

        if (firedMapping < 0)
        {
            firedMapping = i;
            pendingEvent = false;
            eventDetail = detail;
            eventApplied = applied;
        }
    }

    pushGuiEvent(firstMatching, firedMapping, pendingEvent, eventDetail, eventApplied);
}

void MIDIController::recordEvent(int kind, int channel, int number, int value, const QString& port,
        int mapping, int firedMapping, bool pending, int detail, bool applied)
{
    EventRecord record;
    record.timestampMs = QDateTime::currentMSecsSinceEpoch();
    record.kind = kind;
    record.channel = channel;
    record.number = number;
    record.value = value;
    record.port = port;
    record.mapping = mapping;
    record.firedMapping = firedMapping;
    record.pending = pending;
    record.detail = detail;
    record.applied = applied;

    QMutexLocker locker(&m_eventsMutex);
    m_events.append(record);

    while (m_events.size() > 100) {
        m_events.removeFirst();
    }
}

void MIDIController::markEventApplied(int mapping, bool applied)
{
    QMutexLocker locker(&m_eventsMutex);

    for (EventRecord& record : m_events)
    {
        if (record.pending && (record.firedMapping == mapping))
        {
            record.pending = false;
            record.applied = applied;
        }
    }
}

void MIDIController::clearEvents()
{
    QMutexLocker locker(&m_eventsMutex);
    m_events.clear();
}

// Reads one scalar setting, computes the new value for the mapping and writes it back
// in the same settings round trip (one webapiSettingsGet + one webapiSettingsPutPatch),
// so a fast wheel or fader does not pay for two full settings reads per event.
void MIDIController::flushPendingWrites()
{
    if (m_pendingWrites.isEmpty()) {
        return;
    }

    const QHash<int, PendingWrite> pending = m_pendingWrites;
    m_pendingWrites.clear();

    for (auto it = pending.constBegin(); it != pending.constEnd(); ++it)
    {
        const int index = it.key();
        const PendingWrite& write = it.value();

        if ((index < 0) || (index >= m_settings.m_mappings.size())) {
            continue;
        }
        if (!write.hasAbsolute && (write.delta == 0)) {
            continue;
        }

        const MIDIControllerMapping& mapping = m_settings.m_mappings[index];
        const bool applied = applyMappingSetting(mapping, write.delta, write.absolute, write.hasAbsolute);
        const int detail = write.hasAbsolute ? write.absolute : write.delta;

        markEventApplied(index, applied);

        if (m_guiMessageQueue) {
            m_guiMessageQueue->push(MsgFired::create(index, detail, applied));
        }
    }
}

// Resolves the device set and channel of a mapping: a pinned index wins, otherwise the
// current selection, falling back to the first available device or channel when the
// stored selection no longer exists.
bool MIDIController::resolveMappingTarget(const MIDIControllerMapping& mapping, int& deviceIndex, int& channelIndex) const
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();

    const auto currentDeviceIndex = [&]() -> int {
        int index = m_settings.m_deviceIndex;

        if ((index >= 0) && (index < static_cast<int>(deviceSets.size())) && deviceSets[index] && deviceSets[index]->m_deviceAPI) {
            return index;
        }

        for (std::size_t di = 0; di < deviceSets.size(); di++)
        {
            if (deviceSets[di] && deviceSets[di]->m_deviceAPI) {
                return static_cast<int>(di);
            }
        }
        return -1;
    };

    const auto hasChannel = [&deviceSets](int di, int ci) -> bool {
        return (di >= 0) && (di < static_cast<int>(deviceSets.size())) && deviceSets[di]
            && (ci >= 0) && (ci < deviceSets[di]->getNumberOfChannels()) && deviceSets[di]->getChannelAt(ci);
    };

    if (mapping.m_target == TargetDevice)
    {
        channelIndex = -1;
        deviceIndex = (mapping.m_deviceIndex >= 0) ? mapping.m_deviceIndex : currentDeviceIndex();
        return (deviceIndex >= 0) && (deviceIndex < static_cast<int>(deviceSets.size()))
            && deviceSets[deviceIndex] && deviceSets[deviceIndex]->m_deviceAPI;
    }

    if (mapping.m_target == TargetChannel)
    {
        if (mapping.m_channelIndex >= 0)
        {
            deviceIndex = (mapping.m_deviceIndex >= 0) ? mapping.m_deviceIndex : currentDeviceIndex();
            channelIndex = mapping.m_channelIndex;
            return hasChannel(deviceIndex, channelIndex);
        }

        if (mapping.m_deviceIndex >= 0)
        {
            deviceIndex = mapping.m_deviceIndex;
            channelIndex = m_settings.m_channelIndex;

            if (hasChannel(deviceIndex, channelIndex)) {
                return true;
            }

            if (deviceIndex >= 0 && deviceIndex < static_cast<int>(deviceSets.size()) && deviceSets[deviceIndex])
            {
                for (int ci = 0; ci < deviceSets[deviceIndex]->getNumberOfChannels(); ci++)
                {
                    if (deviceSets[deviceIndex]->getChannelAt(ci)) {
                        channelIndex = ci;
                        return true;
                    }
                }
            }
            return false;
        }

        deviceIndex = m_settings.m_deviceIndex;
        channelIndex = m_settings.m_channelIndex;

        if (hasChannel(deviceIndex, channelIndex)) {
            return true;
        }

        for (std::size_t di = 0; di < deviceSets.size(); di++)
        {
            if (!deviceSets[di]) {
                continue;
            }

            for (int ci = 0; ci < deviceSets[di]->getNumberOfChannels(); ci++)
            {
                if (deviceSets[di]->getChannelAt(ci)) {
                    deviceIndex = static_cast<int>(di);
                    channelIndex = ci;
                    return true;
                }
            }
        }
        return false;
    }

    return false;
}

bool MIDIController::applyMappingSetting(const MIDIControllerMapping& mapping, int delta, int absoluteValue, bool hasAbsolute)
{
    int resolvedDeviceIndex = -1;
    int resolvedChannelIndex = -1;

    if (!resolveMappingTarget(mapping, resolvedDeviceIndex, resolvedChannelIndex)) {
        return false;
    }

    const unsigned int deviceIndex = (unsigned int) resolvedDeviceIndex;
    const unsigned int channelIndex = (unsigned int) resolvedChannelIndex;

    if (mapping.m_target == TargetDevice)
    {
        SWGSDRangel::SWGDeviceSettings response;
        DeviceSet *deviceSet = nullptr;

        if (!ChannelWebAPIUtils::getDeviceSettings(deviceIndex, response, deviceSet) || !deviceSet || !deviceSet->m_deviceAPI) {
            return false;
        }

        QJsonObject *jsonObj = response.asJsonObject();
        double current = 0.0;
        const bool haveCurrent = readNumericSetting(*jsonObj, mapping.m_setting, current);
        double newValue = 0.0;
        QString schemaKey = settingsObjectKey(*jsonObj);

        if (schemaKey.isEmpty())
        {
            const QString hardwareId = deviceSet->m_deviceAPI->getHardwareId();
            const QString deviceId = hardwareId.isEmpty() ? deviceSet->m_deviceAPI->getSamplingDeviceId() : hardwareId;
            if (!deviceId.isEmpty()) {
                schemaKey = QString("%1Settings").arg(deviceId);
            }
        }

        if (!haveCurrent || !computeNewValue(mapping, delta, absoluteValue, hasAbsolute, current, newValue, schemaKey)) {
            delete jsonObj;
            return false;
        }

        const bool written = writeNumericSetting(*jsonObj, mapping.m_setting, newValue);

        if (!written) {
            delete jsonObj;
            return false;
        }

        QStringList keys;
        keys.append(mapping.m_setting);

        // Build the patch request in a fresh response: init() on the populated response would
        // allocate its sub-objects over the existing ones and leak them.
        SWGSDRangel::SWGDeviceSettings patchResponse;
        patchResponse.fromJsonObject(*jsonObj);
        delete jsonObj;

        SWGSDRangel::SWGErrorResponse error;
        error.init(); // the default constructor leaves the message pointer null
        int httpRC = 404;

        if (auto source = deviceSet->m_deviceAPI->getSampleSourceShared()) {
            httpRC = source->webapiSettingsPutPatch(false, keys, patchResponse, *error.getMessage());
        } else if (DeviceSampleSink *sink = deviceSet->m_deviceAPI->getSampleSink()) {
            httpRC = sink->webapiSettingsPutPatch(false, keys, patchResponse, *error.getMessage());
        } else if (DeviceSampleMIMO *mimo = deviceSet->m_deviceAPI->getSampleMIMO()) {
            httpRC = mimo->webapiSettingsPutPatch(false, keys, patchResponse, *error.getMessage());
        }

        return httpRC/100 == 2;
    }

    if (mapping.m_target == TargetChannel)
    {
        SWGSDRangel::SWGChannelSettings response;
        ChannelAPI *channel = nullptr;

        if (!ChannelWebAPIUtils::getChannelSettings(deviceIndex, channelIndex, response, channel) || !channel) {
            return false;
        }

        QJsonObject *jsonObj = response.asJsonObject();
        double current = 0.0;
        const bool haveCurrent = readNumericSetting(*jsonObj, mapping.m_setting, current);
        double newValue = 0.0;
        QString schemaKey = settingsObjectKey(*jsonObj);

        if (schemaKey.isEmpty())
        {
            const QString channelId = channel->getIdentifier();
            if (!channelId.isEmpty()) {
                schemaKey = QString("%1Settings").arg(channelId);
            }
        }

        if (!haveCurrent || !computeNewValue(mapping, delta, absoluteValue, hasAbsolute, current, newValue, schemaKey)) {
            delete jsonObj;
            return false;
        }

        const bool written = writeNumericSetting(*jsonObj, mapping.m_setting, newValue);

        if (!written) {
            delete jsonObj;
            return false;
        }

        QStringList keys;
        keys.append(mapping.m_setting);

        SWGSDRangel::SWGChannelSettings patchResponse;
        patchResponse.fromJsonObject(*jsonObj);
        delete jsonObj;

        QString errorMessage;
        const int httpRC = channel->webapiSettingsPutPatch(false, keys, patchResponse, errorMessage);
        return httpRC/100 == 2;
    }

    return false;
}

// Computes the new value for a mapping from the current one; false when nothing should be written.
bool MIDIController::computeNewValue(const MIDIControllerMapping& mapping, int delta, int absoluteValue, bool hasAbsolute, double current, double& newValue, const QString& schemaKey)
{
    newValue = current;

    switch (mapping.m_mode)
    {
    case ModeToggle:
        newValue = current != 0.0 ? 0.0 : 1.0;
        break;
    case ModeStepUp:
    case ModeStepDown:
    case ModeRelative:
        // delta is a relative step count or a relative wheel delta (negative when stepping down)
        newValue = current + (double) delta * mapping.m_step;
        break;
    case ModeAbsolute:
    {
        if (!hasAbsolute) {
            return false;
        }

        // The control position spans an inner range of its values: a note cannot send velocity
        // zero as a press, everything else starts at zero (pitch bend and program number too).
        double ratio;

        switch (mapping.m_kind)
        {
        case 1: ratio = (absoluteValue - 1) / 126.0; break; // note velocity 1..127
        case 6: ratio = absoluteValue / 16383.0; break;      // pitch bend 0..16383
        default: ratio = absoluteValue / 127.0; break;       // cc, pressure, program number 0..127
        }

        ratio = qBound(0.0, ratio, 1.0);
        newValue = mapping.m_rangeMin + (mapping.m_rangeMax - mapping.m_rangeMin) * ratio;

        // keep a whole-number setting and range whole: the value the user typed is the value written
        const bool integral = (current == std::floor(current))
            && (mapping.m_rangeMin == std::floor(mapping.m_rangeMin))
            && (mapping.m_rangeMax == std::floor(mapping.m_rangeMax));

        if (integral) {
            newValue = std::round(newValue);
        }
        break;
    }
    default:
        return false;
    }

    bool clamped = false;
    newValue = clampToSettingRange(schemaKey, mapping.m_setting, mapping.m_clamp, newValue, clamped);

    if (clamped && (newValue == current)) {
        return false; // already at the boundary: nothing to write
    }

    if (mapping.m_mode == ModeToggle) {
        m_lastMappingDetail = newValue != 0.0 ? 1 : 0;
    }

    return newValue != current;
}

bool MIDIController::executeMapping(const MIDIControllerMapping& mapping, int delta)
{
    m_lastMappingDetail = 0;

    if (mapping.m_target == TargetCommand)
    {
        // Apply any wheel or step burst still pending before a command changes the target
        // selection, so the burst lands on the selection it was made on.
        flushPendingWrites();

        if ((mapping.m_setting == "TargetNext") || (mapping.m_setting == "TargetPrev"))
        {
            const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();
            std::vector<std::pair<int, int>> targets;

            for (size_t deviceIdx = 0; deviceIdx < deviceSets.size(); deviceIdx++)
            {
                DeviceSet *deviceSet = deviceSets[deviceIdx];
                if (!deviceSet) {
                    continue;
                }
                for (int channelIdx = 0; channelIdx < deviceSet->getNumberOfChannels(); channelIdx++)
                {
                    if (deviceSet->getChannelAt(channelIdx)) {
                        targets.push_back({static_cast<int>(deviceIdx), channelIdx});
                    }
                }
            }

            if (targets.size() < 2)
            {
                qDebug("MIDIController::executeMapping: target cycling needs at least two channels");
                return false;
            }

            int current = -1;
            for (size_t i = 0; i < targets.size(); i++)
            {
                if ((targets[i].first == m_settings.m_deviceIndex) && (targets[i].second == m_settings.m_channelIndex))
                {
                    current = static_cast<int>(i);
                    break;
                }
            }

            const bool forward = mapping.m_setting == "TargetNext";
            int next;
            if (current < 0) {
                next = forward ? 0 : static_cast<int>(targets.size()) - 1;
            } else {
                const int direction = forward ? 1 : -1;
                next = (current + direction + static_cast<int>(targets.size())) % static_cast<int>(targets.size());
            }

            if ((targets[next].first != m_settings.m_deviceIndex) || (targets[next].second != m_settings.m_channelIndex))
            {
                m_settings.m_deviceIndex = targets[next].first;
                m_settings.m_channelIndex = targets[next].second;
                qDebug("MIDIController::executeMapping: target now %d:%d", m_settings.m_deviceIndex, m_settings.m_channelIndex);
                if (m_guiMessageQueue) {
                    m_guiMessageQueue->push(MsgConfigureMIDIController::create(
                        m_settings, QStringList{"deviceIndex", "channelIndex"}, false));
                }
                return true;
            }

            return false;
        }

        if (mapping.m_setting == "DeviceRunStop")
        {
            int resolved = -1;
            const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();
            const int stored = m_settings.m_deviceIndex;

            if ((stored >= 0) && (stored < static_cast<int>(deviceSets.size())) && deviceSets[stored] && deviceSets[stored]->m_deviceAPI) {
                resolved = stored;
            } else {
                for (std::size_t di = 0; di < deviceSets.size(); di++) {
                    if (deviceSets[di] && deviceSets[di]->m_deviceAPI) { resolved = static_cast<int>(di); break; }
                }
            }

            if (resolved < 0) {
                return false;
            }

            const unsigned int deviceIndex = (unsigned int) resolved;
            DeviceAPI *device = MainCore::instance()->getDevice(deviceIndex);
            if (!device) {
                return false;
            }

            if (device->state() == DeviceAPI::StRunning) {
                return ChannelWebAPIUtils::stop(deviceIndex);
            }
            return ChannelWebAPIUtils::run(deviceIndex);
        }

        qDebug("MIDIController::executeMapping: unknown command '%s'", qPrintable(mapping.m_setting));
        return false;
    }

    if ((mapping.m_target != TargetDevice) && (mapping.m_target != TargetChannel)) {
        return false;
    }
    if (mapping.m_setting.isEmpty()) {
        return false;
    }

    return applyMappingSetting(mapping, delta, 0, false);
}

bool MIDIController::handleMessage(const Message& cmd)
{
	if (MsgConfigureMIDIController::match(cmd))
	{
        const MsgConfigureMIDIController& cfg = static_cast<const MsgConfigureMIDIController&>(cmd);
        qDebug() << "MIDIController::handleMessage: MsgConfigureMIDIController";
        applySettings(cfg.getSettings(), cfg.getSettingsKeys(), cfg.getForce());

		return true;
	}
    else if (MsgStartStop::match(cmd))
    {
        const MsgStartStop& cfg = static_cast<const MsgStartStop&>(cmd);
        qDebug() << "MIDIController::handleMessage: MsgStartStop: start:" << cfg.getStartStop();

        if (cfg.getStartStop()) {
            start();
        } else {
            stop();
        }

        return true;
    }
    else if (MsgLearn::match(cmd))
    {
        const MsgLearn& learn = static_cast<const MsgLearn&>(cmd);

        if (getState() != StRunning)
        {
            qDebug() << "MIDIController::handleMessage: MsgLearn ignored, controller is stopped: mapping:" << learn.getMapping();
            return true;
        }

        const int mapping = learn.getMapping();

        if (mapping == LearnDialogMapping)
        {
            m_learningMapping = LearnDialogMapping;
            qDebug() << "MIDIController::handleMessage: MsgLearn: dialog mapping";
            return true;
        }
        if (mapping < 0)
        {
            m_learningMapping = -1; // disarm only: the mappings are untouched
            qDebug() << "MIDIController::handleMessage: MsgLearn: cancelled";
            return true;
        }
        if (mapping >= m_settings.m_mappings.size())
        {
            qDebug() << "MIDIController::handleMessage: MsgLearn ignored, mapping out of range:" << mapping;
            return true;
        }

        m_learningMapping = mapping;
        qDebug() << "MIDIController::handleMessage: MsgLearn: mapping:" << m_learningMapping;
        return true;
    }
    else if (MsgClearBinding::match(cmd))
    {
        const MsgClearBinding& clear = static_cast<const MsgClearBinding&>(cmd);
        const int mapping = clear.getMapping();
        qDebug() << "MIDIController::handleMessage: MsgClearBinding: mapping:" << mapping;

        if ((mapping >= 0) && (mapping < m_settings.m_mappings.size()))
        {
            m_settings.m_mappings[mapping].m_kind = 0;

            if (m_learningMapping == mapping)
            {
                m_learningMapping = -1; // stay consistent with the GUI, which cancels its learning state
            }

            if (m_guiMessageQueue)
            {
                m_guiMessageQueue->push(MsgLearned::create(mapping, 0, 0, 0));
            }
        }

        return true;
    }
    else if (MsgMidiEvent::match(cmd))
    {
        const MsgMidiEvent& event = static_cast<const MsgMidiEvent&>(cmd);
        handleMidiEvent(event.getKind(), event.getChannel(), event.getNumber(), event.getValue(),
            event.getPortIndex(), event.getPortName());
        return true;
    }
	else
	{
		return false;
	}
}

QByteArray MIDIController::serialize() const
{
    return m_settings.serialize();
}

bool MIDIController::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data))
    {
        MsgConfigureMIDIController *msg = MsgConfigureMIDIController::create(m_settings, QList<QString>(), true);
        m_inputMessageQueue.push(msg);
        return true;
    }
    else
    {
        m_settings.resetToDefaults();
        MsgConfigureMIDIController *msg = MsgConfigureMIDIController::create(m_settings, QList<QString>(), true);
        m_inputMessageQueue.push(msg);
        return false;
    }
}

void MIDIController::applySettings(const MIDIControllerSettings& settings, const QList<QString>& settingsKeys, bool force)
{
    qDebug() << "MIDIController::applySettings:" << settings.getDebugString(settingsKeys, force) << " force: " << force;

    if (settings.m_useReverseAPI)
    {
        const bool fullUpdate = (settingsKeys.contains("useReverseAPI") && settings.m_useReverseAPI)
            || settingsKeys.contains("reverseAPIAddress")
            || settingsKeys.contains("reverseAPIPort")
            || settingsKeys.contains("reverseAPIFeatureSetIndex")
            || settingsKeys.contains("reverseAPIFeatureIndex");
        webapiReverseSendSettings(settingsKeys, settings, fullUpdate || force);
    }

    const QStringList oldPorts = m_settings.m_midiPorts;
    const bool mappingsChanged = force || settingsKeys.contains("mappings");
    const bool targetChanged = mappingsChanged || settingsKeys.contains("deviceIndex")
        || settingsKeys.contains("channelIndex") || settingsKeys.contains("relativeFormat");

    if (mappingsChanged && !settingsKeys.isEmpty())
    {
        // the mapping indices changed: an armed learn would otherwise capture into another row
        m_learningMapping = -1;
    }

    if (force || settingsKeys.contains("mappings"))
    {
        // the listed events hold mapping indices: the GUI list is cleared on the same condition
        clearEvents();
    }

    if (targetChanged)
    {
        // pending writes were aimed at the previous mappings or selection
        m_pendingWrites.clear();

        if (m_flushTimer) {
            m_flushTimer->stop();
        }
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }

    if ((m_state == StRunning) && (m_settings.m_midiPorts != oldPorts))
    {
        qDebug("MIDIController::applySettings: MIDI inputs changed while running, reopening");

        if (!openMidiPorts())
        {
            m_errorMessage = m_portError.isEmpty() ? QString("No MIDI input port available") : m_portError;
            setState(StError);
        }
    }
}

void MIDIController::webapiReverseSendSettings(const QList<QString>& featureSettingsKeys, const MIDIControllerSettings& settings, bool force)
{
    SWGSDRangel::SWGFeatureSettings *swgFeatureSettings = new SWGSDRangel::SWGFeatureSettings();
    swgFeatureSettings->setFeatureType(new QString(m_featureId));
    swgFeatureSettings->setMidiControllerSettings(new SWGSDRangel::SWGMIDIControllerSettings());
    SWGSDRangel::SWGMIDIControllerSettings *swgSettings = swgFeatureSettings->getMidiControllerSettings();
    swgSettings->init();

    if (featureSettingsKeys.contains("title") || force) {
        swgSettings->setTitle(new QString(settings.m_title));
    }
    if (featureSettingsKeys.contains("rgbColor") || force) {
        swgSettings->setRgbColor(settings.m_rgbColor);
    }
    if (featureSettingsKeys.contains("midiPorts") || force) {
        QList<QString*> *ports = new QList<QString*>();
        for (const QString& port : settings.m_midiPorts) {
            ports->append(new QString(port));
        }
        swgSettings->setMidiPorts(ports);
    }
    if (featureSettingsKeys.contains("deviceIndex") || force) {
        swgSettings->setDeviceIndex(settings.m_deviceIndex);
    }
    if (featureSettingsKeys.contains("channelIndex") || force) {
        swgSettings->setChannelIndex(settings.m_channelIndex);
    }
    if (featureSettingsKeys.contains("relativeFormat") || force) {
        swgSettings->setRelativeFormat(settings.m_relativeFormat);
    }
    if (featureSettingsKeys.contains("mappings") || force) {
        formatMidiMappings(swgSettings, settings.m_mappings);
    }

    const QString featureSettingsURL = QString("http://%1:%2/sdrangel/featureset/%3/feature/%4/settings")
            .arg(settings.m_reverseAPIAddress)
            .arg(settings.m_reverseAPIPort)
            .arg(settings.m_reverseAPIFeatureSetIndex)
            .arg(settings.m_reverseAPIFeatureIndex);
    m_networkRequest.setUrl(QUrl(featureSettingsURL));
    m_networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QBuffer *buffer = new QBuffer();
    buffer->open(QBuffer::ReadWrite);
    buffer->write(swgFeatureSettings->asJson().toUtf8());
    buffer->seek(0);

    QNetworkReply *reply = m_networkManager->sendCustomRequest(m_networkRequest, "PATCH", buffer);
    buffer->setParent(reply);

    delete swgFeatureSettings;
}

void MIDIController::networkManagerFinished(QNetworkReply *reply)
{
    const QNetworkReply::NetworkError replyError = reply->error();

    if (replyError)
    {
        qWarning() << "MIDIController::networkManagerFinished:"
                << " error(" << (int) replyError << "):"
                << replyError << ":" << reply->errorString();
    }
    else
    {
        const QString answer = reply->readAll();
        qDebug("MIDIController::networkManagerFinished: reply:\n%s", answer.toStdString().c_str());
    }
}

int MIDIController::webapiRun(bool run,
        SWGSDRangel::SWGDeviceState& response,
        QString& errorMessage)
{
    (void) errorMessage;
    getFeatureStateStr(*response.getState());
    MsgStartStop *msg = MsgStartStop::create(run);
    getInputMessageQueue()->push(msg);
    return 202;
}

int MIDIController::webapiReportGet(
        SWGSDRangel::SWGFeatureReport& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setMidiControllerReport(new SWGSDRangel::SWGMIDIControllerReport());
    response.getMidiControllerReport()->init();
    webapiFormatFeatureReport(response);
    return 200;
}

void MIDIController::webapiFormatFeatureReport(SWGSDRangel::SWGFeatureReport& response)
{
    SWGSDRangel::SWGMIDIControllerReport *report = response.getMidiControllerReport();
    report->setRunningState(getState());

    QList<QString*> *openedPorts = report->getOpenedPorts();
    for (const QString& port : m_openedPorts) {
        openedPorts->append(new QString(port));
    }

    QMutexLocker locker(&m_eventsMutex);
    QList<SWGSDRangel::SWGMIDIControllerEvent*> *events = report->getEvents();

    for (const EventRecord& record : m_events)
    {
        SWGSDRangel::SWGMIDIControllerEvent *event = new SWGSDRangel::SWGMIDIControllerEvent();
        event->setTimestampMs(record.timestampMs);
        event->setKind(record.kind);
        event->setChannel(record.channel);
        event->setNumber(record.number);
        event->setValue(record.value);
        event->setInput(new QString(record.port));
        event->setMapping(record.mapping);
        event->setFiredMapping(record.firedMapping);
        event->setPending(record.pending);
        event->setDetail(record.detail);
        event->setApplied(record.applied);
        events->append(event);
    }
}

int MIDIController::webapiSettingsGet(
        SWGSDRangel::SWGFeatureSettings& response,
        QString& errorMessage)
{
    (void) errorMessage;
    response.setMidiControllerSettings(new SWGSDRangel::SWGMIDIControllerSettings());
    response.getMidiControllerSettings()->init();
    webapiFormatFeatureSettings(response, m_settings);
    return 200;
}

int MIDIController::webapiSettingsPutPatch(
        bool force,
        const QStringList& featureSettingsKeys,
        SWGSDRangel::SWGFeatureSettings& response,
        QString& errorMessage)
{
    SWGSDRangel::SWGMIDIControllerSettings *swgSettings = response.getMidiControllerSettings();

    if (!swgSettings)
    {
        errorMessage = "No MIDIControllerSettings in the request";
        return 400;
    }

    if (featureSettingsKeys.contains("mappings") && swgSettings->getMappings())
    {
        for (auto *swgMapping : *swgSettings->getMappings())
        {
            if (!swgMapping) {
                continue;
            }

            if ((swgMapping->getKind() < 0) || (swgMapping->getKind() > 6)
                || (swgMapping->getChannel() < 0) || (swgMapping->getChannel() > 16)
                || (swgMapping->getNumber() < 0) || (swgMapping->getNumber() > 127)
                || (swgMapping->getTarget() < 0) || (swgMapping->getTarget() > 2)
                || (swgMapping->getMode() < 0) || (swgMapping->getMode() > 4)
                || (swgMapping->getEvent() < 0) || (swgMapping->getEvent() > 1)
                || (swgMapping->getStep() < 0.0))
            {
                errorMessage = "mapping fields out of range";
                return 400;
            }
        }
    }

    MIDIControllerSettings settings = m_settings;
    webapiUpdateFeatureSettings(settings, featureSettingsKeys, response);

    MsgConfigureMIDIController *msg = MsgConfigureMIDIController::create(settings, featureSettingsKeys, force);
    m_inputMessageQueue.push(msg);

    qDebug("MIDIController::webapiSettingsPutPatch: forward to GUI: %p", m_guiMessageQueue);
    if (m_guiMessageQueue)
    {
        MsgConfigureMIDIController *msgToGUI = MsgConfigureMIDIController::create(settings, featureSettingsKeys, force);
        m_guiMessageQueue->push(msgToGUI);
    }

    webapiFormatFeatureSettings(response, settings);

    return 200;
}

void MIDIController::webapiFormatFeatureSettings(
        SWGSDRangel::SWGFeatureSettings& response,
        const MIDIControllerSettings& settings)
{
    SWGSDRangel::SWGMIDIControllerSettings *swgSettings = response.getMidiControllerSettings();

    if (swgSettings->getTitle()) {
        *swgSettings->getTitle() = settings.m_title;
    } else {
        swgSettings->setTitle(new QString(settings.m_title));
    }

    swgSettings->setRgbColor(settings.m_rgbColor);
    swgSettings->setUseReverseApi(settings.m_useReverseAPI ? 1 : 0);

    if (swgSettings->getReverseApiAddress()) {
        *swgSettings->getReverseApiAddress() = settings.m_reverseAPIAddress;
    } else {
        swgSettings->setReverseApiAddress(new QString(settings.m_reverseAPIAddress));
    }

    swgSettings->setReverseApiPort(settings.m_reverseAPIPort);
    swgSettings->setReverseApiFeatureSetIndex(settings.m_reverseAPIFeatureSetIndex);
    swgSettings->setReverseApiFeatureIndex(settings.m_reverseAPIFeatureIndex);

    if (settings.m_rollupState)
    {
        if (swgSettings->getRollupState())
        {
            settings.m_rollupState->formatTo(swgSettings->getRollupState());
        }
        else
        {
            SWGSDRangel::SWGRollupState *swgRollupState = new SWGSDRangel::SWGRollupState();
            settings.m_rollupState->formatTo(swgRollupState);
            swgSettings->setRollupState(swgRollupState);
        }
    }

    QList<QString*> *ports = swgSettings->getMidiPorts();

    if (!ports)
    {
        ports = new QList<QString*>();
        swgSettings->setMidiPorts(ports);
    }
    else
    {
        for (auto *port : *ports) {
            delete port;
        }
        ports->clear();
    }

    for (const QString& port : settings.m_midiPorts) {
        ports->append(new QString(port));
    }

    swgSettings->setDeviceIndex(settings.m_deviceIndex);
    swgSettings->setChannelIndex(settings.m_channelIndex);
    swgSettings->setRelativeFormat(settings.m_relativeFormat);
    formatMidiMappings(swgSettings, settings.m_mappings);
}

void MIDIController::webapiUpdateFeatureSettings(
        MIDIControllerSettings& settings,
        const QStringList& featureSettingsKeys,
        SWGSDRangel::SWGFeatureSettings& response)
{
    SWGSDRangel::SWGMIDIControllerSettings *swgSettings = response.getMidiControllerSettings();

    if (featureSettingsKeys.contains("title") && swgSettings->getTitle()) {
        settings.m_title = *swgSettings->getTitle();
    }
    if (featureSettingsKeys.contains("rgbColor")) {
        settings.m_rgbColor = swgSettings->getRgbColor();
    }
    if (featureSettingsKeys.contains("useReverseAPI")) {
        settings.m_useReverseAPI = swgSettings->getUseReverseApi() != 0;
    }
    if (featureSettingsKeys.contains("reverseAPIAddress") && swgSettings->getReverseApiAddress()) {
        settings.m_reverseAPIAddress = *swgSettings->getReverseApiAddress();
    }
    if (featureSettingsKeys.contains("reverseAPIPort")) {
        settings.m_reverseAPIPort = swgSettings->getReverseApiPort();
    }
    if (featureSettingsKeys.contains("reverseAPIFeatureSetIndex")) {
        settings.m_reverseAPIFeatureSetIndex = swgSettings->getReverseApiFeatureSetIndex();
    }
    if (featureSettingsKeys.contains("reverseAPIFeatureIndex")) {
        settings.m_reverseAPIFeatureIndex = swgSettings->getReverseApiFeatureIndex();
    }
    if (settings.m_rollupState && featureSettingsKeys.contains("rollupState")) {
        settings.m_rollupState->updateFrom(featureSettingsKeys, swgSettings->getRollupState());
    }
    if (featureSettingsKeys.contains("midiPorts") && swgSettings->getMidiPorts())
    {
        settings.m_midiPorts.clear();

        for (auto *port : *swgSettings->getMidiPorts())
        {
            if (port && !port->isEmpty()) {
                settings.m_midiPorts.append(*port);
            }
        }
    }
    if (featureSettingsKeys.contains("deviceIndex")) {
        settings.m_deviceIndex = swgSettings->getDeviceIndex();
    }
    if (featureSettingsKeys.contains("channelIndex")) {
        settings.m_channelIndex = swgSettings->getChannelIndex();
    }
    if (featureSettingsKeys.contains("relativeFormat")) {
        settings.m_relativeFormat = swgSettings->getRelativeFormat();
    }
    if (featureSettingsKeys.contains("mappings"))
    {
        settings.m_mappings.clear();
        QList<SWGSDRangel::SWGMIDIControllerMapping*> *mappings = swgSettings->getMappings();

        if (mappings)
        {
            for (auto *swgMapping : *mappings)
            {
                if (!swgMapping) {
                    continue;
                }

                MIDIControllerMapping mapping;
                mapping.m_kind = swgMapping->getKind();
                mapping.m_channel = swgMapping->getChannel();
                mapping.m_number = swgMapping->getNumber();
                mapping.m_target = swgMapping->getTarget();
                mapping.m_deviceIndex = swgMapping->getDeviceIndex();
                mapping.m_channelIndex = swgMapping->getChannelIndex();
                mapping.m_setting = swgMapping->getSetting() ? *swgMapping->getSetting() : QString();
                mapping.m_mode = swgMapping->getMode();
                mapping.m_event = swgMapping->getEvent();
                mapping.m_step = swgMapping->getStep();
                mapping.m_clamp = swgMapping->isClamp();
                mapping.m_rangeMin = swgMapping->getRangeMin();
                mapping.m_rangeMax = swgMapping->getRangeMax();
                settings.m_mappings.append(mapping);
            }
        }
    }
}
