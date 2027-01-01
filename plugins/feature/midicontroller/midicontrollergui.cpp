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
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QJsonObject>
#include <QJsonValue>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QSet>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPoint>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSize>
#include <QStringListModel>
#include <QTableWidget>
#include <QTextStream>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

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
QTableWidget *makeTable(QWidget *parent, const QStringList& headers)
{
    QTableWidget *table = new QTableWidget(0, headers.size(), parent);

    table->setHorizontalHeaderLabels(headers);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(26);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->horizontalHeader()->setFixedHeight(26);
    table->horizontalHeader()->setStretchLastSection(false);
    table->setMinimumWidth(0);
    return table;
}

QToolButton *iconButton(QWidget *parent, const QString& icon, const QString& tip)
{
    QToolButton *button = new QToolButton(parent);

    button->setIcon(QIcon(icon));
    button->setToolTip(tip);
    return button;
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
    m_settings(settings),
    m_midiPorts(nullptr),
    m_ccFormat(nullptr)
{
    setWindowTitle(tr("MIDI controller options"));

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(3, 3, 3, 3);

    QFormLayout *form = new QFormLayout();
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(form);

    // the MIDI inputs, ticked one or more, with a refresh that keeps the ticks by name
    QWidget *midiRow = new QWidget(this);
    QVBoxLayout *midiLayout = new QVBoxLayout(midiRow);
    midiLayout->setContentsMargins(0, 0, 0, 0);
    midiLayout->setSpacing(3);
    m_midiPorts = new QListWidget(midiRow);
    m_midiPorts->setMaximumHeight(110);
    m_midiPorts->setToolTip(tr("The MIDI inputs the controller listens to: tick one or more; a controller may sit on one bus and another on the next. Refresh lists the inputs again and keeps the ticked ones by name. With none ticked the first available input is used."));
    midiLayout->addWidget(m_midiPorts);
    QToolButton *midiRefresh = new QToolButton(midiRow);
    midiRefresh->setText(tr("Refresh"));
    midiRefresh->setToolTip(tr("List the MIDI inputs again"));
    midiLayout->addWidget(midiRefresh, 0, Qt::AlignLeft);
    form->addRow(tr("MIDI Inputs"), midiRow);
    connect(midiRefresh, &QToolButton::clicked, this, &MIDIControllerDialog::refreshMidiPorts);

    // how an endless knob is encoded
    m_ccFormat = new QComboBox(this);
    m_ccFormat->addItem(tr("1/127 (Numark)"));
    m_ccFormat->addItem(tr("Binary offset (64 = centre)"));
    m_ccFormat->addItem(tr("Two's complement (127 = -1)"));
    m_ccFormat->setToolTip(tr("How an endless knob reports its turning: Numark 1/127 sends 1 for one step right and 127 for one step left; binary offset sends 65 for right, 63 for left, and 64 does nothing; two's complement sends 1 for right, 127 for left, and 127 is -1"));
    form->addRow(tr("CC format"), m_ccFormat);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    fillMidiPorts(m_settings.m_midiPorts);
    const int formatIndex = (m_settings.m_relativeFormat >= 0 && m_settings.m_relativeFormat < m_ccFormat->count())
        ? m_settings.m_relativeFormat : 0;
    m_ccFormat->setCurrentIndex(formatIndex);
}

void MIDIControllerDialog::getSettings(MIDIControllerSettings& settings) const
{
    settings.m_midiPorts = checkedPorts();
    settings.m_relativeFormat = m_ccFormat->currentIndex();
}

QStringList MIDIControllerDialog::checkedPorts() const
{
    QStringList ports;

    for (int i = 0; i < m_midiPorts->count(); i++)
    {
        const QListWidgetItem *item = m_midiPorts->item(i);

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
    m_midiPorts->clear();

    QStringList names = midiInputPorts();

    // remembered inputs that are not connected right now stay listed and ticked so OK does not lose them
    for (const QString& name : selected)
    {
        if (!name.isEmpty() && !names.contains(name)) {
            names.append(name);
        }
    }

    for (const QString& name : names)
    {
        QListWidgetItem *item = new QListWidgetItem(name, m_midiPorts);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(selected.contains(name) ? Qt::Checked : Qt::Unchecked);
    }

    if (names.isEmpty())
    {
        QListWidgetItem *item = new QListWidgetItem(tr("No MIDI inputs found"), m_midiPorts);
        item->setFlags(Qt::NoItemFlags);
    }
}

// ---- the add mapping dialog ----

MIDIControllerMappingDialog::MIDIControllerMappingDialog(const MIDIControllerSettings& settings, MIDIController* controller, QWidget* parent, const MIDIControllerMapping* existing, int capturedKind, int capturedChannel, int capturedNumber) :
    QDialog(parent),
    m_settings(settings),
    m_controller(controller),
    m_target(nullptr),
    m_deviceTarget(nullptr),
    m_channelTarget(nullptr),
    m_setting(nullptr),
    m_refresh(nullptr),
    m_mode(nullptr),
    m_event(nullptr),
    m_step(nullptr),
    m_rangeMin(nullptr),
    m_rangeMax(nullptr),
    m_clamp(nullptr),
    m_learnButton(nullptr),
    m_okButton(nullptr),
    m_settingCompleter(nullptr),
    m_settingCompleterModel(nullptr),
    m_settingDescription(nullptr),
    m_capturedKind(0),
    m_capturedChannel(0),
    m_capturedNumber(0),
    m_waiting(false)
{
    setWindowTitle(tr("Add mapping"));

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(3, 3, 3, 3);

    QFormLayout *form = new QFormLayout();
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(form);

    m_target = new QComboBox(this);
    m_target->addItem(tr("Device"), TargetDevice);
    m_target->addItem(tr("Channel"), TargetChannel);
    m_target->addItem(tr("Command"), TargetCommand);
    m_target->setToolTip(tr("What the control drives: the settings of the selected device, the settings of the selected channel, or one of the three commands (device start/stop, target next, target previous)"));
    form->addRow(tr("Target"), m_target);

    m_deviceTarget = new QComboBox(this);
    m_deviceTarget->setToolTip(tr("The device set this mapping drives. Current selection uses the current target device set (the first available one by default); a fixed device set pins the mapping to it so different mappings can drive different device sets"));
    form->addRow(tr("Device set"), m_deviceTarget);

    m_channelTarget = new QComboBox(this);
    m_channelTarget->setToolTip(tr("The channel this mapping drives. Current selection uses the current target channel (the first available one by default); a fixed channel lets different mappings drive different channels"));
    form->addRow(tr("Channel"), m_channelTarget);

    QWidget *settingRow = new QWidget(this);
    QHBoxLayout *settingLayout = new QHBoxLayout(settingRow);
    settingLayout->setContentsMargins(0, 0, 0, 0);
    settingLayout->setSpacing(3);
    m_setting = new QComboBox(settingRow);
    m_setting->setEditable(true);
    m_setting->setInsertPolicy(QComboBox::NoInsert);
    m_setting->setToolTip(tr("The setting the control changes: pick one from the list of the selected device or channel, or type its settings key with autocomplete from the SDRangel WebAPI schema; Refresh reads the settings again"));
    m_settingCompleterModel = new QStringListModel(webapiSchemaSettingKeys(), this);
    m_settingCompleter = new QCompleter(m_settingCompleterModel, this);
    m_settingCompleter->setCaseSensitivity(Qt::CaseInsensitive);
    m_settingCompleter->setCompletionMode(QCompleter::PopupCompletion);
    m_settingCompleter->setFilterMode(Qt::MatchContains);
    m_setting->setCompleter(m_settingCompleter);
    m_setting->lineEdit()->installEventFilter(this);
    settingLayout->addWidget(m_setting, 1);
    m_refresh = new QToolButton(settingRow);
    m_refresh->setText(tr("Refresh"));
    m_refresh->setToolTip(tr("Read the settings of the selected device or channel again and list their numeric and boolean settings"));
    settingLayout->addWidget(m_refresh);
    form->addRow(tr("Setting"), settingRow);

    m_settingDescription = new QLabel(this);
    m_settingDescription->setWordWrap(true);
    m_settingDescription->setMinimumWidth(0);
    m_settingDescription->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_settingDescription->setToolTip(tr("What the setting key of the SDRangel WebAPI schema means; it describes the value the control changes"));
    form->addRow(QString(), m_settingDescription);

    m_mode = new QComboBox(this);
    m_mode->addItem(tr("Toggle"), ModeToggle);
    m_mode->addItem(tr("Step up"), ModeStepUp);
    m_mode->addItem(tr("Step down"), ModeStepDown);
    m_mode->addItem(tr("Relative wheel"), ModeRelative);
    m_mode->addItem(tr("Absolute"), ModeAbsolute);
    m_mode->setToolTip(tr("What the control does: Toggle flips a boolean setting, Step up and Step down move a numeric setting one step, Relative wheel moves it by the control's signed delta times the step, Absolute sets the setting from the control position between From and To (a fader, pedal or pad velocity)"));
    form->addRow(tr("Mode"), m_mode);

    m_step = new QDoubleSpinBox(this);
    m_step->setRange(0.0001, 1000000000.0);
    m_step->setDecimals(4);
    m_step->setValue(1.0);
    m_step->setToolTip(tr("How far one step of the control changes the setting, in the setting's own units, e.g. hertz for centerFrequency or decibels for gain; used by Step up, Step down and Relative wheel"));
    form->addRow(tr("Step"), m_step);

    m_rangeMin = new QDoubleSpinBox(this);
    m_rangeMin->setRange(-1.0e12, 1.0e12);
    m_rangeMin->setDecimals(4);
    m_rangeMin->setValue(0.0);
    m_rangeMin->setToolTip(tr("Absolute mode: the setting value written when the control is at its minimum, in the setting's own units. The control minimum is 0 on a controller or pedal, velocity 1 on a note pad, 0 for pitch bend and program number"));
    form->addRow(tr("From"), m_rangeMin);

    m_rangeMax = new QDoubleSpinBox(this);
    m_rangeMax->setRange(-1.0e12, 1.0e12);
    m_rangeMax->setDecimals(4);
    m_rangeMax->setValue(1.0);
    m_rangeMax->setToolTip(tr("Absolute mode: the setting value written when the control is at its maximum, in the setting's own units (127 on a controller or note pad, 16383 for pitch bend); enter From greater than To to invert the control"));
    form->addRow(tr("To"), m_rangeMax);

    m_clamp = new QCheckBox(tr("Keep inside the setting's schema range"), this);
    m_clamp->setChecked(true);
    m_clamp->setToolTip(tr("Keep the value written by this mapping inside the minimum and maximum of the setting's WebAPI schema; uncheck to write the computed value unchanged, e.g. when the schema range does not fit the device"));
    form->addRow(tr("Clamping"), m_clamp);

    m_learnButton = new QToolButton(this);
    m_learnButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    form->addRow(tr("Control"), m_learnButton);

    m_event = new QComboBox(this);
    m_event->addItem(tr("On press"), EventPress);
    m_event->addItem(tr("On release"), EventRelease);
    m_event->setToolTip(tr("When the control acts: On press fires when a note is struck (velocity above zero), a controller or pressure value reaches 64, pitch bend reaches the centre, or a program change is sent. On release fires on the way back: a note-off (or a note-on with velocity zero), a controller or pressure value falling below 64, or pitch bend leaving the centre. Relative wheel ignores this: every value it sends moves the setting."));
    form->addRow(tr("Trigger"), m_event);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(m_target, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MIDIControllerMappingDialog::targetChanged);
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MIDIControllerMappingDialog::modeChanged);
    connect(m_refresh, &QToolButton::clicked, this, &MIDIControllerMappingDialog::refreshSettings);
    connect(m_learnButton, &QToolButton::clicked, this, &MIDIControllerMappingDialog::toggleLearn);

    m_okButton = buttons->button(QDialogButtonBox::Ok);
    connect(m_setting, &QComboBox::editTextChanged, this, [this](const QString&) { updateOk(); updateSettingDescription(); });
    connect(m_setting, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updateOk(); updateSettingDescription(); });

    fillTargets(existing ? existing->m_deviceIndex : -1, existing ? existing->m_channelIndex : -1);
    connect(m_deviceTarget, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refreshSettings(); });
    connect(m_channelTarget, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refreshSettings(); });

    m_target->setCurrentIndex(0);
    targetChanged();

    if (existing)
    {
        setWindowTitle(tr("Edit mapping"));
        const int targetIndex = m_target->findData(existing->m_target);
        if (targetIndex >= 0) {
            m_target->setCurrentIndex(targetIndex);
        }
        targetChanged();

        if (existing->m_target == TargetCommand) {
            const int at = m_setting->findData(existing->m_setting);
            if (at >= 0) {
                m_setting->setCurrentIndex(at);
            }
        } else {
            fillSettings(existing->m_setting);
        }

        const int modeIndex = m_mode->findData(existing->m_mode);
        if (modeIndex >= 0) {
            m_mode->setCurrentIndex(modeIndex);
        }
        const int eventIndex = m_event->findData(existing->m_event);
        if (eventIndex >= 0) {
            m_event->setCurrentIndex(eventIndex);
        }
        if (existing->m_step > 0.0) {
            m_step->setValue(existing->m_step);
        }
        m_rangeMin->setValue(existing->m_rangeMin);
        m_rangeMax->setValue(existing->m_rangeMax);
        m_clamp->setChecked(existing->m_clamp);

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
        m_learnButton->setText(tr("Press a control\u2026"));
    } else if (!captured.isEmpty()) {
        m_learnButton->setText(captured);
    } else {
        m_learnButton->setText(tr("Learn\u2026"));
    }

    m_learnButton->setEnabled(m_controller != nullptr);
    m_learnButton->setToolTip(tr("Click Learn, then move or press the control on the MIDI controller that this mapping should use; the controller is started if it is not running yet. Click again or press Escape to cancel the learn."));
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
    if ((m_target->currentData().toInt() != TargetCommand) && !m_liveKeys.isEmpty()) {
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
    if (m_setting && (watched == m_setting->lineEdit())
        && ((event->type() == QEvent::MouseButtonPress) || (event->type() == QEvent::FocusIn)))
    {
        // select the whole key on click or focus so typing replaces it instead of appending
        QLineEdit *edit = m_setting->lineEdit();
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
    if (m_target->currentData().toInt() == TargetCommand) {
        return m_setting->currentData().toString();
    }

    QString text = m_setting->currentText().trimmed();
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
    mapping.m_target = m_target->currentData().toInt();
    mapping.m_setting = currentSettingKey();
    mapping.m_deviceIndex = -1;
    mapping.m_channelIndex = -1;

    if (mapping.m_target == TargetDevice)
    {
        mapping.m_deviceIndex = m_deviceTarget->currentData().toInt();
    }
    else if (mapping.m_target == TargetChannel)
    {
        const QPoint fixed = m_channelTarget->currentData().toPoint();
        if (fixed.x() >= 0)
        {
            mapping.m_deviceIndex = fixed.x();
            mapping.m_channelIndex = fixed.y();
        }
        else
        {
            mapping.m_deviceIndex = m_deviceTarget->currentData().toInt();
        }
    }

    mapping.m_rangeMin = m_rangeMin->value();
    mapping.m_rangeMax = m_rangeMax->value();

    if (mapping.m_target == TargetCommand)
    {
        mapping.m_mode = ModeToggle;
        mapping.m_event = m_event->currentData().toInt();
        mapping.m_step = 0.0;
        mapping.m_clamp = true;
    }
    else
    {
        mapping.m_mode = m_mode->currentData().toInt();
        const bool noEdge = (mapping.m_mode == ModeRelative) || (mapping.m_mode == ModeAbsolute);
        mapping.m_event = noEdge ? EventPress : m_event->currentData().toInt();
        mapping.m_step = ((mapping.m_mode == ModeToggle) || (mapping.m_mode == ModeAbsolute))
            ? 0.0 : m_step->value();
        mapping.m_clamp = m_clamp->isChecked();
    }

    return mapping;
}

void MIDIControllerMappingDialog::fillTargets(int deviceIndex, int channelIndex)
{
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();

    const int currentDevice = currentDeviceIndex(m_settings);
    const QPoint currentChannel = currentChannelPoint(m_settings);

    m_deviceTarget->addItem(QString(tr("Current selection (%1)"))
        .arg((currentDevice >= 0) ? deviceTargetLabel(deviceSets, currentDevice) : QString(tr("none"))), -1);
    m_channelTarget->addItem(QString(tr("Current selection (%1)"))
        .arg((currentChannel.x() >= 0) ? channelTargetLabel(deviceSets, currentChannel.x(), currentChannel.y()) : QString(tr("none"))),
        QPoint(-1, -1));

    for (std::size_t di = 0; di < deviceSets.size(); di++)
    {
        DeviceSet *deviceSet = deviceSets[di];
        if (!deviceSet) {
            continue;
        }

        m_deviceTarget->addItem(deviceTargetLabel(deviceSets, static_cast<int>(di)), static_cast<int>(di));

        for (int ci = 0; ci < deviceSet->getNumberOfChannels(); ci++)
        {
            if (!deviceSet->getChannelAt(ci)) {
                continue;
            }
            m_channelTarget->addItem(channelTargetLabel(deviceSets, static_cast<int>(di), ci),
                QPoint(static_cast<int>(di), ci));
        }
    }

    if ((deviceIndex >= 0) && (m_deviceTarget->findData(deviceIndex) < 0)) {
        // the pinned device set is not there right now: keep it selectable so editing does not lose it
        m_deviceTarget->addItem(QString(tr("%1 (not present)")).arg(deviceTargetLabel(deviceSets, deviceIndex)), deviceIndex);
    }

    const int deviceAt = m_deviceTarget->findData(deviceIndex);
    m_deviceTarget->setCurrentIndex(deviceAt >= 0 ? deviceAt : 0);

    if ((deviceIndex >= 0) && (channelIndex >= 0) && (m_channelTarget->findData(QPoint(deviceIndex, channelIndex)) < 0)) {
        m_channelTarget->addItem(QString(tr("%1 (not present)")).arg(channelTargetLabel(deviceSets, deviceIndex, channelIndex)),
            QPoint(deviceIndex, channelIndex));
    }

    const int channelAt = ((deviceIndex >= 0) && (channelIndex >= 0))
        ? m_channelTarget->findData(QPoint(deviceIndex, channelIndex)) : -1;
    m_channelTarget->setCurrentIndex(channelAt >= 0 ? channelAt : 0);
}

void MIDIControllerMappingDialog::resolvedTarget(int& deviceIndex, int& channelIndex) const
{
    const int target = m_target->currentData().toInt();
    const QPoint currentChannel = currentChannelPoint(m_settings);
    const int fixedDevice = m_deviceTarget->currentData().toInt();

    deviceIndex = (fixedDevice >= 0) ? fixedDevice : currentDeviceIndex(m_settings);
    channelIndex = currentChannel.y();

    if (target == TargetChannel)
    {
        const QPoint fixed = m_channelTarget->currentData().toPoint();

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
    const int target = m_target->currentData().toInt();

    m_deviceTarget->setEnabled(target != TargetCommand);
    m_channelTarget->setEnabled(target == TargetChannel);
    m_clamp->setEnabled(target != TargetCommand);

    m_setting->blockSignals(true);
    m_setting->clear();

    if (target == TargetCommand)
    {
        m_liveKeys.clear();
        // keep the completer installed and the combo editable: toggling editable off would
        // destroy the line edit, and detaching the completer serves no purpose here
        m_setting->lineEdit()->setReadOnly(true);
        m_setting->addItem(tr("Device start/stop"), "DeviceRunStop");
        m_setting->addItem(tr("Target next"), "TargetNext");
        m_setting->addItem(tr("Target previous"), "TargetPrev");
        m_setting->setToolTip(tr("The command the control runs: start or stop the selected device set, or cycle the selected channel forward or backward through all channels"));
        m_refresh->setEnabled(false);
        m_mode->setEnabled(false);
    }
    else
    {
        m_setting->lineEdit()->setReadOnly(false);
        m_setting->setToolTip(tr("The setting the control changes: pick one from the list of the selected device or channel, or type its settings key with autocomplete from the live settings (WebAPI schema when no live target is available); Refresh reads the settings again"));
        m_refresh->setEnabled(true);
        m_mode->setEnabled(true);
        fillSettings(QString());
    }

    m_setting->blockSignals(false);
    updateStepEnabled();
    updateSettingDescription();
    updateOk();
}

void MIDIControllerMappingDialog::updateSettingDescription()
{
    if (!m_settingDescription) {
        return;
    }

    if (m_target->currentData().toInt() == TargetCommand) {
        m_settingDescription->setText(QString());
        return;
    }

    const int target = m_target->currentData().toInt();
    int deviceIndex = m_settings.m_deviceIndex;
    int channelIndex = m_settings.m_channelIndex;
    resolvedTarget(deviceIndex, channelIndex);

    if (m_liveKeys.isEmpty())
    {
        const bool device = target == TargetDevice;
        const QString where = device
            ? QString(tr("R%1")).arg(deviceIndex)
            : QString(tr("R%1:%2")).arg(deviceIndex).arg(channelIndex);
        m_settingDescription->setText(QString(tr("No live settings: no %1 is available at %2. Add or select a %1 (Options) first, then pick one of its settings from the list."))
            .arg(device ? tr("device") : tr("channel"))
            .arg(where));
        return;
    }

    const QString key = currentSettingKey();

    if (key.isEmpty()) {
        m_settingDescription->setText(QString());
        return;
    }

    if (!m_liveKeys.contains(key))
    {
        const QString where = (target == TargetDevice) ? tr("device") : tr("channel");
        m_settingDescription->setText(QString(tr("\"%1\" is not a setting of the selected %2: pick one from the list")).arg(key).arg(where));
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

    m_settingDescription->setText(text);
}

void MIDIControllerMappingDialog::modeChanged()
{
    updateStepEnabled();
}

void MIDIControllerMappingDialog::updateStepEnabled()
{
    const bool command = m_target->currentData().toInt() == TargetCommand;
    const int mode = m_mode->currentData().toInt();
    const bool toggle = mode == ModeToggle;
    const bool relative = mode == ModeRelative;
    const bool absolute = mode == ModeAbsolute;

    // the relative wheel and the absolute fader act on every value, a program change has
    // no release and no value range
    const bool programChange = m_capturedKind == 4;

    m_step->setEnabled(!command && !toggle && !absolute);
    m_rangeMin->setEnabled(!command && absolute && !programChange);
    m_rangeMax->setEnabled(!command && absolute && !programChange);

    if (relative || absolute || programChange) {
        m_event->setCurrentIndex(0);
    }
    m_event->setEnabled(!relative && !absolute && !programChange);
}

void MIDIControllerMappingDialog::refreshSettings()
{
    const QString keep = currentSettingKey();

    m_setting->blockSignals(true);
    fillSettings(keep);
    m_setting->blockSignals(false);
    emit m_setting->editTextChanged(m_setting->currentText());
    updateSettingDescription();
    updateOk();
}

void MIDIControllerMappingDialog::fillSettings(const QString& keepKey)
{
    m_setting->clear();

    QStringList entries;
    int deviceIndex = m_settings.m_deviceIndex;
    int channelIndex = m_settings.m_channelIndex;
    resolvedTarget(deviceIndex, channelIndex);
    const std::vector<DeviceSet*>& deviceSets = MainCore::instance()->getDeviceSets();
    const bool deviceTarget = m_target->currentData().toInt() == TargetDevice;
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
    else if (m_target->currentData().toInt() == TargetChannel)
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
    m_setting->addItems(entries);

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
        m_setting->lineEdit()->setPlaceholderText(tr("No live settings here — type or pick a setting key (autocomplete available)"));
    } else {
        m_setting->lineEdit()->setPlaceholderText(tr("Pick a setting or type its key"));
    }

    if (!keepKey.isEmpty())
    {
        m_setting->setEditText(keepKey);
        return;
    }

    if (m_setting->count() > 0) {
        m_setting->setCurrentIndex(0);
    } else {
        m_setting->setEditText(QString());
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
    m_events->setRowCount(0);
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
        m_events->setRowCount(0);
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
            m_events->setRowCount(0); // the mapping indices stored by the listed events changed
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
        for (int r = m_events->rowCount() - 1; r >= 0; r--)
        {
            QTableWidgetItem *info = m_events->item(r, EventColTime);
            QTableWidgetItem *result = m_events->item(r, EventColResult);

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
	m_pluginAPI(pluginAPI),
    m_featureUISet(featureUISet),
    m_midiController(nullptr),
	m_doApplySettings(true),
    m_addDialog(nullptr),
    m_mappingsTable(nullptr),
    m_addMapping(nullptr)
{
    m_feature = feature;
	setAttribute(Qt::WA_DeleteOnClose, true);
    m_helpURL = "plugins/feature/midicontroller/readme.md";

    buildUI();

    RollupContents *rollupContents = getRollupContents();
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
}

void MIDIControllerGUI::buildUI()
{
    RollupContents *rollupContents = getRollupContents();
    QWidget *main = new QWidget(rollupContents);
    main->setObjectName("midicontroller");
    main->setWindowTitle(tr("MIDI Controller"));
    QVBoxLayout *layout = new QVBoxLayout(main);
    layout->setContentsMargins(3, 3, 3, 3);

    // start/stop, what is going on in plain words, the options
    QHBoxLayout *top = new QHBoxLayout();
    m_startStop = new ButtonSwitch(main);
    QIcon startStop;
    startStop.addFile(":/play.png", QSize(16, 16), QIcon::Normal, QIcon::Off);
    startStop.addFile(":/stop.png", QSize(16, 16), QIcon::Normal, QIcon::On);
    m_startStop->setIcon(startStop);
    m_startStop->setToolTip(tr("Start or stop the MIDI controller: open the MIDI input and apply the learnt controls"));
    top->addWidget(m_startStop);
    m_summary = new QLabel(tr("Stopped"), main);
    m_summary->setWordWrap(true);
    m_summary->setMinimumWidth(0);
    m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_summary->setToolTip(tr("Start or stop the MIDI controller: open the MIDI input and apply the learnt controls"));
    top->addWidget(m_summary, 1);
    m_options = iconButton(main, ":/listing.png", tr("Options of the MIDI controller"));
    top->addWidget(m_options);
    layout->addLayout(top);

    // the mappings: one row per control, learnt or not
    m_mappingsTable = makeTable(main, {tr("Control"), tr("Target"), tr("Setting"), tr("Mode"), tr("Step / range")});
    m_mappingsTable->horizontalHeader()->setSectionResizeMode(ColControl, QHeaderView::ResizeToContents);
    m_mappingsTable->horizontalHeader()->setSectionResizeMode(ColTarget, QHeaderView::ResizeToContents);
    m_mappingsTable->horizontalHeader()->setSectionResizeMode(ColSetting, QHeaderView::Stretch);
    m_mappingsTable->horizontalHeader()->setSectionResizeMode(ColMode, QHeaderView::ResizeToContents);
    m_mappingsTable->horizontalHeader()->setSectionResizeMode(ColStep, QHeaderView::ResizeToContents);
    m_mappingsTable->horizontalHeader()->setStretchLastSection(false);
    m_mappingsTable->setMinimumHeight(26 + 26 * 6);
    m_mappingsTable->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_mappingsTable, 1);

    // Forget the control or remove the mapping on a row: right click the row
    m_mappingsTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_mappingsTable, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int row = m_mappingsTable->rowAt(pos.y());
        if (row < 0) {
            return;
        }
        QMenu menu(this);
        menu.addAction(tr("Edit mapping\u2026"), this, [this, row]() { editMapping(row); });
        menu.addAction(tr("Forget the control"), this, [this, row]() { forgetControl(row); });
        menu.addAction(tr("Remove mapping"), this, [this, row]() { removeMapping(row); });
        menu.exec(m_mappingsTable->viewport()->mapToGlobal(pos));
    });
    connect(m_mappingsTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { editMapping(row); });

    QHBoxLayout *addRow = new QHBoxLayout();
    m_addMapping = new QToolButton(main);
    m_addMapping->setText(tr("Add mapping\u2026"));
    m_addMapping->setToolTip(tr("Add a mapping: choose what it drives, the setting and how a control event changes it, then click Learn in the dialog and move the control"));
    addRow->addWidget(m_addMapping);
    addRow->addStretch(1);
    layout->addLayout(addRow);
    connect(m_addMapping, &QToolButton::clicked, this, &MIDIControllerGUI::addMapping);

    main->setMinimumWidth(460);
    main->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    connect(m_startStop, &ButtonSwitch::toggled, this, &MIDIControllerGUI::onStartStop);
    connect(m_options, &QToolButton::clicked, this, &MIDIControllerGUI::openSettings);

    // the last MIDI events, mapped and unmapped, in a collapsible section of its own
    QWidget *eventsSection = new QWidget(rollupContents);
    eventsSection->setObjectName("events");
    eventsSection->setWindowTitle(tr("Last events"));
    QVBoxLayout *eventsLayout = new QVBoxLayout(eventsSection);
    eventsLayout->setContentsMargins(3, 3, 3, 3);
    m_events = makeTable(eventsSection, {tr("Time"), tr("Control"), tr("Value"), tr("Result")});
    m_events->horizontalHeader()->setSectionResizeMode(EventColTime, QHeaderView::ResizeToContents);
    m_events->horizontalHeader()->setSectionResizeMode(EventColControl, QHeaderView::ResizeToContents);
    m_events->horizontalHeader()->setSectionResizeMode(EventColValue, QHeaderView::ResizeToContents);
    m_events->horizontalHeader()->setSectionResizeMode(EventColResult, QHeaderView::Stretch);
    m_events->horizontalHeader()->setStretchLastSection(false);
    m_events->setShowGrid(false);
    m_events->setFixedHeight(26 + 26 * 5 + 4);
    m_events->setToolTip(tr("The last MIDI controls received, mapped and unmapped, with their value and what they did. Double-click an event to edit its mapping or to add a mapping for an unmapped control"));
    eventsLayout->addWidget(m_events);
    eventsSection->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(m_events, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { openEventSettings(row); });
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
    m_mappingsTable->setRowCount(m_settings.m_mappings.size());

    for (int row = 0; row < m_settings.m_mappings.size(); row++)
    {
        const MIDIControllerMapping& mapping = m_settings.m_mappings[row];

        m_mappingsTable->setItem(row, ColControl,
            textItem(controlText(mapping),
                tr("The MIDI control of this mapping; (on release) marks a mapping that acts when the control is released; right-click the row to forget it or remove the mapping")));
        m_mappingsTable->setItem(row, ColTarget,
            textItem(targetText(mapping),
                tr("What the control drives: the selected device, the selected channel, or a command")));
        m_mappingsTable->setItem(row, ColSetting,
            textItem(settingText(mapping), settingTooltip(mapping)));
        m_mappingsTable->setItem(row, ColMode,
            textItem(modeText(mapping),
                tr("What one control event does: toggle, step up, step down, relative wheel, or nothing for a command")));
        m_mappingsTable->setItem(row, ColStep,
            textItem(stepText(mapping),
                tr("How far one step changes the setting (or, in Absolute mode, the From and To values the control position spans), in the setting's own units")));
    }
}

void MIDIControllerGUI::updateRow(int row)
{
    if ((row < 0) || (row >= m_settings.m_mappings.size()) || (row >= m_mappingsTable->rowCount())) {
        return;
    }

    const MIDIControllerMapping& mapping = m_settings.m_mappings[row];

    if (QTableWidgetItem *item = m_mappingsTable->item(row, ColTarget)) {
        item->setText(targetText(mapping));
    }
    if (QTableWidgetItem *item = m_mappingsTable->item(row, ColSetting)) {
        item->setText(settingText(mapping));
        item->setToolTip(settingTooltip(mapping));
    }
    if (QTableWidgetItem *item = m_mappingsTable->item(row, ColMode)) {
        item->setText(modeText(mapping));
    }
    if (QTableWidgetItem *item = m_mappingsTable->item(row, ColStep)) {
        item->setText(stepText(mapping));
    }
    if (QTableWidgetItem *item = m_mappingsTable->item(row, ColControl)) {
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
                ? QString(tr("first available input"))
                : m_settings.m_midiPorts.join(", ");
        } else {
            port = opened.join(", ");
        }

        m_summary->setText(QString(tr("%1 \u2014 %2")).arg(port).arg(channelText()));
    }
    else if (m_midiController && (m_midiController->getState() == Feature::StError))
    {
        m_summary->setText(m_midiController->getErrorMessage());
    }
    else
    {
        m_summary->setText(tr("Stopped"));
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
    m_events->setRowCount(0); // the listed events hold mapping indices that just shifted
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

    const QScrollBar *bar = m_events->verticalScrollBar();
    const bool atBottom = bar->value() >= bar->maximum() - 2;
    const int row = m_events->rowCount();
    m_events->insertRow(row);

    QTableWidgetItem *timeItem = makeCell(time);
    // edit the mapping that acted on the event, falling back to the first matching one
    timeItem->setData(EventMappingRole, (firedMapping >= 0) ? firedMapping : mapping);
    timeItem->setData(EventFiredRole, firedMapping);
    timeItem->setData(EventKindRole, kind);
    timeItem->setData(EventChannelRole, channel);
    timeItem->setData(EventNumberRole, number);
    timeItem->setData(EventPendingRole, pending);
    m_events->setItem(row, EventColTime, timeItem);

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

    m_events->setItem(row, EventColControl, controlItem);
    m_events->setItem(row, EventColValue, valueItem);
    m_events->setItem(row, EventColResult, resultItem);

    while (m_events->rowCount() > 100) {
        m_events->removeRow(0);
    }

    if (atBottom) {
        m_events->scrollToBottom();
    }
}

void MIDIControllerGUI::openEventSettings(int row)
{
    QTableWidgetItem *info = m_events->item(row, EventColTime);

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
    updateStartStopButton(m_startStop);
    updateSummary();
}
