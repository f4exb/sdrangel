///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QSignalBlocker>
#include <QSlider>

#include "audioscopecanvas.h"
#include "audioscopeprocessor.h"
#include "audioscopegui.h"
#include "ui_audioscopegui.h"

AudioScopeGUI::AudioScopeGUI(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::AudioScopeGUI),
    m_processor(nullptr),
    m_canvas(nullptr),
    m_doApply(true)
{
    ui->setupUi(this);

    connect(ui->mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!m_doApply) return;
        m_settings.m_mode = (index == 1) ? 1 : 0;
        if (m_canvas) m_canvas->clearTrace();
        applyToBuddies();
    });
    connect(ui->zoom, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        if (!m_doApply) return;
        m_settings.m_zoom = value;
        if (m_canvas) m_canvas->clearTrace();
        applyToBuddies();
    });
    connect(ui->decay, &QSlider::valueChanged, this, [this](int value) {
        if (!m_doApply) return;
        m_settings.m_decay = value;
        updateDecayLabel();
        applyToBuddies();
    });
    connect(ui->segmentMs, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        if (!m_doApply) return;
        m_settings.m_segmentMs = value;
        if (m_canvas) m_canvas->clearTrace();
        applyToBuddies();
    });
    connect(ui->granularity, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        if (!m_doApply) return;
        m_settings.m_granularity = value;
        if (m_canvas) m_canvas->clearTrace();
        applyToBuddies();
    });
    connect(ui->smooth, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_doApply) return;
        m_settings.m_smooth = checked;
        if (m_canvas) m_canvas->clearTrace();
        applyToBuddies();
    });

    updateSettings();
}

AudioScopeGUI::~AudioScopeGUI()
{
    delete ui;
}

void AudioScopeGUI::setBuddies(AudioScopeProcessor *processor, AudioScopeCanvas *canvas)
{
    m_processor = processor;
    m_canvas = canvas;
    applyToBuddies();
}

void AudioScopeGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    updateSettings();
}

void AudioScopeGUI::updateDecayLabel()
{
    ui->decayValue->setText(QStringLiteral("%1 /s").arg(m_settings.m_decay));
}

void AudioScopeGUI::updateSettings()
{
    m_doApply = false;
    const QSignalBlocker bm(ui->mode);
    const QSignalBlocker bz(ui->zoom);
    const QSignalBlocker bd(ui->decay);
    const QSignalBlocker bl(ui->segmentMs);
    const QSignalBlocker bg(ui->granularity);
    const QSignalBlocker bs(ui->smooth);
    ui->mode->setCurrentIndex(qBound(0, m_settings.m_mode, 1));
    ui->zoom->setValue(qBound(0.25, m_settings.m_zoom, 8.0));
    ui->decay->setValue(qBound(2, m_settings.m_decay, 98));
    updateDecayLabel();
    ui->segmentMs->setValue(qBound(3, m_settings.m_segmentMs, 85));
    ui->granularity->setValue(qBound(1, m_settings.m_granularity, 32));
    ui->smooth->setChecked(m_settings.m_smooth);
    m_doApply = true;
    applyToBuddies();
}

void AudioScopeGUI::applyToBuddies()
{
    if (m_processor) {
        m_processor->setSettings(m_settings);
    }
    if (m_canvas) {
        m_canvas->setView(m_settings.m_zoom, m_settings.m_mode,
                          m_settings.m_decay, m_settings.m_smooth);
    }
}

void AudioScopeGUI::setZoom(double zoom)
{
    ui->zoom->setValue(qBound(0.25, zoom, 8.0));
}

QByteArray AudioScopeGUI::serialize() const
{
    return m_settings.serialize();
}

bool AudioScopeGUI::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data)) {
        updateSettings();
        return true;
    }
    resetToDefaults();
    return false;
}

void AudioScopeGUI::formatTo(SWGSDRangel::SWGObject *swgObject) const
{
    m_settings.formatTo(swgObject);
}

void AudioScopeGUI::updateFrom(const QStringList& keys, const SWGSDRangel::SWGObject *swgObject)
{
    m_settings.updateFrom(keys, swgObject);
    updateSettings();
}
