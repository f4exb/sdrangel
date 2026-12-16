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

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "bfmdemodscadialog.h"

static QDoubleSpinBox *spin(QWidget *parent, double min, double max, double step, int decimals, const QString& suffix, const QString& toolTip)
{
    QDoubleSpinBox *box = new QDoubleSpinBox(parent);
    box->setRange(min, max);
    box->setSingleStep(step);
    box->setDecimals(decimals);
    box->setSuffix(suffix);
    box->setToolTip(toolTip);
    box->setKeyboardTracking(false);
    return box;
}

BFMDemodSCADialog::BFMDemodSCADialog(BFMDemodSettings& settings, int index, QWidget *parent) :
    QDialog(parent),
    m_settings(settings),
    m_index(index),
    m_initial(settings.m_sca[index])
{
    setWindowTitle(QString("SCA %1").arg(index + 1));
    QVBoxLayout *layout = new QVBoxLayout(this);

    m_status = new QLabel(this);
    m_status->setToolTip("Measurements of the subcarrier over the last second");
    layout->addWidget(m_status);

    QGridLayout *grid = new QGridLayout();
    layout->addLayout(grid);
    int row = 0;
    auto add = [&](const QString& label, QWidget *widget) {
        QLabel *name = new QLabel(label, this);
        name->setToolTip(widget->toolTip());
        grid->addWidget(name, row, 0);
        grid->addWidget(widget, row, 1);
        row++;
    };

    m_frequency = spin(this, 20.0, 99.0, 1.0, 1, " kHz", "Subcarrier frequency. Stations use 67 kHz and 92 kHz.");
    add("Frequency", m_frequency);
    m_deviation = spin(this, 1.0, 15.0, 0.5, 1, " kHz", "Rated deviation of the subcarrier, which gives audio at -6 dBFS. Stations use 6 kHz at 67 kHz (4 kHz when they also send RDS) and 5 kHz at 92 kHz.");
    add("Deviation", m_deviation);
    m_audioBandwidth = spin(this, 1.0, 10.0, 0.5, 1, " kHz", "Audio bandwidth. Stations use 5 kHz.");
    add("Audio bandwidth", m_audioBandwidth);
    m_emphasis = spin(this, 0.0, 300.0, 25.0, 0, " us", "De-emphasis time constant. There is no standard: stations use none up to about 150 us.");
    m_emphasis->setSpecialValueText("Flat");
    add("De-emphasis", m_emphasis);
    m_channel = new QComboBox(this);
    m_channel->addItems({"Both", "Left", "Right"});
    m_channel->setToolTip("Channel of the audio output device the mono subcarrier audio plays on. Two subcarriers can share one device, one on each channel.");
    add("Audio channel", m_channel);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, this);
    buttons->button(QDialogButtonBox::RestoreDefaults)->setText("Defaults");
    buttons->button(QDialogButtonBox::RestoreDefaults)->setToolTip("Default settings of this subcarrier. The audio device and channel are kept.");
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &BFMDemodSCADialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, &BFMDemodSCADialog::defaults);

    for (QDoubleSpinBox *box : {m_frequency, m_deviation, m_audioBandwidth, m_emphasis}) {
        connect(box, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { changed(); });
    }

    connect(m_channel, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { changed(); });

    setStatus(false, false, 0.0, 0.0, 0.0);
    display();
}

void BFMDemodSCADialog::setStatus(bool running, bool decoding, double injection, double offsetHz, double deviationRmsHz)
{
    if (!sca().m_subcarrier.m_enabled) {
        m_status->setText("Not decoding: switch the receiver on with its button");
    } else if (!running) {
        m_status->setText("Not decoding: the channel is stopped");
    } else if (!decoding) {
        m_status->setText("Not decoding: the device sample rate or the audio output sample rate is too low");
    } else {
        m_status->setText(QString("Injection %1 %, offset %2 Hz, deviation %3 kHz rms")
            .arg(injection, 0, 'f', 1)
            .arg(offsetHz, 0, 'f', 0)
            .arg(deviationRmsHz / 1000.0, 0, 'f', 1));
    }
}

void BFMDemodSCADialog::display()
{
    const BFMDemodSCASettings& s = sca();
    QSignalBlocker b1(m_frequency), b2(m_deviation), b3(m_audioBandwidth);
    QSignalBlocker b4(m_emphasis), b5(m_channel);
    m_frequency->setValue(s.m_subcarrier.m_frequency / 1000.0);
    m_deviation->setValue(s.m_subcarrier.m_deviation / 1000.0);
    m_audioBandwidth->setValue(s.m_subcarrier.m_audioBandwidth / 1000.0);
    m_emphasis->setValue(s.m_subcarrier.m_emphasis);
    m_channel->setCurrentIndex((int) s.m_audioChannel);
}

void BFMDemodSCADialog::reload()
{
    m_initial = sca();
    display();
}

void BFMDemodSCADialog::changed()
{
    BFMDemodSCASettings& s = sca();
    s.m_subcarrier.m_frequency = m_frequency->value() * 1000.0;
    s.m_subcarrier.m_deviation = m_deviation->value() * 1000.0;
    s.m_subcarrier.m_audioBandwidth = m_audioBandwidth->value() * 1000.0;
    s.m_subcarrier.m_emphasis = m_emphasis->value();
    s.m_audioChannel = (BFMDemodSCASettings::AudioChannel) m_channel->currentIndex();
    display();
    emit settingsChanged(QStringList({BFMDemodSettings::scaKey(m_index)}));
}

void BFMDemodSCADialog::defaults()
{
    BFMDemodSCASettings& s = sca();
    bool enabled = s.m_subcarrier.m_enabled;
    s.m_subcarrier.resetToDefaults(BFMDemodSettings::scaDefaultFrequency(m_index));
    s.m_subcarrier.m_enabled = enabled;
    display();
    emit settingsChanged(QStringList({BFMDemodSettings::scaKey(m_index)}));
}

void BFMDemodSCADialog::reject()
{
    // Only the settings of this dialog are restored; the switch, audio device and mute stay
    BFMDemodSCASettings restored = sca();
    restored.m_subcarrier = m_initial.m_subcarrier;
    restored.m_subcarrier.m_enabled = sca().m_subcarrier.m_enabled;
    restored.m_audioChannel = m_initial.m_audioChannel;

    if (restored.serialize() != sca().serialize())
    {
        sca() = restored;
        emit settingsChanged(QStringList({BFMDemodSettings::scaKey(m_index)}));
    }

    QDialog::reject();
}
