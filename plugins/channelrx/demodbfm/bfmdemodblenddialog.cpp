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

#include <cmath>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include "bfmdemodblenddialog.h"

const QStringList BFMDemodBlendDialog::m_keys = {
    "highBlend", "softMute", "blendStereoCNR", "blendMonoCNR", "highBlendMonoCNR", "softMuteCNR", "blendAttack", "blendRelease"
};

BFMDemodBlendDialog::BFMDemodBlendDialog(BFMDemodSettings& settings, QWidget *parent) :
    QDialog(parent),
    m_settings(settings),
    m_initial(settings)
{
    setWindowTitle("Stereo blend");
    QVBoxLayout *layout = new QVBoxLayout(this);

    m_status = new QLabel(this);
    m_status->setToolTip("The carrier-to-noise ratio measured now and the stereo in use");
    layout->addWidget(m_status);

    m_grid = new QGridLayout();
    layout->addLayout(m_grid);
    addLevel(StereoLevel, "Full stereo from", "Full stereo at and above this CNR", 10.0, 40.0, 2.0,
        &BFMDemodSettings::m_blendStereoCNR, "dB", "blendStereoCNR");
    addLevel(MonoLevel, "Mono at", "Mono at and below this CNR, stereo fades in linearly up to the full stereo level", 5.0, 35.0, 2.0,
        &BFMDemodSettings::m_blendMonoCNR, "dB", "blendMonoCNR");
    addLevel(HighBlendLevel, "Above 3 kHz mono at", "With high blend: the difference above 3 kHz is gone at this CNR", 5.0, 35.0, 2.0,
        &BFMDemodSettings::m_highBlendMonoCNR, "dB", "highBlendMonoCNR");
    addLevel(SoftMuteLevel, "Soft mute below", "With soft mute: the audio is attenuated below this CNR, 1.5 dB per dB down to 12 dB, 2 dB per dB below, at most 30 dB", 5.0, 18.0, 2.0,
        &BFMDemodSettings::m_softMuteCNR, "dB", "softMuteCNR");
    addLevel(AttackLevel, "Toward mono", "Time toward mono when the CNR falls (high blend twice as fast)", 0.2, 10.0, 10.0,
        &BFMDemodSettings::m_blendAttack, "s", "blendAttack");
    addLevel(ReleaseLevel, "Toward stereo", "Time toward stereo when the CNR rises (high blend twice as fast)", 0.5, 20.0, 10.0,
        &BFMDemodSettings::m_blendRelease, "s", "blendRelease");

    m_highBlend = new QCheckBox("High blend: the difference above 3 kHz fades first", this);
    m_softMute = new QCheckBox("Soft mute at low CNR", this);
    layout->addWidget(m_highBlend);
    layout->addWidget(m_softMute);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, this);
    buttons->button(QDialogButtonBox::RestoreDefaults)->setText("Defaults");
    buttons->button(QDialogButtonBox::RestoreDefaults)->setToolTip("The default levels and times, high blend and soft mute on");
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &BFMDemodBlendDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, &BFMDemodBlendDialog::defaults);
    connect(m_highBlend, &QCheckBox::toggled, this, [this](bool checked) {
        m_settings.m_highBlend = checked;
        enableLevels();
        Q_EMIT settingsChanged(QStringList({"highBlend"}));
    });
    connect(m_softMute, &QCheckBox::toggled, this, [this](bool checked) {
        m_settings.m_softMute = checked;
        enableLevels();
        Q_EMIT settingsChanged(QStringList({"softMute"}));
    });

    setStatus(0.0, 0.0, false);
    display();
}

void BFMDemodBlendDialog::addLevel(int index, const QString& label, const QString& toolTip, double min, double max,
    double scale, Real BFMDemodSettings::*member, const char *unit, const char *key)
{
    Level& level = m_levels[index];
    QLabel *name = new QLabel(label, this);
    name->setToolTip(toolTip);
    level.slider = new QSlider(Qt::Horizontal, this);
    level.slider->setRange((int) std::round(min * scale), (int) std::round(max * scale));
    level.slider->setMinimumWidth(200);
    level.slider->setToolTip(toolTip);
    level.value = new QLabel(this);
    level.value->setMinimumWidth(50);
    level.value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    level.member = member;
    level.scale = scale;
    level.unit = unit;
    level.key = key;
    m_grid->addWidget(name, index, 0);
    m_grid->addWidget(level.slider, index, 1);
    m_grid->addWidget(level.value, index, 2);
    connect(level.slider, &QSlider::valueChanged, this, [this, index](int) { levelChanged(index); });
}

void BFMDemodBlendDialog::setStatus(double cnrDB, double stereo, bool valid)
{
    if (valid) {
        m_status->setText(QString("CNR now: %1 dB, stereo %2 %").arg(cnrDB, 0, 'f', 1).arg(stereo * 100.0, 0, 'f', 0));
    } else {
        m_status->setText("CNR now: not measured (no pilot, or RF BW below 140 kHz)");
    }
}

// the settings to the widgets
void BFMDemodBlendDialog::display()
{
    for (int i = 0; i < 6; i++)
    {
        const Level& level = m_levels[i];
        double v = m_settings.*(level.member);
        QSignalBlocker blocker(level.slider);
        level.slider->setValue((int) std::round(v * level.scale));
        level.value->setText(QString("%1 %2").arg(v, 0, 'f', 1).arg(level.unit));
    }

    QSignalBlocker hb(m_highBlend);
    QSignalBlocker sm(m_softMute);
    m_highBlend->setChecked(m_settings.m_highBlend);
    m_softMute->setChecked(m_settings.m_softMute);
    enableLevels();
}

// a level changed: the others kept in order (mono at least 1 dB below full stereo, high
// blend between them), applied at once
void BFMDemodBlendDialog::levelChanged(int index)
{
    const Level& level = m_levels[index];
    m_settings.*(level.member) = level.slider->value() / level.scale;
    QStringList keys({level.key});
    Real& stereo = m_settings.m_blendStereoCNR;
    Real& mono = m_settings.m_blendMonoCNR;
    Real& high = m_settings.m_highBlendMonoCNR;

    if ((index == StereoLevel) && (mono > stereo - 1.0f))
    {
        mono = stereo - 1.0f;
        keys.append("blendMonoCNR");
    }
    if ((index == MonoLevel) && (stereo < mono + 1.0f))
    {
        stereo = mono + 1.0f;
        keys.append("blendStereoCNR");
    }
    if (high < mono)
    {
        high = mono;
        keys.append("highBlendMonoCNR");
    }
    if (high > stereo - 1.0f)
    {
        high = stereo - 1.0f;
        keys.append("highBlendMonoCNR");
    }

    display();
    Q_EMIT settingsChanged(keys);
}

void BFMDemodBlendDialog::enableLevels()
{
    m_levels[HighBlendLevel].slider->setEnabled(m_settings.m_highBlend);
    m_levels[SoftMuteLevel].slider->setEnabled(m_settings.m_softMute);
}

void BFMDemodBlendDialog::defaults()
{
    m_settings.resetBlendLevels();
    m_settings.m_highBlend = true;
    m_settings.m_softMute = true;
    display();
    Q_EMIT settingsChanged(m_keys);
}

void BFMDemodBlendDialog::reject()
{
    m_settings.m_highBlend = m_initial.m_highBlend;
    m_settings.m_softMute = m_initial.m_softMute;
    m_settings.m_blendStereoCNR = m_initial.m_blendStereoCNR;
    m_settings.m_blendMonoCNR = m_initial.m_blendMonoCNR;
    m_settings.m_highBlendMonoCNR = m_initial.m_highBlendMonoCNR;
    m_settings.m_softMuteCNR = m_initial.m_softMuteCNR;
    m_settings.m_blendAttack = m_initial.m_blendAttack;
    m_settings.m_blendRelease = m_initial.m_blendRelease;
    Q_EMIT settingsChanged(m_keys);
    QDialog::reject();
}
