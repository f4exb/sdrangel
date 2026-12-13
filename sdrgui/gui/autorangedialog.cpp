///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Edouard Griffiths, F4EXB.                                  //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                   //
// (at your option) any later version.                                            //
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
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "dsp/spectrumsettings.h"
#include "autorangedialog.h"

// ---------------------------------------------------------------- preview

AutoRangePreview::AutoRangePreview(QWidget *parent) :
    QWidget(parent),
    m_roomAbove(10.0f),
    m_roomBelow(10.0f),
    m_minimumHeight(30.0f)
{
    setMinimumHeight(80);
    buildTrace();
}

void AutoRangePreview::buildTrace()
{
    // A quiet band with a few signals: enough to show the framing, not a measurement
    for (int i = 0; i < 512; i++)
    {
        float v = -100.0f;
        v += 0.5f * std::sin(i * 0.7f) + 0.3f * std::sin(i * 2.3f); // noise texture

        const float centres[] = { 90.0f, 210.0f, 300.0f, 400.0f };
        const float widths[]  = {  8.0f,   4.0f,  26.0f,   3.0f };
        const float heights[] = { 55.0f,  30.0f,  22.0f,  70.0f };

        for (int p = 0; p < 4; p++)
        {
            const float d = (i - centres[p]) / widths[p];
            v += heights[p] * std::exp(-d * d);
        }

        m_trace[i] = v;
    }
}

void AutoRangePreview::setLook(float roomAbove, float roomBelow, float minimumHeight)
{
    m_roomAbove = roomAbove;
    m_roomBelow = roomBelow;
    m_minimumHeight = minimumHeight;
    update();
}

void AutoRangePreview::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor(0, 0, 0));

    // A band with roughly the 45 dB between noise and its strongest signal, so the
    // margins around it are a large part of what is on screen and their effect is plain
    const float noise = -95.0f;
    const float peak = -50.0f;
    float bottom = noise - m_roomBelow;
    float top = peak + m_roomAbove;

    if (top - bottom < m_minimumHeight) {
        top = bottom + m_minimumHeight;
    }

    const int w = width();
    const int h = height();

    auto yFor = [&](float v) -> int {
        float f = (v - bottom) / (top - bottom);
        f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
        return h - 1 - (int) (f * (h - 1));
    };

    const int yPeak = yFor(peak);
    const int yNoise = yFor(noise);
    const bool noiseVisible = (yNoise >= 0 && yNoise < h);
    // The room above the signal and the lift below the noise, so moving the sliders is visible
    painter.fillRect(QRect(0, 0, w, yPeak), QColor(26, 46, 26));
    if (noiseVisible) { painter.fillRect(QRect(0, yNoise, w, h - yNoise), QColor(46, 26, 26)); }

    QPen guide(QColor(90, 140, 90));
    guide.setStyle(Qt::DashLine);
    painter.setPen(guide);
    painter.drawLine(0, yPeak, w, yPeak);
    if (noiseVisible) { painter.drawLine(0, yNoise, w, yNoise); }

    painter.setPen(QColor(120, 210, 120));
    int prevY = -1;

    for (int x = 0; x < w; x++)
    {
        const int i = (int) ((float) x * 511.0f / (float) (w > 1 ? w - 1 : 1));
        const int y = yFor(m_trace[i]);
        painter.drawPoint(x, y);

        if (prevY >= 0) {
            painter.drawLine(x - 1, prevY, x, y);
        }
        prevY = y;
    }
}

// ---------------------------------------------------------------- dialog

AutoRangeDialog::AutoRangeDialog(SpectrumSettings& settings, QWidget *parent) :
    QDialog(parent),
    m_settings(settings),
    m_initial(settings)
{
    setWindowTitle("Auto range");
    QVBoxLayout *layout = new QVBoxLayout(this);

    QLabel *intro = new QLabel("A decides how the spectrum is framed. These are the choices that shape it; the numbers behind them are not shown.", this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_preview = new AutoRangePreview(this);
    layout->addWidget(m_preview);

    QLabel *lookLabel = new QLabel("Look", this);
    lookLabel->setToolTip("A balanced view, peaks given room, or a quiet floor to hunt faint signals");
    m_look = new QComboBox(this);
    m_look->addItem("Signals");
    m_look->addItem("Balanced");
    m_look->addItem("Wide");
    m_look->addItem("Legacy (one press)");
    m_look->setToolTip(lookLabel->toolTip());
    QHBoxLayout *lookRow = new QHBoxLayout();
    lookRow->addWidget(lookLabel);
    lookRow->addWidget(m_look, 1);
    layout->addLayout(lookRow);

    m_lookExplanation = new QLabel(this);
    m_lookExplanation->setWordWrap(true);
    m_lookExplanation->setToolTip("What the chosen look does to the spectrum on screen");
    layout->addWidget(m_lookExplanation);

    m_room = new QSlider(Qt::Horizontal, this);
    m_room->setRange(0, 30);
    m_room->setToolTip("How much air is left above the strongest signal");
    QLabel *roomLabel = new QLabel("Tight  -  Roomy", this);
    roomLabel->setToolTip(m_room->toolTip());
    QHBoxLayout *roomRow = new QHBoxLayout();
    roomRow->addWidget(roomLabel);
    roomRow->addWidget(m_room, 1);
    layout->addLayout(roomRow);

    m_dark = new QSlider(Qt::Horizontal, this);
    m_dark->setRange(-10, 30);
    m_dark->setToolTip("Where the noise sits: down out of the way, or lifted closer to the signals");
    QLabel *darkLabel = new QLabel("Dark  -  Lifted", this);
    darkLabel->setToolTip(m_dark->toolTip());
    QHBoxLayout *darkRow = new QHBoxLayout();
    darkRow->addWidget(darkLabel);
    darkRow->addWidget(m_dark, 1);
    layout->addLayout(darkRow);

    m_speed = new QSlider(Qt::Horizontal, this);
    m_speed->setRange(0, 48);
    m_speed->setToolTip("How quickly the framing follows the band");
    QLabel *speedLabel = new QLabel("Calm  -  Lively", this);
    speedLabel->setToolTip(m_speed->toolTip());
    QHBoxLayout *speedRow = new QHBoxLayout();
    speedRow->addWidget(speedLabel);
    speedRow->addWidget(m_speed, 1);
    layout->addLayout(speedRow);

    m_holdStill = new QCheckBox("Freeze while tuning", this);
    m_holdStill->setToolTip("The framing waits while you retune or zoom, instead of chasing");
    m_keepPeaks = new QCheckBox("Leave room for a peak to grow", this);
    m_keepPeaks->setToolTip("A little extra space at the top so a fading signal has somewhere to go");
    m_ease = new QCheckBox("Ease into a new range instead of jumping", this);
    m_ease->setToolTip("Glide to the new framing, or take it in one step");
    layout->addWidget(m_holdStill);
    layout->addWidget(m_keepPeaks);
    layout->addWidget(m_ease);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, this);
    buttons->button(QDialogButtonBox::RestoreDefaults)->setText("Defaults");
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &AutoRangeDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, [this]() {
        m_settings.m_autoRangeAbovePeak = 10.0;
        m_settings.m_autoRangeBelowFloor = -3.0;
        m_settings.m_autoRangeFollowS = 1.0;
        m_settings.m_autoRangeMinSpan = 30.0;
        m_settings.m_autoRangeHoldS = 3.0;
        m_settings.m_autoRangeKeepPeaks = false;
        m_settings.m_autoRangeEase = true;
        display();
        emit settingsChanged();
    });

    connect(m_look, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        applyLook(index);
    });
    connect(m_room, &QSlider::valueChanged, this, [this](int) { applyFeel(); });
    connect(m_dark, &QSlider::valueChanged, this, [this](int) { applyFeel(); });
    connect(m_speed, &QSlider::valueChanged, this, [this](int) { applyFeel(); });
    connect(m_holdStill, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.m_autoRangeHoldS = on ? 3.0 : 0.0;
        emit settingsChanged();
    });
    connect(m_keepPeaks, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.m_autoRangeKeepPeaks = on;
        updatePreview();
        emit settingsChanged();
    });
    connect(m_ease, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.m_autoRangeEase = on;
        emit settingsChanged();
    });

    display();
}

AutoRangeDialog::~AutoRangeDialog()
{
    // Cancel and closing the window put back what was there when it opened
    if (result() != QDialog::Accepted)
    {
        m_settings.m_autoRangeAbovePeak = m_initial.m_autoRangeAbovePeak;
        m_settings.m_autoRangeBelowFloor = m_initial.m_autoRangeBelowFloor;
        m_settings.m_autoRangeFollowS = m_initial.m_autoRangeFollowS;
        m_settings.m_autoRangeMinSpan = m_initial.m_autoRangeMinSpan;
        m_settings.m_autoRangeHoldS = m_initial.m_autoRangeHoldS;
        m_settings.m_autoRangeKeepPeaks = m_initial.m_autoRangeKeepPeaks;
        m_settings.m_autoRangeEase = m_initial.m_autoRangeEase;
        emit settingsChanged();
    }
}

void AutoRangeDialog::applyLook(int index)
{
    const struct { float room; float dark; float follow; float minimum; } looks[] = {
        {  6.0f, -10.0f, 1.0f, 25.0f }, // Signals: quiet noise out of sight, signals fill the height
        { 12.0f,  -1.0f, 1.0f, 30.0f }, // Balanced: the noise sits at the bottom edge
        { 20.0f,  12.0f, 1.5f, 45.0f }  // Wide: headroom above, noise in view, for neighbouring signals
    };

    if (index < 0 || index > 3) {
        return;
    }

    if (index == 3) // Legacy: the original one press autoscale
    {
        m_settings.m_autoRangeLegacy = true;
        m_room->setEnabled(false);
        m_dark->setEnabled(false);
        m_speed->setEnabled(false);
        m_holdStill->setEnabled(false);
        m_keepPeaks->setEnabled(false);
        m_ease->setEnabled(false);
        updatePreview();
        setLookExplanation(3);
        emit settingsChanged();
        return;
    }

    m_settings.m_autoRangeLegacy = false;
    setLookExplanation(index);
    m_room->setEnabled(true);
    m_dark->setEnabled(true);
    m_speed->setEnabled(true);
    m_holdStill->setEnabled(true);
    m_keepPeaks->setEnabled(true);
    m_ease->setEnabled(true);

    m_settings.m_autoRangeAbovePeak = (Real) looks[index].room;
    m_settings.m_autoRangeBelowFloor = (Real) looks[index].dark;
    m_settings.m_autoRangeFollowS = (Real) looks[index].follow;
    m_settings.m_autoRangeMinSpan = (Real) looks[index].minimum;
    display();
    emit settingsChanged();
}

void AutoRangeDialog::setLookExplanation(int index)
{
    switch (index)
    {
    case 0:
        m_lookExplanation->setText("The quiet part of the band is pushed below the bottom edge, so signals fill the height of the display.");
        break;
    case 1:
        m_lookExplanation->setText("The noise floor sits at the bottom edge: it is there, but it takes little room.");
        break;
    case 2:
        m_lookExplanation->setText("Room above the signals and the noise in view, so neighbouring signals and broad humps are easy to see.");
        break;
    case 3:
        m_lookExplanation->setText("The original autoscale: pressing OK frames the spectrum once, there and then. A does not track.");
        break;
    default:
        m_lookExplanation->setText("");
        break;
    }
}

void AutoRangeDialog::applyFeel()
{
    m_settings.m_autoRangeAbovePeak = (Real) m_room->value();
    m_settings.m_autoRangeBelowFloor = (Real) m_dark->value();
    // Calm is slow, lively is quick
    m_settings.m_autoRangeFollowS = (Real) (5.0 - (m_speed->value() / 48.0) * 4.8);
    updatePreview();
    emit settingsChanged();
}

void AutoRangeDialog::updatePreview()
{
    m_preview->setLook(
        (float) m_settings.m_autoRangeAbovePeak + (m_settings.m_autoRangeKeepPeaks ? 6.0f : 0.0f),
        (float) m_settings.m_autoRangeBelowFloor,
        (float) m_settings.m_autoRangeMinSpan);
}

void AutoRangeDialog::display()
{
    QSignalBlocker b0(m_look);
    QSignalBlocker b1(m_room);
    QSignalBlocker b2(m_dark);
    QSignalBlocker b3(m_speed);
    QSignalBlocker b4(m_holdStill);
    QSignalBlocker b5(m_keepPeaks);
    QSignalBlocker b6(m_ease);

    // Which look does the stored framing match, if any
    int look = -1;
    const float room = (float) m_settings.m_autoRangeAbovePeak;
    const float dark = (float) m_settings.m_autoRangeBelowFloor;

    if (std::fabs(room - 6.0f) < 0.5f && std::fabs(dark + 10.0f) < 0.5f) look = 0;
    else if (std::fabs(room - 12.0f) < 0.5f && std::fabs(dark + 1.0f) < 0.5f) look = 1;
    else if (std::fabs(room - 20.0f) < 0.5f && std::fabs(dark - 12.0f) < 0.5f) look = 2;

    if (m_settings.m_autoRangeLegacy) { look = 3; }
    m_look->setCurrentIndex(look >= 0 ? look : 0);
    setLookExplanation(look >= 0 ? look : 0);
    m_room->setValue((int) std::round(m_settings.m_autoRangeAbovePeak));
    m_dark->setValue((int) std::round(m_settings.m_autoRangeBelowFloor));
    m_speed->setValue((int) std::round((5.0 - m_settings.m_autoRangeFollowS) / 4.8 * 48.0));
    m_holdStill->setChecked(m_settings.m_autoRangeHoldS > 0.0);
    const bool custom = !m_settings.m_autoRangeLegacy;
    m_room->setEnabled(custom);
    m_dark->setEnabled(custom);
    m_speed->setEnabled(custom);
    m_holdStill->setEnabled(custom);
    m_keepPeaks->setEnabled(custom);
    m_ease->setEnabled(custom);
    m_keepPeaks->setChecked(m_settings.m_autoRangeKeepPeaks);
    m_ease->setChecked(m_settings.m_autoRangeEase);
    updatePreview();
}











