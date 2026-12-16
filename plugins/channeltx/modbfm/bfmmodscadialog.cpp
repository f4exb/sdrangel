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
#include <cmath>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "bfmmodscadialog.h"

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

BFMModSCADialog::BFMModSCADialog(BFMModSettings& settings, int index, QWidget *parent) :
    QDialog(parent),
    m_settings(settings),
    m_index(index),
    m_initial(settings.m_sca[index])
{
    setWindowTitle(QString("SCA %1").arg(index + 1));
    QVBoxLayout *layout = new QVBoxLayout(this);

    m_status = new QLabel(this);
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

    m_frequency = spin(this, 20.0, 99.0, 1.0, 1, " kHz", "Subcarrier frequency. Stations use 67 kHz and 92 kHz. With stereo, 47 CFR 73.319 allows 53 kHz to 99 kHz.");
    add("Frequency", m_frequency);
    m_deviation = spin(this, 1.0, 15.0, 0.5, 1, " kHz", "Rated deviation of the subcarrier, reached by a full scale audio input. Stations use 6 kHz at 67 kHz (4 kHz when they also send RDS) and 5 kHz at 92 kHz.");
    add("Deviation", m_deviation);
    m_injection = spin(this, 0.5, 30.0, 0.5, 1, " %", "Injection: the share of the FM deviation the subcarrier takes from the programme. Stations use 10 %.");
    add("Injection", m_injection);
    m_audioBandwidth = spin(this, 1.0, 10.0, 0.5, 1, " kHz", "Audio bandwidth. Stations use 5 kHz.");
    add("Audio bandwidth", m_audioBandwidth);
    m_emphasis = spin(this, 0.0, 300.0, 25.0, 0, " us", "Pre-emphasis time constant. There is no standard: stations use none up to about 150 us.");
    m_emphasis->setSpecialValueText("Flat");
    add("Pre-emphasis", m_emphasis);
    m_channel = new QComboBox(this);
    m_channel->addItems({"Mono", "Left", "Right"});
    m_channel->setToolTip("Channel of the audio input device or the file: left and right mixed, or the left or right one only");
    add("Audio channel", m_channel);
    m_toneFrequency = spin(this, 100.0, 10000.0, 100.0, 0, " Hz", "Frequency of the test tone");
    add("Tone", m_toneFrequency);
    m_toneLevel = spin(this, -60.0, 0.0, 1.0, 1, " dB", "Level of the test tone. 0 dB gives the rated deviation.");
    add("Tone level", m_toneLevel);

    m_warning = new QLabel(this);
    m_warning->setWordWrap(true);
    m_warning->setStyleSheet("QLabel { color : rgb(255,180,0); }");
    layout->addWidget(m_warning);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, this);
    buttons->button(QDialogButtonBox::RestoreDefaults)->setText("Defaults");
    buttons->button(QDialogButtonBox::RestoreDefaults)->setToolTip("Default frequency, deviation, injection, audio bandwidth and pre-emphasis of this subcarrier");
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &BFMModSCADialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, &BFMModSCADialog::defaults);

    for (QDoubleSpinBox *box : {m_frequency, m_deviation, m_injection, m_audioBandwidth, m_emphasis, m_toneFrequency, m_toneLevel}) {
        connect(box, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { changed(); });
    }

    connect(m_channel, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { changed(); });

    setStatus(false, false, 0.0);
    display();
}

void BFMModSCADialog::setStatus(bool running, bool transmitting, double peak)
{
    if (!sca().m_subcarrier.m_enabled) {
        m_status->setText("Not sent: switch the transmitter on with its button");
    } else if (!running) {
        m_status->setText("Not sent: the device is stopped");
    } else if (!transmitting) {
        m_status->setText("Not sent: the RF bandwidth or the sample rate of the audio input or the file is too low");
    } else {
        m_status->setText(QString("Sent, peak %1 % of the rated deviation").arg(peak * 100.0, 0, 'f', 0));
    }
}

void BFMModSCADialog::display()
{
    const BFMModSCASettings& s = sca();
    QSignalBlocker b1(m_frequency), b2(m_deviation), b3(m_injection), b4(m_audioBandwidth), b5(m_emphasis);
    QSignalBlocker b6(m_channel), b7(m_toneFrequency), b8(m_toneLevel);
    m_frequency->setValue(s.m_subcarrier.m_frequency / 1000.0);
    m_deviation->setValue(s.m_subcarrier.m_deviation / 1000.0);
    m_injection->setValue(s.m_subcarrier.m_injection);
    m_audioBandwidth->setValue(s.m_subcarrier.m_audioBandwidth / 1000.0);
    m_emphasis->setValue(s.m_subcarrier.m_emphasis);
    m_channel->setCurrentIndex((int) s.m_audioChannel);
    m_toneFrequency->setValue(s.m_toneFrequency);
    m_toneLevel->setValue(s.m_toneLevel);
    showWarnings();
}

// Shows the settings that break 47 CFR 73.319 or disturb the other signals of the multiplex
void BFMModSCADialog::showWarnings()
{
    QStringList warnings;
    const FMSubcarrierSettings& s = sca().m_subcarrier;

    // Carson's rule: twice the sum of the 75 kHz deviation and the highest frequency of the multiplex
    float highestExtent = 0.0f;

    for (int i = 0; i < BFMModSettings::m_nbSCA; i++)
    {
        if (m_settings.m_sca[i].m_subcarrier.m_enabled) {
            highestExtent = std::max(highestExtent, m_settings.m_sca[i].m_subcarrier.extent());
        }
    }

    const float carson = 2.0f * (75000.0f + highestExtent);

    if ((highestExtent > 0.0f) && (m_settings.m_rfBandwidth < carson)) {
        warnings.append(QString("RF bandwidth %1 kHz cuts the subcarriers: Carson's rule needs %2 kHz")
            .arg(m_settings.m_rfBandwidth / 1000.0, 0, 'f', 0).arg(carson / 1000.0, 0, 'f', 0));
    }

    if (m_settings.m_rdsActive && s.overlapsRDS()) {
        warnings.append(QString("+-%1 kHz at %2 kHz overlaps RDS at 57 kHz: lower the deviation or move the subcarrier")
            .arg(s.m_deviation / 1000.0, 0, 'f', 1).arg(s.m_frequency / 1000.0, 0, 'f', 1));
    }

    const float lowest = s.m_frequency - s.m_deviation;
    const float highest = s.m_frequency + s.m_deviation;

    if (m_settings.m_audioStereo && (lowest < 53000.0f)) {
        warnings.append(QString("The subcarrier swings down to %1 kHz, into the stereo band: 47 CFR 73.319 allows 53 kHz and above with stereo")
            .arg(lowest / 1000.0, 0, 'f', 1));
    }

    if (highest > 99000.0f) {
        warnings.append(QString("The subcarrier swings up to %1 kHz: 47 CFR 73.319 allows up to 99 kHz").arg(highest / 1000.0, 0, 'f', 1));
    }

    float total = 0.0f, above75 = 0.0f;

    for (int i = 0; i < BFMModSettings::m_nbSCA; i++)
    {
        const FMSubcarrierSettings& o = (i == m_index) ? s : m_settings.m_sca[i].m_subcarrier;

        if (o.m_enabled || (i == m_index))
        {
            total += o.m_injection;
            above75 += o.m_frequency > 75000.0f ? o.m_injection : 0.0f;
        }
    }

    float max = m_settings.m_audioStereo ? 20.0f : 30.0f;

    if (total > max + 1e-3f) {
        warnings.append(QString("Subcarriers together %1 %: 47 CFR 73.319 allows %2 % %3").arg(total, 0, 'f', 1).arg(max, 0, 'f', 0).arg(m_settings.m_audioStereo ? "with stereo" : "in mono"));
    }
    if (above75 > 10.0f + 1e-3f) {
        warnings.append(QString("Subcarriers above 75 kHz together %1 %: 47 CFR 73.319 allows 10 %").arg(above75, 0, 'f', 1));
    }

    m_warning->setText(warnings.join("\n"));
    m_warning->setVisible(!warnings.isEmpty());
}

void BFMModSCADialog::reload()
{
    m_initial = sca();
    display();
}

void BFMModSCADialog::changed()
{
    BFMModSCASettings& s = sca();
    s.m_subcarrier.m_frequency = m_frequency->value() * 1000.0;
    s.m_subcarrier.m_deviation = m_deviation->value() * 1000.0;
    s.m_subcarrier.m_injection = m_injection->value();
    s.m_subcarrier.m_audioBandwidth = m_audioBandwidth->value() * 1000.0;
    s.m_subcarrier.m_emphasis = m_emphasis->value();
    s.m_audioChannel = (BFMModSCASettings::AudioChannel) m_channel->currentIndex();
    s.m_toneFrequency = m_toneFrequency->value();
    s.m_toneLevel = m_toneLevel->value();
    display();
    emit settingsChanged(QStringList({BFMModSettings::scaKey(m_index)}));
}

void BFMModSCADialog::defaults()
{
    BFMModSCASettings& s = sca();
    bool enabled = s.m_subcarrier.m_enabled;
    s.m_subcarrier.resetToDefaults(BFMModSettings::scaDefaultFrequency(m_index));
    s.m_subcarrier.m_enabled = enabled;
    display();
    emit settingsChanged(QStringList({BFMModSettings::scaKey(m_index)}));
}

void BFMModSCADialog::reject()
{
    // Only the settings of this dialog are restored; the switch, the source and its device or file stay
    BFMModSCASettings restored = sca();
    restored.m_subcarrier = m_initial.m_subcarrier;
    restored.m_subcarrier.m_enabled = sca().m_subcarrier.m_enabled;
    restored.m_audioChannel = m_initial.m_audioChannel;
    restored.m_toneFrequency = m_initial.m_toneFrequency;
    restored.m_toneLevel = m_initial.m_toneLevel;

    if (restored.serialize() != sca().serialize())
    {
        sca() = restored;
        emit settingsChanged(QStringList({BFMModSettings::scaKey(m_index)}));
    }

    QDialog::reject();
}
