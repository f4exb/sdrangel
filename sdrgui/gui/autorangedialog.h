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

#ifndef INCLUDE_AUTORANGEDIALOG_H
#define INCLUDE_AUTORANGEDIALOG_H

#include <QDialog>
#include <QWidget>

#include "export.h"
#include "dsp/spectrumsettings.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;

/** A strip showing what the chosen look does to a spectrum, drawn without numbers */
class SDRGUI_API AutoRangePreview : public QWidget
{
    Q_OBJECT

public:
    explicit AutoRangePreview(QWidget *parent = nullptr);
    void setFrame(float yes) { Q_UNUSED(yes); }
    void setLook(float roomAbove, float roomBelow, float minimumHeight);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    float m_roomAbove;
    float m_roomBelow;
    float m_minimumHeight;
    float m_trace[512];
    void buildTrace();
};

class SDRGUI_API AutoRangeDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AutoRangeDialog(SpectrumSettings& settings, QWidget *parent = nullptr);
    ~AutoRangeDialog();

private:
    SpectrumSettings& m_settings;
    SpectrumSettings m_initial;
    QComboBox *m_look;
    QLabel *m_lookExplanation;
    QSlider *m_room;
    QSlider *m_dark;
    QSlider *m_speed;
    QCheckBox *m_holdStill;
    QCheckBox *m_keepPeaks;
    QCheckBox *m_ease;
    AutoRangePreview *m_preview;

    void display();
    void setLookExplanation(int index);
    void applyLook(int index);
    void applyFeel();
    void updatePreview();

signals:
    void settingsChanged();
    void legacyRequested(); //!< the Legacy look: apply the old one press autoscale now
};

#endif // INCLUDE_AUTORANGEDIALOG_H






