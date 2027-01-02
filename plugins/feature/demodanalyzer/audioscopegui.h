///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPEGUI_H_
#define INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPEGUI_H_

#include <QWidget>

#include "audioscopesettings.h"

class AudioScopeCanvas;
class AudioScopeProcessor;

namespace Ui {
    class AudioScopeGUI;
}

// Audio Scope counterpart of GLScopeGUI: the controls live in audioscopegui.ui, the widget owns
// an AudioScopeSettings Serializable and is stored by DemodAnalyzerSettings as
// Serializable *m_audioScopeGUI, exactly like m_scopeGUI/m_spectrumGUI. It applies its settings
// directly to the AudioScopeProcessor (the ScopeVis-like buddy) and AudioScopeCanvas (the
// GLScope-like view).
class AudioScopeGUI : public QWidget, public Serializable
{
    Q_OBJECT
public:
    explicit AudioScopeGUI(QWidget *parent = nullptr);
    ~AudioScopeGUI() override;

    void setBuddies(AudioScopeProcessor *processor, AudioScopeCanvas *canvas);
    void resetToDefaults();
    void updateSettings();
    void applyToBuddies();
    const AudioScopeSettings& getSettings() const { return m_settings; }

    QByteArray serialize() const override;
    bool deserialize(const QByteArray& data) override;
    void formatTo(SWGSDRangel::SWGObject *swgObject) const override;
    void updateFrom(const QStringList& keys, const SWGSDRangel::SWGObject *swgObject) override;

public Q_SLOTS:
    void setZoom(double zoom);

private:
    Ui::AudioScopeGUI *ui;
    AudioScopeSettings m_settings;
    AudioScopeProcessor *m_processor;
    AudioScopeCanvas *m_canvas;
    bool m_doApply;
    void updateDecayLabel();
};

#endif // INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPEGUI_H_
