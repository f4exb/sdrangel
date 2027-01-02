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

#include <cmath>
#include <string>
#include <vector>

#include <QBrush>
#include <QColor>
#include <QComboBox>
#include <QCompleter>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QDialogButtonBox>
#include <QEvent>
#include <QHash>
#include <QHeaderView>
#include <QJsonObject>
#include <QJsonValue>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QSet>
#include <QLineEdit>
#include <QMenu>
#include <QPoint>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStringListModel>
#include <QTableWidget>
#include <QTextStream>
#include <QTime>
#include <QTimer>
#include <QToolButton>

#include <rtmidi/RtMidi.h>

#include "SWGChannelSettings.h"
#include "SWGDeviceSettings.h"

#include "channel/channelapi.h"
#include "channel/channelwebapiutils.h"
#include "device/deviceapi.h"
#include "device/deviceset.h"
#include "feature/featureuiset.h"
#include "gui/buttonswitch.h"
#include "gui/rollupcontents.h"
#include "maincore.h"

#include "midicontroller.h"
#include "midicontrollergui.h"
#include "ui_midicontrollerdialog.h"
#include "ui_midicontrollergui.h"
#include "ui_midicontrollermappingdialog.h"

namespace
{

enum Column
{
    ColControl,
    ColTarget,
    ColSetting,
    ColMode,
    ColStep
};

// The setting keys known to the SDRangel WebAPI, collected once from the bundled swagger
// schemas (Qt resource :/webapi/doc/swagger/include, linked through sdrbase's webapi.qrc).
// Each schema lists its settings properties four spaces deep. An empty list when the
// resources are missing lets the dialog fall back to free typing.
QStringList webapiSchemaSettingKeys()
{
    static const QStringList keys = []() {
        QSet<QString> unique;
        const QRegularExpression fieldRe(QStringLiteral("^ {4}([A-Za-z_][A-Za-z0-9_]*):"));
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

            while (!(line = in.readLine()).isNull())
            {
                const QRegularExpressionMatch match = fieldRe.match(line);

                if (match.hasMatch()) {
                    unique.insert(match.captured(1));
                }
            }
        }

        QStringList list = unique.values();
        list.sort();
        return list;
    }();

    return keys;
}

// Descriptions of the settings keys in the bundled WebAPI schema, per settings class
// (e.g. KiwiSDRSettings, AMDemodSettings) and globally as a fallback for shared keys.
// Multi-line YAML block descriptions (description: > / |) are folded into one string.
struct SettingDescriptions
{
    QHash<QString, QString> byKey;
    QHash<QString, QHash<QString, QString>> bySchema;
};

QString unquoteYamlDescription(const QString& text)
{
    QString value = text.trimmed();

    if ((value.size() >= 2)
        && ((value.startsWith('"') && value.endsWith('"'))
            || (value.startsWith('\'') && value.endsWith('\''))))
    {
        value = value.mid(1, value.size() - 2);
    }

    return value.trimmed();
}

const SettingDescriptions& webapiSchemaDescriptions()
{
    static const SettingDescriptions descriptions = []() {
        SettingDescriptions result;
        const QRegularExpression schemaRe(QStringLiteral("^([A-Za-z_][A-Za-z0-9_]*):"));
        const QRegularExpression fieldRe(QStringLiteral("^ {4}([A-Za-z_][A-Za-z0-9_]*):"));
        const QRegularExpression descriptionRe(QStringLiteral("^( +)description:[ ]*(.*)$"));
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
            QString field;
            bool inBlock = false;
            int blockIndent = 0;
            QStringList blockLines;

            const auto store = [&result](const QString& schemaName, const QString& fieldName, const QString& text) {
                const QString value = unquoteYamlDescription(text);

                if (value.isEmpty() || schemaName.isEmpty() || fieldName.isEmpty()) {
                    return;
                }

                QHash<QString, QString>& schemaMap = result.bySchema[schemaName.toLower()];

                if (!schemaMap.contains(fieldName)) {
                    schemaMap.insert(fieldName, value);
                }
                if (!result.byKey.contains(fieldName)) {
                    result.byKey.insert(fieldName, value);
                }
            };

            while (!(line = in.readLine()).isNull())
            {
                if (inBlock)
                {
                    if (line.trimmed().isEmpty()) {
                        continue;
                    }

                    const int indent = line.size() - line.trimmed().size();

                    if (indent > blockIndent) {
                        blockLines.append(line.trimmed());
                        continue;
                    }

                    store(schema, field, blockLines.join(" "));
                    blockLines.clear();
                    inBlock = false;
                }

                const QRegularExpressionMatch schemaMatch = schemaRe.match(line);

                if (schemaMatch.hasMatch())
                {
                    schema = schemaMatch.captured(1);
                    field.clear();
                    continue;
                }

                const QRegularExpressionMatch fieldMatch = fieldRe.match(line);

                if (fieldMatch.hasMatch())
                {
                    field = fieldMatch.captured(1);
                    continue;
                }

                if (field.isEmpty()) {
                    continue;
                }

                const QRegularExpressionMatch description = descriptionRe.match(line);

                if (description.hasMatch())
                {
                    const QString value = description.captured(2).trimmed();

                    if (value.startsWith('>') || value.startsWith('|'))
                    {
                        inBlock = true;
                        blockIndent = description.captured(1).length();
                        blockLines.clear();
                    }
                    else
                    {
                        store(schema, field, value);
                    }
                }
            }

            if (inBlock) {
                store(schema, field, blockLines.join(" "));
            }
        }

        return result;
    }();

    return descriptions;
}

QString settingDescription(const QString& key)
{
    return webapiSchemaDescriptions().byKey.value(key);
}

QString settingDescription(const QString& schemaKey, const QString& key)
{
    if (!schemaKey.isEmpty())
    {
        const SettingDescriptions& descriptions = webapiSchemaDescriptions();
        const auto schemaIt = descriptions.bySchema.constFind(schemaKey.toLower());

        if (schemaIt != descriptions.bySchema.constEnd())
        {
            const auto fieldIt = schemaIt->constFind(key);

            if (fieldIt != schemaIt->constEnd()) {
                return *fieldIt;
            }
        }
    }

    return settingDescription(key);
}

QString shortenedDescription(const QString& description, int maxLength = 60)
{
    if (description.size() <= maxLength) {
        return description;
    }

    return description.left(maxLength - 1) + QStringLiteral("\u2026");
}

QString deviceName(const std::vector<DeviceSet*>& deviceSets, int deviceIndex)
{
    if ((deviceIndex >= 0) && (deviceIndex < static_cast<int>(deviceSets.size())))
    {
        DeviceSet *deviceSet = deviceSets[deviceIndex];

        if (deviceSet && deviceSet->m_deviceAPI)
        {
            const QString hardwareId = deviceSet->m_deviceAPI->getHardwareId();
            return hardwareId.isEmpty() ? deviceSet->m_deviceAPI->getSamplingDeviceId() : hardwareId;
        }
    }

    return QString();
}

QString deviceSchemaKey(const std::vector<DeviceSet*>& deviceSets, int deviceIndex)
{
    const QString name = deviceName(deviceSets, deviceIndex);
    return name.isEmpty() ? QString() : QString("%1Settings").arg(name);
}

QString deviceContextText(const std::vector<DeviceSet*>& deviceSets, int deviceIndex)
{
    const QString name = deviceName(deviceSets, deviceIndex);

    if (!name.isEmpty()) {
        return QString(QCoreApplication::translate("MIDIController", "%1 device")).arg(name);
    }

    return (deviceIndex >= 0)
        ? QString(QCoreApplication::translate("MIDIController", "device R%1")).arg(deviceIndex)
        : QString(QCoreApplication::translate("MIDIController", "device"));
}

QString channelIdentifier(const std::vector<DeviceSet*>& deviceSets, int deviceIndex, int channelIndex)
{
    if ((deviceIndex >= 0) && (deviceIndex < static_cast<int>(deviceSets.size())) && (channelIndex >= 0))
    {
        DeviceSet *deviceSet = deviceSets[deviceIndex];

        if (deviceSet)
        {
            ChannelAPI *channel = deviceSet->getChannelAt(channelIndex);

            if (channel) {
                return channel->getIdentifier();
            }
        }
    }

    return QString();
}

QString channelSchemaKey(const std::vector<DeviceSet*>& deviceSets, int deviceIndex, int channelIndex)
{
    const QString name = channelIdentifier(deviceSets, deviceIndex, channelIndex);
    return name.isEmpty() ? QString() : QString("%1Settings").arg(name);
}

QString channelContextText(const std::vector<DeviceSet*>& deviceSets, int deviceIndex, int channelIndex)
{
    const QString name = channelIdentifier(deviceSets, deviceIndex, channelIndex);

    if (!name.isEmpty()) {
        return QString(QCoreApplication::translate("MIDIController", "%1 channel")).arg(name);
    }

    return QString(QCoreApplication::translate("MIDIController", "channel R%1:%2")).arg(deviceIndex).arg(channelIndex);
}

int currentDeviceIndex(const MIDIControllerSettings& settings)
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();
    const int stored = settings.m_deviceIndex;

    if ((stored >= 0) && (stored < static_cast<int>(deviceSets.size())) && deviceSets[stored] && deviceSets[stored]->m_deviceAPI) {
        return stored;
    }

    for (std::size_t di = 0; di < deviceSets.size(); di++) {
        if (deviceSets[di] && deviceSets[di]->m_deviceAPI) {
            return static_cast<int>(di);
        }
    }
    return -1;
}

int resolvedChannelInDevice(const std::vector<DeviceSet*>& deviceSets, int deviceIndex, int preferred)
{
    if ((deviceIndex < 0) || (deviceIndex >= static_cast<int>(deviceSets.size())) || !deviceSets[deviceIndex]) {
        return preferred;
    }

    DeviceSet *deviceSet = deviceSets[deviceIndex];

    if ((preferred >= 0) && (preferred < deviceSet->getNumberOfChannels()) && deviceSet->getChannelAt(preferred)) {
        return preferred;
    }

    for (int ci = 0; ci < deviceSet->getNumberOfChannels(); ci++) {
        if (deviceSet->getChannelAt(ci)) {
            return ci;
        }
    }
    return preferred;
}

QPoint currentChannelPoint(const MIDIControllerSettings& settings)
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();
    const int deviceIndex = settings.m_deviceIndex;
    const int channelIndex = settings.m_channelIndex;

    if ((deviceIndex >= 0) && (deviceIndex < static_cast<int>(deviceSets.size())) && deviceSets[deviceIndex]
        && (channelIndex >= 0) && (channelIndex < deviceSets[deviceIndex]->getNumberOfChannels())
        && deviceSets[deviceIndex]->getChannelAt(channelIndex))
    {
        return QPoint(deviceIndex, channelIndex);
    }

    for (std::size_t di = 0; di < deviceSets.size(); di++)
    {
        if (!deviceSets[di]) {
            continue;
        }

        for (int ci = 0; ci < deviceSets[di]->getNumberOfChannels(); ci++)
        {
            if (deviceSets[di]->getChannelAt(ci)) {
                return QPoint(static_cast<int>(di), ci);
            }
        }
    }
    return QPoint(-1, -1);
}

QPoint mappingChannelPoint(const MIDIControllerSettings& settings, const MIDIControllerMapping& mapping)
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();

    if (mapping.m_channelIndex >= 0)
    {
        const int deviceIndex = (mapping.m_deviceIndex >= 0) ? mapping.m_deviceIndex : currentDeviceIndex(settings);
        return QPoint(deviceIndex, mapping.m_channelIndex);
    }

    if (mapping.m_deviceIndex >= 0) {
        return QPoint(mapping.m_deviceIndex,
            resolvedChannelInDevice(deviceSets, mapping.m_deviceIndex, settings.m_channelIndex));
    }

    return currentChannelPoint(settings);
}

// "R<i> <device name>" and "R<i>:<j> <channel name>" for the target lists; the name is omitted when the target is absent.
QString deviceTargetLabel(const std::vector<DeviceSet*>& deviceSets, int deviceIndex)
{
    const QString name = deviceName(deviceSets, deviceIndex);

    if (!name.isEmpty()) {
        return QString(QCoreApplication::translate("MIDIController", "R%1 %2")).arg(deviceIndex).arg(name);
    }

    return QString(QCoreApplication::translate("MIDIController", "R%1")).arg(deviceIndex);
}

QString channelTargetLabel(const std::vector<DeviceSet*>& deviceSets, int deviceIndex, int channelIndex)
{
    const QString name = channelIdentifier(deviceSets, deviceIndex, channelIndex);

    if (!name.isEmpty()) {
        return QString(QCoreApplication::translate("MIDIController", "R%1:%2 %3")).arg(deviceIndex).arg(channelIndex).arg(name);
    }

    return QString(QCoreApplication::translate("MIDIController", "R%1:%2")).arg(deviceIndex).arg(channelIndex);
}

QString mappingTargetContext(const MIDIControllerSettings& settings, const MIDIControllerMapping& mapping, QString* schemaKey)
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();

    if (mapping.m_target == TargetChannel)
    {
        const QPoint channel = mappingChannelPoint(settings, mapping);

        if (schemaKey) {
            *schemaKey = channelSchemaKey(deviceSets, channel.x(), channel.y());
        }
        return channelContextText(deviceSets, channel.x(), channel.y());
    }

    if (mapping.m_target == TargetDevice)
    {
        const int deviceIndex = (mapping.m_deviceIndex >= 0) ? mapping.m_deviceIndex : currentDeviceIndex(settings);

        if (schemaKey) {
            *schemaKey = deviceSchemaKey(deviceSets, deviceIndex);
        }
        return deviceContextText(deviceSets, deviceIndex);
    }

    if (schemaKey) {
        schemaKey->clear();
    }
    return QString();
}

// "key = value" or "key — description (context) = value" as shown in the Setting list.
QString settingEntry(const QString& key, const QString& value, const QString& context, const QString& schemaKey)
{
    const QString description = settingDescription(schemaKey, key);
    QString annotation = shortenedDescription(description);

    if (!context.isEmpty()) {
        annotation += annotation.isEmpty() ? context : QString(" (%1)").arg(context);
    }

    if (annotation.isEmpty()) {
        return QString(QCoreApplication::translate("MIDIController", "%1 = %2")).arg(key).arg(value);
    }

    return QString(QCoreApplication::translate("MIDIController", "%1 \u2014 %2 = %3")).arg(key).arg(annotation).arg(value);
}

// A table that fits a small screen: it shrinks, scrolls and does not need much height.
void styleTable(QTableWidget *table)
{
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(26);
    table->horizontalHeader()->setFixedHeight(26);
    table->horizontalHeader()->setStretchLastSection(false);
    table->setMinimumWidth(0);
}

QTableWidgetItem *textItem(const QString& text, const QString& tip)
{
    QTableWidgetItem *item = new QTableWidgetItem(text);

    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    if (!tip.isEmpty()) {
        item->setToolTip(tip);
    }
    return item;
}

// The MIDI inputs on this machine, read with a throwaway RtMidiIn on the calling (GUI) thread.
QStringList midiInputPorts()
{
    QStringList ports;

    try
    {
        RtMidiIn midiin;
        const unsigned int count = midiin.getPortCount();

        for (unsigned int i = 0; i < count; i++) {
            ports.append(QString::fromStdString(midiin.getPortName(i)));
        }
    }
    catch (const RtMidiError&)
    {
        // no MIDI input available on this machine
    }

    return ports;
}

void collectScalarSettings(const QJsonObject& json, QStringList& entries, const QString& context, QString* schemaKey)
{
    for (QJsonObject::const_iterator it = json.begin(); it != json.end(); ++it)
    {
        if (!it.value().isObject()) {
            continue;
        }

        const QJsonObject subObject = it.value().toObject();
        bool hasScalar = false;

        for (QJsonObject::const_iterator sub = subObject.begin(); sub != subObject.end(); ++sub)
        {
            if (sub.value().isDouble()) {
                entries.append(settingEntry(sub.key(), QString::number(sub.value().toDouble(), 'g', 15), context, it.key()));
                hasScalar = true;
            } else if (sub.value().isBool()) {
                entries.append(settingEntry(sub.key(), sub.value().toBool() ? QStringLiteral("true") : QStringLiteral("false"), context, it.key()));
                hasScalar = true;
            }
        }

        if (hasScalar && schemaKey && schemaKey->isEmpty()) {
            *schemaKey = it.key();
        }
    }
}

enum EventRole
{
    EventMappingRole = Qt::UserRole,
    EventFiredRole,
    EventKindRole,
    EventChannelRole,
    EventNumberRole,
    EventPendingRole,
    EventTextRole
};

enum EventColumn
{
    EventColTime = 0,
    EventColControl,
    EventColValue,
    EventColResult
};

// Human readable name of a learnt MIDI control; empty while no control is learnt (kind 0).
QString midiControlText(int kind, int channel, int number)
{
    switch (kind)
    {
    case 1: return QString(QCoreApplication::translate("MIDIController", "Note %1, channel %2")).arg(number).arg(channel);
    case 2: return QString(QCoreApplication::translate("MIDIController", "Control change %1, channel %2")).arg(number).arg(channel);
    case 3: return QString(QCoreApplication::translate("MIDIController", "Polyphonic aftertouch %1, channel %2")).arg(number).arg(channel);
    case 4: return QString(QCoreApplication::translate("MIDIController", "Program change %1, channel %2")).arg(number).arg(channel);
    case 5: return QString(QCoreApplication::translate("MIDIController", "Channel pressure, channel %1")).arg(channel);
    case 6: return QString(QCoreApplication::translate("MIDIController", "Pitch bend, channel %1")).arg(channel);
    default: return QString();
    }
}

QString midiEventValueText(int kind, int value)
{
    switch (kind)
    {
    case 1: return (value <= 0) ? QString(QCoreApplication::translate("MIDIController", "release")) : QString(QCoreApplication::translate("MIDIController", "velocity %1")).arg(value);
    case 2: return QString(QCoreApplication::translate("MIDIController", "value %1")).arg(value);
    case 3: return QString(QCoreApplication::translate("MIDIController", "pressure %1")).arg(value);
    case 4: return QString(); // the program number is in the control text
    case 5: return QString(QCoreApplication::translate("MIDIController", "pressure %1")).arg(value);
    case 6: return QString(QCoreApplication::translate("MIDIController", "value %1")).arg(value);
    default: return QString();
    }
}

} // namespace

// ---- the options dialog ----

MIDIControllerDialog::MIDIControllerDialog(const MIDIControllerSettings& settings, QWidget* parent) :
    QDialog(parent),
    ui(new Ui::MIDIControllerDialog),
    m_settings(settings)
{
    ui->setupUi(this);

    // how an endless knob is encoded
    ui->ccFormat->addItem(tr("1/127 (Numark)"));
    ui->ccFormat->addItem(tr("Binary offset (64 = centre)"));
    ui->ccFormat->addItem(tr("Two's complement (127 = -1)"));

    connect(ui->midiRefresh, &QToolButton::clicked, this, &MIDIControllerDialog::refreshMidiPorts);
    connect(ui->buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(ui->buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    fillMidiPorts(m_settings.m_midiPorts);
    const int formatIndex = (m_settings.m_relativeFormat >= 0 && m_settings.m_relativeFormat < ui->ccFormat->count())
        ? m_settings.m_relativeFormat : 0;
    ui->ccFormat->setCurrentIndex(formatIndex);
}

MIDIControllerDialog::~MIDIControllerDialog()
{
    delete ui;
}

void MIDIControllerDialog::getSettings(MIDIControllerSettings& settings) const
{
    const QStringList ports = checkedPorts();
    const QStringList available = midiInputPorts();
    QStringList notTicked = available;

    for (const QString& port : ports) {
        notTicked.removeAll(port);
    }

    // every available input ticked and nothing else means every input, which also takes in
    // inputs that are connected after OK
    if (!available.isEmpty() && notTicked.isEmpty() && (ports.size() == available.size())) {
        settings.m_midiPorts.clear();
    } else {
        settings.m_midiPorts = ports;
    }

    settings.m_relativeFormat = ui->ccFormat->currentIndex();
}

QStringList MIDIControllerDialog::checkedPorts() const
{
    QStringList ports;

    for (int i = 0; i < ui->midiPorts->count(); i++)
    {
        const QListWidgetItem *item = ui->midiPorts->item(i);

        if (item && (item->flags() & Qt::ItemIsUserCheckable) && (item->checkState() == Qt::Checked)) {
            ports.append(item->text());
        }
    }

    return ports;
}

void MIDIControllerDialog::refreshMidiPorts()
{
    fillMidiPorts(checkedPorts());
}

void MIDIControllerDialog::fillMidiPorts(const QStringList& selected)
{
    ui->midiPorts->clear();

    QStringList names = midiInputPorts();
    // an empty selection means every input: show them all ticked
    const bool allInputs = selected.isEmpty();

    // remembered inputs that are not connected right now stay listed and ticked so OK does not lose them
    for (const QString& name : selected)
    {
        if (!name.isEmpty() && !names.contains(name)) {
            names.append(name);
        }
    }

    for (const QString& name : names)
    {
        QListWidgetItem *item = new QListWidgetItem(name, ui->midiPorts);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState((allInputs || selected.contains(name)) ? Qt::Checked : Qt::Unchecked);
    }

    if (names.isEmpty())
    {
        QListWidgetItem *item = new QListWidgetItem(tr("No MIDI inputs found"), ui->midiPorts);
        item->setFlags(Qt::NoItemFlags);
    }
}

// ---- the add mapping dialog ----

MIDIControllerMappingDialog::MIDIControllerMappingDialog(const MIDIControllerSettings& settings, MIDIController* controller, QWidget* parent, const MIDIControllerMapping* existing, int capturedKind, int capturedChannel, int capturedNumber) :
    QDialog(parent),
    ui(new Ui::MIDIControllerMappingDialog),
    m_settings(settings),
    m_controller(controller),
    m_okButton(nullptr),
    m_settingCompleter(nullptr),
    m_settingCompleterModel(nullptr),
    m_capturedKind(0),
    m_capturedChannel(0),
    m_capturedNumber(0),
    m_waiting(false)
{
    ui->setupUi(this);

    // the items carry the enum values the mapping stores
    ui->target->addItem(tr("Device"), TargetDevice);
    ui->target->addItem(tr("Channel"), TargetChannel);
    ui->target->addItem(tr("Command"), TargetCommand);
    ui->mode->addItem(tr("Toggle"), ModeToggle);
    ui->mode->addItem(tr("Step up"), ModeStepUp);
    ui->mode->addItem(tr("Step down"), ModeStepDown);
    ui->mode->addItem(tr("Relative wheel"), ModeRelative);
    ui->mode->addItem(tr("Absolute"), ModeAbsolute);
    ui->event->addItem(tr("On press"), EventPress);
    ui->event->addItem(tr("On release"), EventRelease);

    m_settingCompleterModel = new QStringListModel(webapiSchemaSettingKeys(), this);
    m_settingCompleter = new QCompleter(m_settingCompleterModel, this);
    m_settingCompleter->setCaseSensitivity(Qt::CaseInsensitive);
    m_settingCompleter->setCompletionMode(QCompleter::PopupCompletion);
    m_settingCompleter->setFilterMode(Qt::MatchContains);
    ui->setting->setCompleter(m_settingCompleter);
    ui->setting->lineEdit()->installEventFilter(this);

    connect(ui->buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(ui->buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(ui->target, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MIDIControllerMappingDialog::targetChanged);
    connect(ui->mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MIDIControllerMappingDialog::modeChanged);
    connect(ui->refresh, &QToolButton::clicked, this, &MIDIControllerMappingDialog::refreshSettings);
    connect(ui->learnButton, &QToolButton::clicked, this, &MIDIControllerMappingDialog::toggleLearn);

    m_okButton = ui->buttons->button(QDialogButtonBox::Ok);
    connect(ui->setting, &QComboBox::editTextChanged, this, [this](const QString&) { updateOk(); updateSettingDescription(); });
    connect(ui->setting, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updateOk(); updateSettingDescription(); });

    fillTargets(existing ? existing->m_deviceIndex : -1, existing ? existing->m_channelIndex : -1);
    connect(ui->deviceTarget, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refreshSettings(); });
    connect(ui->channelTarget, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refreshSettings(); });

    ui->target->setCurrentIndex(0);
    targetChanged();

    if (existing)
    {
        setWindowTitle(tr("Edit mapping"));
        const int targetIndex = ui->target->findData(existing->m_target);
        if (targetIndex >= 0) {
            ui->target->setCurrentIndex(targetIndex);
        }
        targetChanged();

        if (existing->m_target == TargetCommand) {
            const int at = ui->setting->findData(existing->m_setting);
            if (at >= 0) {
                ui->setting->setCurrentIndex(at);
            }
        } else {
            fillSettings(existing->m_setting);
        }

        const int modeIndex = ui->mode->findData(existing->m_mode);
        if (modeIndex >= 0) {
            ui->mode->setCurrentIndex(modeIndex);
        }
        const int eventIndex = ui->event->findData(existing->m_event);
        if (eventIndex >= 0) {
            ui->event->setCurrentIndex(eventIndex);
        }
        if (existing->m_step > 0.0) {
            ui->step->setValue(existing->m_step);
        }
        ui->rangeMin->setValue(existing->m_rangeMin);
        ui->rangeMax->setValue(existing->m_rangeMax);
        ui->clamp->setChecked(existing->m_clamp);

        m_capturedKind = existing->m_kind;
        m_capturedChannel = existing->m_channel;
        m_capturedNumber = existing->m_number;
        updateStepEnabled();
        updateSettingDescription();
    }

    if (!existing && (capturedKind != 0))
    {
        m_capturedKind = capturedKind;
        m_capturedChannel = capturedChannel;
        m_capturedNumber = capturedNumber;
    }

    updateLearnButton();
    updateStepEnabled();
    updateOk();
}

MIDIControllerMappingDialog::~MIDIControllerMappingDialog()
{
    cancelLearn();
    delete ui;
}

void MIDIControllerMappingDialog::setCapturedControl(int kind, int channel, int number)
{
    m_capturedKind = kind;
    m_capturedChannel = channel;
    m_capturedNumber = number;
    m_waiting = false;
    updateStepEnabled();
    updateLearnButton();
    updateOk();
}

void MIDIControllerMappingDialog::updateLearnButton()
{
    const QString captured = midiControlText(m_capturedKind, m_capturedChannel, m_capturedNumber);

    if (m_waiting) {
        ui->learnButton->setText(tr("Press a control\u2026"));
    } else if (!captured.isEmpty()) {
        ui->learnButton->setText(captured);
    } else {
        ui->learnButton->setText(tr("Learn\u2026"));
    }

    ui->learnButton->setEnabled(m_controller != nullptr);
    ui->learnButton->setToolTip(tr("Click Learn, then move or press the control on the MIDI controller that this mapping should use; the controller is started if it is not running yet. Click again or press Escape to cancel the learn."));
}

void MIDIControllerMappingDialog::updateOk()
{
    if (!m_okButton) {
        return;
    }

    const QString key = currentSettingKey();
    bool keyOk = !key.isEmpty();

    // When the live target reports its settings, require one of them so a typo is caught.
    // With no live target the key is kept as typed and applies once the target exists.
    if ((ui->target->currentData().toInt() != TargetCommand) && !m_liveKeys.isEmpty()) {
        keyOk = keyOk && m_liveKeys.contains(key);
    }

    m_okButton->setEnabled((m_capturedKind != 0) && !m_waiting && keyOk);
}

void MIDIControllerMappingDialog::cancelLearn()
{
    if (!m_waiting) {
        return;
    }

    m_waiting = false;

    if (m_controller) {
        m_controller->getInputMessageQueue()->push(MIDIController::MsgLearn::create(-1));
    }

    updateLearnButton();
    updateOk();
}

void MIDIControllerMappingDialog::toggleLearn()
{
    if (m_waiting) {
        cancelLearn(); // clicking the armed button again cancels the learn
        return;
    }

    if (!m_controller) {
        return;
    }

    m_waiting = true;

    // Learning works while stopped too: start the controller first so a MIDI input is open,
    // then arm the dialog learn after it (the feature queue keeps the order).
    if (m_controller->getState() != Feature::StRunning) {
        m_controller->getInputMessageQueue()->push(MIDIController::MsgStartStop::create(true));
    }

    m_controller->getInputMessageQueue()->push(MIDIController::MsgLearn::create(MIDIController::LearnDialogMapping));
    updateLearnButton();
    updateOk();
}

bool MIDIControllerMappingDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (ui->setting && (watched == ui->setting->lineEdit())
        && ((event->type() == QEvent::MouseButtonPress) || (event->type() == QEvent::FocusIn)))
    {
        // select the whole key on click or focus so typing replaces it instead of appending
        QLineEdit *edit = ui->setting->lineEdit();
        QTimer::singleShot(0, edit, [edit]() {
            if (edit) {
                edit->selectAll();
            }
        });
    }

    return QDialog::eventFilter(watched, event);
}

void MIDIControllerMappingDialog::keyPressEvent(QKeyEvent* event)
{
    if (m_waiting && (event->key() == Qt::Key_Escape)) {
        cancelLearn();
        event->accept();
        return;
    }

    QDialog::keyPressEvent(event);
}

void MIDIControllerMappingDialog::reject()
{
    cancelLearn();
    QDialog::reject();
}

QString MIDIControllerMappingDialog::currentSettingKey() const
{
    if (ui->target->currentData().toInt() == TargetCommand) {
        return ui->setting->currentData().toString();
    }

    QString text = ui->setting->currentText().trimmed();
    const int descriptionSeparator = text.indexOf(QStringLiteral(" \u2014 "));
    if (descriptionSeparator >= 0) {
        text = text.left(descriptionSeparator);
    }
    const int separator = text.indexOf(" = ");
    if (separator >= 0) {
        text = text.left(separator);
    }
    return text.trimmed();
}

MIDIControllerMapping MIDIControllerMappingDialog::getMapping() const
{
    MIDIControllerMapping mapping;
    mapping.m_kind = m_capturedKind;
    mapping.m_channel = m_capturedChannel;
    mapping.m_number = m_capturedNumber;
    mapping.m_target = ui->target->currentData().toInt();
    mapping.m_setting = currentSettingKey();
    mapping.m_deviceIndex = -1;
    mapping.m_channelIndex = -1;

    if (mapping.m_target == TargetDevice)
    {
        mapping.m_deviceIndex = ui->deviceTarget->currentData().toInt();
    }
    else if (mapping.m_target == TargetChannel)
    {
        const QPoint fixed = ui->channelTarget->currentData().toPoint();
        if (fixed.x() >= 0)
        {
            mapping.m_deviceIndex = fixed.x();
            mapping.m_channelIndex = fixed.y();
        }
        else
        {
            mapping.m_deviceIndex = ui->deviceTarget->currentData().toInt();
        }
    }

    mapping.m_rangeMin = ui->rangeMin->value();
    mapping.m_rangeMax = ui->rangeMax->value();

    if (mapping.m_target == TargetCommand)
    {
        mapping.m_mode = ModeToggle;
        mapping.m_event = ui->event->currentData().toInt();
        mapping.m_step = 0.0;
        mapping.m_clamp = true;
    }
    else
    {
        mapping.m_mode = ui->mode->currentData().toInt();
        const bool noEdge = (mapping.m_mode == ModeRelative) || (mapping.m_mode == ModeAbsolute);
        mapping.m_event = noEdge ? EventPress : ui->event->currentData().toInt();
        mapping.m_step = ((mapping.m_mode == ModeToggle) || (mapping.m_mode == ModeAbsolute))
            ? 0.0 : ui->step->value();
        mapping.m_clamp = ui->clamp->isChecked();
    }

    return mapping;
}

void MIDIControllerMappingDialog::fillTargets(int deviceIndex, int channelIndex)
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();

    const int currentDevice = currentDeviceIndex(m_settings);
    const QPoint currentChannel = currentChannelPoint(m_settings);

    ui->deviceTarget->addItem(QString(tr("Current selection (%1)"))
        .arg((currentDevice >= 0) ? deviceTargetLabel(deviceSets, currentDevice) : QString(tr("none"))), -1);
    ui->channelTarget->addItem(QString(tr("Current selection (%1)"))
        .arg((currentChannel.x() >= 0) ? channelTargetLabel(deviceSets, currentChannel.x(), currentChannel.y()) : QString(tr("none"))),
        QPoint(-1, -1));

    for (std::size_t di = 0; di < deviceSets.size(); di++)
    {
        DeviceSet *deviceSet = deviceSets[di];
        if (!deviceSet) {
            continue;
        }

        ui->deviceTarget->addItem(deviceTargetLabel(deviceSets, static_cast<int>(di)), static_cast<int>(di));

        for (int ci = 0; ci < deviceSet->getNumberOfChannels(); ci++)
        {
            if (!deviceSet->getChannelAt(ci)) {
                continue;
            }
            ui->channelTarget->addItem(channelTargetLabel(deviceSets, static_cast<int>(di), ci),
                QPoint(static_cast<int>(di), ci));
        }
    }

    if ((deviceIndex >= 0) && (ui->deviceTarget->findData(deviceIndex) < 0)) {
        // the pinned device set is not there right now: keep it selectable so editing does not lose it
        ui->deviceTarget->addItem(QString(tr("%1 (not present)")).arg(deviceTargetLabel(deviceSets, deviceIndex)), deviceIndex);
    }

    const int deviceAt = ui->deviceTarget->findData(deviceIndex);
    ui->deviceTarget->setCurrentIndex(deviceAt >= 0 ? deviceAt : 0);

    if ((deviceIndex >= 0) && (channelIndex >= 0) && (ui->channelTarget->findData(QPoint(deviceIndex, channelIndex)) < 0)) {
        ui->channelTarget->addItem(QString(tr("%1 (not present)")).arg(channelTargetLabel(deviceSets, deviceIndex, channelIndex)),
            QPoint(deviceIndex, channelIndex));
    }

    const int channelAt = ((deviceIndex >= 0) && (channelIndex >= 0))
        ? ui->channelTarget->findData(QPoint(deviceIndex, channelIndex)) : -1;
    ui->channelTarget->setCurrentIndex(channelAt >= 0 ? channelAt : 0);
}

void MIDIControllerMappingDialog::resolvedTarget(int& deviceIndex, int& channelIndex) const
{
    const int target = ui->target->currentData().toInt();
    const QPoint currentChannel = currentChannelPoint(m_settings);
    const int fixedDevice = ui->deviceTarget->currentData().toInt();

    deviceIndex = (fixedDevice >= 0) ? fixedDevice : currentDeviceIndex(m_settings);
    channelIndex = currentChannel.y();

    if (target == TargetChannel)
    {
        const QPoint fixed = ui->channelTarget->currentData().toPoint();

        if (fixed.x() >= 0)
        {
            deviceIndex = fixed.x();
            channelIndex = fixed.y();
        }
        else if (fixedDevice >= 0)
        {
            channelIndex = resolvedChannelInDevice(MainCore::instance()->getDeviceSets(), fixedDevice, m_settings.m_channelIndex);
        }
        else
        {
            deviceIndex = currentChannel.x();
            channelIndex = currentChannel.y();
        }
    }

    if (target == TargetCommand) {
        deviceIndex = currentDeviceIndex(m_settings);
        channelIndex = currentChannel.y();
    }
}

void MIDIControllerMappingDialog::targetChanged()
{
    const int target = ui->target->currentData().toInt();

    ui->deviceTarget->setEnabled(target != TargetCommand);
    ui->channelTarget->setEnabled(target == TargetChannel);
    ui->clamp->setEnabled(target != TargetCommand);

    ui->setting->blockSignals(true);
    ui->setting->clear();

    if (target == TargetCommand)
    {
        m_liveKeys.clear();
        // keep the completer installed and the combo editable: toggling editable off would
        // destroy the line edit, and detaching the completer serves no purpose here
        ui->setting->lineEdit()->setReadOnly(true);
        ui->setting->addItem(tr("Device start/stop"), "DeviceRunStop");
        ui->setting->addItem(tr("Target next"), "TargetNext");
        ui->setting->addItem(tr("Target previous"), "TargetPrev");
        ui->setting->setToolTip(tr("The command the control runs: start or stop the selected device set, or cycle the selected channel forward or backward through all channels"));
        ui->refresh->setEnabled(false);
        ui->mode->setEnabled(false);
    }
    else
    {
        ui->setting->lineEdit()->setReadOnly(false);
        ui->setting->setToolTip(tr("The setting the control changes: pick one from the list of the selected device or channel, or type its settings key with autocomplete from the live settings (WebAPI schema when no live target is available); Refresh reads the settings again"));
        ui->refresh->setEnabled(true);
        ui->mode->setEnabled(true);
        fillSettings(QString());
    }

    ui->setting->blockSignals(false);
    updateStepEnabled();
    updateSettingDescription();
    updateOk();
}

void MIDIControllerMappingDialog::updateSettingDescription()
{
    if (!ui->settingDescription) {
        return;
    }

    if (ui->target->currentData().toInt() == TargetCommand) {
        ui->settingDescription->setText(QString());
        return;
    }

    const int target = ui->target->currentData().toInt();
    int deviceIndex = m_settings.m_deviceIndex;
    int channelIndex = m_settings.m_channelIndex;
    resolvedTarget(deviceIndex, channelIndex);

    if (m_liveKeys.isEmpty())
    {
        const bool device = target == TargetDevice;
        const QString where = device
            ? QString(tr("R%1")).arg(deviceIndex)
            : QString(tr("R%1:%2")).arg(deviceIndex).arg(channelIndex);
        ui->settingDescription->setText(QString(tr("No live settings: no %1 is available at %2. Add or select a %1 (Options) first, then pick one of its settings from the list."))
            .arg(device ? tr("device") : tr("channel"))
            .arg(where));
        return;
    }

    const QString key = currentSettingKey();

    if (key.isEmpty()) {
        ui->settingDescription->setText(QString());
        return;
    }

    if (!m_liveKeys.contains(key))
    {
        const QString where = (target == TargetDevice) ? tr("device") : tr("channel");
        ui->settingDescription->setText(QString(tr("\"%1\" is not a setting of the selected %2: pick one from the list")).arg(key).arg(where));
        return;
    }

    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();
    const QString context = (target == TargetDevice)
        ? deviceContextText(deviceSets, deviceIndex)
        : channelContextText(deviceSets, deviceIndex, channelIndex);
    const QString description = settingDescription(m_liveSchemaKey, key);
    QString text;

    if (!description.isEmpty()) {
        text = context.isEmpty() ? description : QString(tr("%1 — %2: %3")).arg(key, context, description);
    } else if (!context.isEmpty()) {
        text = QString(tr("%1 — %2")).arg(key, context);
    }

    ui->settingDescription->setText(text);
}

void MIDIControllerMappingDialog::modeChanged()
{
    updateStepEnabled();
}

void MIDIControllerMappingDialog::updateStepEnabled()
{
    const bool command = ui->target->currentData().toInt() == TargetCommand;
    const int mode = ui->mode->currentData().toInt();
    const bool toggle = mode == ModeToggle;
    const bool relative = mode == ModeRelative;
    const bool absolute = mode == ModeAbsolute;

    // the relative wheel and the absolute fader act on every value, a program change has
    // no release and no value range
    const bool programChange = m_capturedKind == 4;

    ui->step->setEnabled(!command && !toggle && !absolute);
    ui->rangeMin->setEnabled(!command && absolute && !programChange);
    ui->rangeMax->setEnabled(!command && absolute && !programChange);

    if (relative || absolute || programChange) {
        ui->event->setCurrentIndex(0);
    }
    ui->event->setEnabled(!relative && !absolute && !programChange);
}

void MIDIControllerMappingDialog::refreshSettings()
{
    const QString keep = currentSettingKey();

    ui->setting->blockSignals(true);
    fillSettings(keep);
    ui->setting->blockSignals(false);
    emit ui->setting->editTextChanged(ui->setting->currentText());
    updateSettingDescription();
    updateOk();
}

void MIDIControllerMappingDialog::fillSettings(const QString& keepKey)
{
    ui->setting->clear();

    QStringList entries;
    int deviceIndex = m_settings.m_deviceIndex;
    int channelIndex = m_settings.m_channelIndex;
    resolvedTarget(deviceIndex, channelIndex);
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();
    const bool deviceTarget = ui->target->currentData().toInt() == TargetDevice;
    const QString context = deviceTarget
        ? deviceContextText(deviceSets, deviceIndex)
        : channelContextText(deviceSets, deviceIndex, channelIndex);

    m_liveSchemaKey.clear();

    if (deviceTarget)
    {
        if (deviceIndex >= 0)
        {
            SWGSDRangel::SWGDeviceSettings response;
            DeviceSet *deviceSet = nullptr;

            if (ChannelWebAPIUtils::getDeviceSettings((unsigned int) deviceIndex, response, deviceSet) && deviceSet)
            {
                QJsonObject *jsonObj = response.asJsonObject();
                collectScalarSettings(*jsonObj, entries, context, &m_liveSchemaKey);
                delete jsonObj;
            }
        }

        if (m_liveSchemaKey.isEmpty()) {
            m_liveSchemaKey = deviceSchemaKey(deviceSets, deviceIndex);
        }
    }
    else if (ui->target->currentData().toInt() == TargetChannel)
    {
        if ((deviceIndex >= 0) && (channelIndex >= 0))
        {
            SWGSDRangel::SWGChannelSettings response;
            ChannelAPI *channel = nullptr;

            if (ChannelWebAPIUtils::getChannelSettings((unsigned int) deviceIndex,
                    (unsigned int) channelIndex, response, channel) && channel)
            {
                QJsonObject *jsonObj = response.asJsonObject();
                collectScalarSettings(*jsonObj, entries, context, &m_liveSchemaKey);
                delete jsonObj;
            }
        }

        if (m_liveSchemaKey.isEmpty()) {
            m_liveSchemaKey = channelSchemaKey(deviceSets, deviceIndex, channelIndex);
        }
    }

    entries.removeDuplicates();
    entries.sort();
    ui->setting->addItems(entries);

    m_liveKeys.clear();
    for (const QString& entry : entries)
    {
        QString key = entry;
        const int descriptionSeparator = key.indexOf(QStringLiteral(" \u2014 "));
        if (descriptionSeparator >= 0) {
            key = key.left(descriptionSeparator);
        }
        const int separator = key.indexOf(" = ");
        if (separator >= 0) {
            key = key.left(separator);
        }
        m_liveKeys.append(key.trimmed());
    }

    // completion follows the live settings of this target when they are known
    m_settingCompleterModel->setStringList(m_liveKeys.isEmpty() ? webapiSchemaSettingKeys() : m_liveKeys);

    if (entries.isEmpty()) {
        ui->setting->lineEdit()->setPlaceholderText(tr("No live settings here — type or pick a setting key (autocomplete available)"));
    } else {
        ui->setting->lineEdit()->setPlaceholderText(tr("Pick a setting or type its key"));
    }

    if (!keepKey.isEmpty())
    {
        ui->setting->setEditText(keepKey);
        return;
    }

    if (ui->setting->count() > 0) {
        ui->setting->setCurrentIndex(0);
    } else {
        ui->setting->setEditText(QString());
    }
}

// ---- the panel ----

MIDIControllerGUI* MIDIControllerGUI::create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature)
{
	return new MIDIControllerGUI(pluginAPI, featureUISet, feature);
}

void MIDIControllerGUI::destroy()
{
	delete this;
}

void MIDIControllerGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    ui->eventsTable->setRowCount(0);
    displaySettings();
	applySettings(true);
}

QByteArray MIDIControllerGUI::serialize() const
{
    return m_settings.serialize();
}

bool MIDIControllerGUI::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data))
    {
        m_feature->setWorkspaceIndex(m_settings.m_workspaceIndex);
        ui->eventsTable->setRowCount(0);
        displaySettings();
        applySettings(true);
        return true;
    }
    else
    {
        resetToDefaults();
        return false;
    }
}

bool MIDIControllerGUI::handleMessage(const Message& message)
{
    if (MIDIController::MsgConfigureMIDIController::match(message))
    {
        qDebug("MIDIControllerGUI::handleMessage: MIDIController::MsgConfigureMIDIController");
        const MIDIController::MsgConfigureMIDIController& cfg = static_cast<const MIDIController::MsgConfigureMIDIController&>(message);

        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
            m_settings.setRollupState(&m_rollupState); // the rollup state is the GUI's, not the feature's
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }

        if (cfg.getForce() || cfg.getSettingsKeys().contains("mappings")) {
            ui->eventsTable->setRowCount(0); // the mapping indices stored by the listed events changed
        }

        blockApplySettings();
        displaySettings();
        unblockApplySettings();

        return true;
    }
    else if (MIDIController::MsgLearned::match(message))
    {
        qDebug("MIDIControllerGUI::handleMessage: MIDIController::MsgLearned");
        const MIDIController::MsgLearned& learned = static_cast<const MIDIController::MsgLearned&>(message);
        const int row = learned.getMapping();

        if (row == -1)
        {
            if (m_addDialog) {
                m_addDialog->setCapturedControl(learned.getKind(), learned.getChannel(), learned.getNumber());
            }
            return true;
        }

        if ((row >= 0) && (row < m_settings.m_mappings.size()))
        {
            MIDIControllerMapping& mapping = m_settings.m_mappings[row];
            mapping.m_kind = learned.getKind();
            mapping.m_channel = learned.getChannel();
            mapping.m_number = learned.getNumber();

            updateRow(row);
            updateSummary();
        }

        return true;
    }
    else if (MIDIController::MsgEvent::match(message))
    {
        const MIDIController::MsgEvent& event = static_cast<const MIDIController::MsgEvent&>(message);
        addEvent(event.getKind(), event.getChannel(), event.getNumber(), event.getValue(),
            event.getMapping(), event.getFiredMapping(), event.isPending(), event.getDetail(),
            event.getApplied(), event.getPort());
        return true;
    }
    else if (MIDIController::MsgFired::match(message))
    {
        const MIDIController::MsgFired& fired = static_cast<const MIDIController::MsgFired&>(message);
        const int row = fired.getMapping();
        const bool applied = fired.getApplied();

        // Relative events are listed when received and their coalesced write reports back here.
        for (int r = ui->eventsTable->rowCount() - 1; r >= 0; r--)
        {
            QTableWidgetItem *info = ui->eventsTable->item(r, EventColTime);
            QTableWidgetItem *result = ui->eventsTable->item(r, EventColResult);

            if (!info || !result || (info->data(EventFiredRole).toInt() != row) || !info->data(EventPendingRole).toBool()) {
                continue;
            }

            info->setData(EventPendingRole, false);
            result->setText(result->data(EventTextRole).toString() + (applied ? QString() : QString(tr(" \u2014 not applied"))));
            result->setForeground(applied ? QColor("#7ee787") : QColor("#ff7b72"));
        }
        return true;
    }

	return false;
}

void MIDIControllerGUI::handleInputMessages()
{
    Message* message;

    while ((message = getInputMessageQueue()->pop()))
    {
        if (!handleMessage(*message)) {
            qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
        }
        delete message;
    }
}

void MIDIControllerGUI::onWidgetRolled(QWidget* widget, bool rollDown)
{
    (void) widget;
    (void) rollDown;

    getRollupContents()->saveState(m_rollupState);
    applySettings();
    fitHeight();
}

MIDIControllerGUI::MIDIControllerGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent) :
	FeatureGUI(parent),
    ui(new Ui::MIDIControllerGUI),
	m_pluginAPI(pluginAPI),
    m_featureUISet(featureUISet),
    m_midiController(nullptr),
	m_doApplySettings(true),
    m_addDialog(nullptr)
{
    m_feature = feature;
	setAttribute(Qt::WA_DeleteOnClose, true);
    m_helpURL = "plugins/feature/midicontroller/readme.md";

    RollupContents *rollupContents = getRollupContents();
    ui->setupUi(rollupContents);

    // the mappings: one row per control, learnt or not
    styleTable(ui->mappingsTable);
    ui->mappingsTable->horizontalHeader()->setSectionResizeMode(ColControl, QHeaderView::ResizeToContents);
    ui->mappingsTable->horizontalHeader()->setSectionResizeMode(ColTarget, QHeaderView::ResizeToContents);
    ui->mappingsTable->horizontalHeader()->setSectionResizeMode(ColSetting, QHeaderView::Stretch);
    ui->mappingsTable->horizontalHeader()->setSectionResizeMode(ColMode, QHeaderView::ResizeToContents);
    ui->mappingsTable->horizontalHeader()->setSectionResizeMode(ColStep, QHeaderView::ResizeToContents);

    // Forget the control or remove the mapping on a row: right click the row
    ui->mappingsTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->mappingsTable, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int row = ui->mappingsTable->rowAt(pos.y());
        if (row < 0) {
            return;
        }
        QMenu menu(this);
        menu.addAction(tr("Edit mapping\u2026"), this, [this, row]() { editMapping(row); });
        menu.addAction(tr("Forget the control"), this, [this, row]() { forgetControl(row); });
        menu.addAction(tr("Remove mapping"), this, [this, row]() { removeMapping(row); });
        menu.exec(ui->mappingsTable->viewport()->mapToGlobal(pos));
    });
    connect(ui->mappingsTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { editMapping(row); });
    connect(ui->addMapping, &QToolButton::clicked, this, &MIDIControllerGUI::addMapping);
    connect(ui->startStop, &ButtonSwitch::toggled, this, &MIDIControllerGUI::onStartStop);
    connect(ui->options, &QToolButton::clicked, this, &MIDIControllerGUI::openSettings);

    // the last MIDI events, mapped and unmapped, in a collapsible section of its own
    styleTable(ui->eventsTable);
    ui->eventsTable->horizontalHeader()->setSectionResizeMode(EventColTime, QHeaderView::ResizeToContents);
    ui->eventsTable->horizontalHeader()->setSectionResizeMode(EventColControl, QHeaderView::ResizeToContents);
    ui->eventsTable->horizontalHeader()->setSectionResizeMode(EventColValue, QHeaderView::ResizeToContents);
    ui->eventsTable->horizontalHeader()->setSectionResizeMode(EventColResult, QHeaderView::Stretch);
    connect(ui->eventsTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { openEventSettings(row); });

    rollupContents->arrangeRollups();
	connect(rollupContents, SIGNAL(widgetRolled(QWidget*,bool)), this, SLOT(onWidgetRolled(QWidget*,bool)));

    m_midiController = reinterpret_cast<MIDIController*>(feature);
    m_midiController->setMessageQueueToGUI(&m_inputMessageQueue);

    connect(getInputMessageQueue(), SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));
	connect(m_midiController, &Feature::stateChanged, this, &MIDIControllerGUI::updateFeatureState);

    m_settings.setRollupState(&m_rollupState);

    displaySettings();
	applySettings(true);
    updateFeatureState(); // the feature may already be running or stopped
    fitHeight();
    m_resizer.enableChildMouseTracking();
}

MIDIControllerGUI::~MIDIControllerGUI()
{
    if (m_midiController) {
        m_midiController->setMessageQueueToGUI(nullptr);
    }
    delete ui;
}

void MIDIControllerGUI::displaySettings()
{
    setTitleColor(QColor::fromRgb(m_settings.m_rgbColor));
    setWindowTitle(m_settings.m_title);
    setTitle(m_settings.m_title);

    blockApplySettings();

    rebuildTable();
    updateSummary();
    getRollupContents()->restoreState(m_rollupState);
    unblockApplySettings();
}

void MIDIControllerGUI::fitHeight()
{
    getRollupContents()->arrangeRollups();
    sizeToContents();
    if (!isMaximized() && (height() < minimumHeight())) {
        resize(width(), minimumHeight());
    }
}

void MIDIControllerGUI::resizeEvent(QResizeEvent* event)
{
    FeatureGUI::resizeEvent(event);
    fitHeight();
}

void MIDIControllerGUI::blockApplySettings()
{
    m_doApplySettings = false;
}

void MIDIControllerGUI::unblockApplySettings()
{
    m_doApplySettings = true;
}

void MIDIControllerGUI::applySettings(bool force)
{
	if (m_doApplySettings)
	{
	    MIDIController::MsgConfigureMIDIController* message = MIDIController::MsgConfigureMIDIController::create(m_settings, m_settingsKeys, force);
	    m_midiController->getInputMessageQueue()->push(message);
	}

    m_settingsKeys.clear();
}

void MIDIControllerGUI::setWorkspaceIndex(int index)
{
    m_settings.m_workspaceIndex = index;
    m_feature->setWorkspaceIndex(index);
}

QString MIDIControllerGUI::formatNumber(double value)
{
    return QString::number(value, 'g', 15);
}

QString MIDIControllerGUI::targetText(const MIDIControllerMapping& mapping) const
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();

    switch (mapping.m_target)
    {
    case TargetChannel:
    {
        const QPoint channel = mappingChannelPoint(m_settings, mapping);

        if (channel.x() < 0 || channel.y() < 0) {
            return tr("Channel (current)");
        }

        const QString label = channelTargetLabel(deviceSets, channel.x(), channel.y());
        const bool fixed = (mapping.m_deviceIndex >= 0) && (mapping.m_channelIndex >= 0);

        return fixed ? QString(tr("Channel: %1")).arg(label)
            : QString(tr("Channel current: %1")).arg(label);
    }
    case TargetCommand:
        return tr("Command");
    default:
    {
        const int deviceIndex = (mapping.m_deviceIndex >= 0) ? mapping.m_deviceIndex : currentDeviceIndex(m_settings);

        if (deviceIndex < 0) {
            return tr("Device (current)");
        }

        const QString label = deviceTargetLabel(deviceSets, deviceIndex);
        return (mapping.m_deviceIndex >= 0)
            ? QString(tr("Device: %1")).arg(label)
            : QString(tr("Device current: %1")).arg(label);
    }
    }
}

QString MIDIControllerGUI::commandText(const QString& command)
{
    if (command == "DeviceRunStop") {
        return tr("Device start/stop");
    }
    if (command == "TargetNext") {
        return tr("Target next");
    }
    if (command == "TargetPrev") {
        return tr("Target previous");
    }
    return command;
}

QString MIDIControllerGUI::controlText(const MIDIControllerMapping& mapping) const
{
    const QString text = midiControlText(mapping.m_kind, mapping.m_channel, mapping.m_number);

    if (text.isEmpty()) {
        return QString(tr("Not learnt"));
    }
    if ((mapping.m_event == EventRelease) && (mapping.m_mode != ModeRelative)) {
        return QString(tr("%1 (on release)")).arg(text);
    }
    return text;
}

QString MIDIControllerGUI::settingText(const MIDIControllerMapping& mapping) const
{
    if (mapping.m_target == TargetCommand) {
        return commandText(mapping.m_setting);
    }

    QString schemaKey;
    const QString context = mappingTargetContext(m_settings, mapping, &schemaKey);
    const QString description = settingDescription(schemaKey, mapping.m_setting);
    QString annotation = shortenedDescription(description);

    if (!context.isEmpty()) {
        annotation += annotation.isEmpty() ? context : QString(" (%1)").arg(context);
    }

    if (annotation.isEmpty()) {
        return mapping.m_setting;
    }

    return QString(tr("%1 — %2")).arg(mapping.m_setting, annotation);
}

QString MIDIControllerGUI::settingTooltip(const MIDIControllerMapping& mapping) const
{
    if (mapping.m_target == TargetCommand) {
        return QString(tr("The command this mapping runs: %1")).arg(commandText(mapping.m_setting));
    }

    QString schemaKey;
    const QString context = mappingTargetContext(m_settings, mapping, &schemaKey);
    const QString description = settingDescription(schemaKey, mapping.m_setting);
    QStringList parts;

    if (!context.isEmpty()) {
        parts.append(context);
    }
    if (!description.isEmpty()) {
        parts.append(description);
    }

    if (parts.isEmpty()) {
        return QString(tr("The setting this mapping changes: %1")).arg(mapping.m_setting);
    }

    return QString(tr("%1 — %2")).arg(mapping.m_setting, parts.join(": "));
}

QString MIDIControllerGUI::modeText(const MIDIControllerMapping& mapping) const
{
    if (mapping.m_target == TargetCommand) {
        return "\u2014";
    }

    switch (mapping.m_mode)
    {
    case ModeStepUp: return tr("Step up");
    case ModeStepDown: return tr("Step down");
    case ModeRelative: return tr("Relative");
    case ModeAbsolute: return tr("Absolute");
    default: return tr("Toggle");
    }
}

QString MIDIControllerGUI::stepText(const MIDIControllerMapping& mapping) const
{
    if (mapping.m_mode == ModeAbsolute)
    {
        return QString("%1 \u2013 %2")
            .arg(formatNumber(mapping.m_rangeMin))
            .arg(formatNumber(mapping.m_rangeMax));
    }
    if ((mapping.m_target == TargetCommand) || (mapping.m_mode == ModeToggle)) {
        return "\u2014";
    }
    return formatNumber(mapping.m_step);
}

QString MIDIControllerGUI::firedText(const MIDIControllerMapping& mapping, int value) const
{
    QString body;

    if (mapping.m_target == TargetCommand)
    {
        if (mapping.m_setting == "DeviceRunStop") {
            body = tr("Device start/stop");
        } else if (mapping.m_setting == "TargetNext") {
            body = tr("Target next");
        } else if (mapping.m_setting == "TargetPrev") {
            body = tr("Target prev");
        } else {
            body = commandText(mapping.m_setting);
        }
    }
    else
    {
        const QString step = formatNumber(mapping.m_step);

        switch (mapping.m_mode)
        {
        case ModeToggle:
            body = QString(tr("%1 \u2192 %2")).arg(mapping.m_setting).arg(value != 0 ? tr("on") : tr("off"));
            break;
        case ModeStepUp:
        case ModeStepDown:
        {
            // value is the number of coalesced presses, negative when stepping down
            const double total = value * mapping.m_step;
            const QString totalText = formatNumber(qAbs(total));
            body = (total < 0.0)
                ? QString(tr("%1 \u2212%2")).arg(mapping.m_setting).arg(totalText)
                : QString(tr("%1 +%2")).arg(mapping.m_setting).arg(totalText);
            break;
        }
        case ModeRelative:
        {
            const QString deltaText = value > 0 ? QString(tr("+%1")).arg(value) : QString::number(value);
            const double product = value * mapping.m_step;
            QString productText = formatNumber(product);
            if (product > 0) {
                productText = tr("+") + productText;
            }
            body = QString(tr("%1 %2 \u00d7 %3 = %4")).arg(mapping.m_setting, deltaText, step, productText);
            break;
        }
        case ModeAbsolute:
        {
            double ratio;

            switch (mapping.m_kind)
            {
            case 1: ratio = (value - 1) / 126.0; break; // note velocity 1..127
            case 6: ratio = value / 16383.0; break;      // pitch bend 0..16383
            default: ratio = value / 127.0; break;       // cc, pressure, program number 0..127
            }

            ratio = qBound(0.0, ratio, 1.0);
            double result = mapping.m_rangeMin + (mapping.m_rangeMax - mapping.m_rangeMin) * ratio;
            const bool integral = (mapping.m_rangeMin == std::floor(mapping.m_rangeMin))
                && (mapping.m_rangeMax == std::floor(mapping.m_rangeMax));
            if (integral) {
                result = std::round(result);
            }
            body = QString(tr("%1 = %2")).arg(mapping.m_setting, formatNumber(result));
            break;
        }
        default:
            body = mapping.m_setting;
            break;
        }
    }

    if ((mapping.m_event == EventRelease) && (mapping.m_mode != ModeRelative)) {
        return QString(tr("released: %1")).arg(body);
    }
    return body;
}

QString MIDIControllerGUI::channelText() const
{
    const QPoint channel = currentChannelPoint(m_settings);

    if (channel.x() < 0 || channel.y() < 0) {
        return "no channel";
    }

    return channelTargetLabel(MainCore::instance()->getDeviceSets(), channel.x(), channel.y());
}

void MIDIControllerGUI::rebuildTable()
{
    ui->mappingsTable->setRowCount(m_settings.m_mappings.size());

    for (int row = 0; row < m_settings.m_mappings.size(); row++)
    {
        const MIDIControllerMapping& mapping = m_settings.m_mappings[row];

        ui->mappingsTable->setItem(row, ColControl,
            textItem(controlText(mapping),
                tr("The MIDI control of this mapping; (on release) marks a mapping that acts when the control is released; right-click the row to forget it or remove the mapping")));
        ui->mappingsTable->setItem(row, ColTarget,
            textItem(targetText(mapping),
                tr("What the control drives: the selected device, the selected channel, or a command")));
        ui->mappingsTable->setItem(row, ColSetting,
            textItem(settingText(mapping), settingTooltip(mapping)));
        ui->mappingsTable->setItem(row, ColMode,
            textItem(modeText(mapping),
                tr("What one control event does: toggle, step up, step down, relative wheel, or nothing for a command")));
        ui->mappingsTable->setItem(row, ColStep,
            textItem(stepText(mapping),
                tr("How far one step changes the setting (or, in Absolute mode, the From and To values the control position spans), in the setting's own units")));
    }
}

void MIDIControllerGUI::updateRow(int row)
{
    if ((row < 0) || (row >= m_settings.m_mappings.size()) || (row >= ui->mappingsTable->rowCount())) {
        return;
    }

    const MIDIControllerMapping& mapping = m_settings.m_mappings[row];

    if (QTableWidgetItem *item = ui->mappingsTable->item(row, ColTarget)) {
        item->setText(targetText(mapping));
    }
    if (QTableWidgetItem *item = ui->mappingsTable->item(row, ColSetting)) {
        item->setText(settingText(mapping));
        item->setToolTip(settingTooltip(mapping));
    }
    if (QTableWidgetItem *item = ui->mappingsTable->item(row, ColMode)) {
        item->setText(modeText(mapping));
    }
    if (QTableWidgetItem *item = ui->mappingsTable->item(row, ColStep)) {
        item->setText(stepText(mapping));
    }
    if (QTableWidgetItem *item = ui->mappingsTable->item(row, ColControl)) {
        item->setText(controlText(mapping));
    }
}

void MIDIControllerGUI::updateSummary()
{
    if (m_midiController && (m_midiController->getState() == Feature::StRunning))
    {
        const QStringList opened = m_midiController->getOpenedPorts();
        QString port;

        if (opened.isEmpty()) {
            port = m_settings.m_midiPorts.isEmpty()
                ? QString(tr("all inputs"))
                : m_settings.m_midiPorts.join(", ");
        } else {
            port = opened.join(", ");
        }

        ui->summary->setText(QString(tr("%1 \u2014 %2")).arg(port).arg(channelText()));
    }
    else if (m_midiController && (m_midiController->getState() == Feature::StError))
    {
        ui->summary->setText(m_midiController->getErrorMessage());
    }
    else
    {
        ui->summary->setText(tr("Stopped"));
    }
}

void MIDIControllerGUI::forgetControl(int row)
{
    if ((row < 0) || (row >= m_settings.m_mappings.size())) {
        return;
    }

    m_midiController->getInputMessageQueue()->push(MIDIController::MsgClearBinding::create(row));
    updateSummary();
}

void MIDIControllerGUI::removeMapping(int row)
{
    if ((row < 0) || (row >= m_settings.m_mappings.size())) {
        return;
    }

    m_settings.m_mappings.removeAt(row);
    ui->eventsTable->setRowCount(0); // the listed events hold mapping indices that just shifted
    m_settingsKeys.append("mappings");
    applySettings();
    rebuildTable();
    updateSummary();
}

void MIDIControllerGUI::addMapping()
{
    addMappingForControl(0, 0, 0);
}

void MIDIControllerGUI::addMappingForControl(int kind, int channel, int number)
{
    MIDIControllerMappingDialog dialog(m_settings, m_midiController, this, nullptr, kind, channel, number);
    m_addDialog = &dialog;
    const int result = dialog.exec();
    m_addDialog = nullptr;

    if (result != QDialog::Accepted) {
        return;
    }

    const MIDIControllerMapping mapping = dialog.getMapping();

    if (mapping.m_setting.isEmpty()) {
        return;
    }

    m_settings.m_mappings.append(mapping);
    m_settingsKeys.append("mappings");
    applySettings();
    rebuildTable();
}

void MIDIControllerGUI::addEvent(int kind, int channel, int number, int value,
        int mapping, int firedMapping, bool pending, int detail, bool applied, const QString& port)
{
    const QString time = QTime::currentTime().toString("hh:mm:ss.zzz");
    QString control = midiControlText(kind, channel, number);

    // with several inputs open, name the input the event came from so the monitor tells them apart
    if (!port.isEmpty() && m_midiController && (m_midiController->getOpenedPorts().size() > 1)) {
        control = QString(tr("%1 \u2014 %2")).arg(control, port);
    }
    const QString valueText = midiEventValueText(kind, value);
    QString resultText;
    QString baseResultText;
    QColor resultColor;
    bool hasMapping = false;

    if ((firedMapping >= 0) && (firedMapping < m_settings.m_mappings.size()))
    {
        baseResultText = firedText(m_settings.m_mappings[firedMapping], detail);
        resultText = baseResultText;
        hasMapping = true;

        if (!pending)
        {
            if (applied) {
                resultColor = QColor("#7ee787");
            } else {
                resultText += QString(tr(" \u2014 not applied"));
                resultColor = QColor("#ff7b72");
            }
        }
    }
    else if ((mapping >= 0) && (mapping < m_settings.m_mappings.size()))
    {
        const MIDIControllerMapping& map = m_settings.m_mappings[mapping];
        const QString name = (map.m_target == TargetCommand) ? commandText(map.m_setting) : map.m_setting;
        baseResultText = QString(tr("mapped to %1: no action")).arg(name);
        resultText = baseResultText;
        resultColor = QColor("#9aa0a6");
        hasMapping = true;
    }
    else
    {
        baseResultText = QString(tr("unmapped"));
        resultText = baseResultText;
        resultColor = QColor("#9aa0a6");
    }

    const QString tip = hasMapping
        ? QString(tr("Double-click to edit the mapping of this control"))
        : QString(tr("Double-click to add a mapping for this control"));
    const auto makeCell = [&tip](const QString& text) {
        QTableWidgetItem *item = new QTableWidgetItem(text);
        item->setFlags(item->flags() & ~Qt::ItemIsEditable);
        item->setToolTip(tip);
        return item;
    };

    const QScrollBar *bar = ui->eventsTable->verticalScrollBar();
    const bool atBottom = bar->value() >= bar->maximum() - 2;
    const int row = ui->eventsTable->rowCount();
    ui->eventsTable->insertRow(row);

    QTableWidgetItem *timeItem = makeCell(time);
    // edit the mapping that acted on the event, falling back to the first matching one
    timeItem->setData(EventMappingRole, (firedMapping >= 0) ? firedMapping : mapping);
    timeItem->setData(EventFiredRole, firedMapping);
    timeItem->setData(EventKindRole, kind);
    timeItem->setData(EventChannelRole, channel);
    timeItem->setData(EventNumberRole, number);
    timeItem->setData(EventPendingRole, pending);
    ui->eventsTable->setItem(row, EventColTime, timeItem);

    QTableWidgetItem *controlItem = makeCell(control);
    QTableWidgetItem *valueItem = makeCell(valueText);
    QTableWidgetItem *resultItem = makeCell(resultText);
    resultItem->setData(EventTextRole, baseResultText);

    if (hasMapping) {
        if (resultColor.isValid()) {
            resultItem->setForeground(QBrush(resultColor));
        }
    } else {
        controlItem->setForeground(QBrush(resultColor));
        valueItem->setForeground(QBrush(resultColor));
        resultItem->setForeground(QBrush(resultColor));
    }

    ui->eventsTable->setItem(row, EventColControl, controlItem);
    ui->eventsTable->setItem(row, EventColValue, valueItem);
    ui->eventsTable->setItem(row, EventColResult, resultItem);

    while (ui->eventsTable->rowCount() > 100) {
        ui->eventsTable->removeRow(0);
    }

    if (atBottom) {
        ui->eventsTable->scrollToBottom();
    }
}

void MIDIControllerGUI::openEventSettings(int row)
{
    QTableWidgetItem *info = ui->eventsTable->item(row, EventColTime);

    if (!info) {
        return;
    }

    const int mapping = info->data(EventMappingRole).toInt();

    if ((mapping >= 0) && (mapping < m_settings.m_mappings.size()))
    {
        editMapping(mapping);
        return;
    }

    const int kind = info->data(EventKindRole).toInt();
    const int channel = info->data(EventChannelRole).toInt();
    const int number = info->data(EventNumberRole).toInt();

    if (kind <= 0) {
        return;
    }

    addMappingForControl(kind, channel, number);
}

void MIDIControllerGUI::editMapping(int row)
{
    if ((row < 0) || (row >= m_settings.m_mappings.size())) {
        return;
    }

    MIDIControllerMappingDialog dialog(m_settings, m_midiController, this, &m_settings.m_mappings[row]);
    m_addDialog = &dialog;
    const int result = dialog.exec();
    m_addDialog = nullptr;

    if ((result != QDialog::Accepted) || (row >= m_settings.m_mappings.size())) {
        return;
    }

    const MIDIControllerMapping mapping = dialog.getMapping();

    if (mapping.m_setting.isEmpty()) {
        return;
    }

    m_settings.m_mappings[row] = mapping;
    m_settingsKeys.append("mappings");
    applySettings();
    rebuildTable();
}

void MIDIControllerGUI::onStartStop(bool checked)
{
    if (!m_doApplySettings) {
        return;
    }
    MIDIController::MsgStartStop *message = MIDIController::MsgStartStop::create(checked);
    m_midiController->getInputMessageQueue()->push(message);
}

void MIDIControllerGUI::openSettings()
{
    MIDIControllerDialog dialog(m_settings, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    MIDIControllerSettings updated = m_settings;
    dialog.getSettings(updated);

    if (updated.m_midiPorts != m_settings.m_midiPorts) {
        m_settingsKeys.append("midiPorts");
    }
    if (updated.m_relativeFormat != m_settings.m_relativeFormat) {
        m_settingsKeys.append("relativeFormat");
    }

    m_settings.m_midiPorts = updated.m_midiPorts;
    m_settings.m_relativeFormat = updated.m_relativeFormat;

    if (!m_settingsKeys.isEmpty()) {
        applySettings();
    }
    updateSummary();
}

void MIDIControllerGUI::updateFeatureState()
{
    updateStartStopButton(ui->startStop);
    updateSummary();
}
