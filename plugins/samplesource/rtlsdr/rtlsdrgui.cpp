///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014-2015 John Greb <hexameron@spam.no>                         //
// Copyright (C) 2015-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2021-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
// Copyright (C) 2021 Kacper MichajÅ‚ow <kasper93@gmail.com>                      //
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
#include <QDebug>
#include <QGroupBox>
#include <QFrame>
#include <QAbstractItemView>
#include <QHeaderView>
#include <QTableWidget>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QSlider>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QScrollArea>
#include <QDoubleSpinBox>
#include <QVBoxLayout>
#include <QElapsedTimer>
#include <QEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QFile>
#include <QMessageBox>
#include <QFileDialog>
#include <QDialog>
#include <QSpinBox>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QSignalBlocker>
#include <QTextStream>
#include <functional>

#include "rtlsdrgui.h"
#include "rtlsdrfir.h"

#include "device/deviceapi.h"
#include "device/deviceuiset.h"

#include "ui_rtlsdrgui.h"
#include "gui/messagedialog.h"
#include "gui/colormapper.h"
#include "gui/glspectrum.h"
#include "mainspectrum/mainspectrumgui.h"
#include "gui/basicdevicesettingsdialog.h"
#include "gui/dialogpositioner.h"
#include "dsp/dspcommands.h"
#include "rtlsdrfields.h"
#include "rtlsdrgainmap.h"
#include "rtlsdrvgain.h"
#include "rtlsdrcalibration.h"

// Gain of each index, in dB: the active per-device LNA/MIX tables (built-in reference or
// user calibration) and the VGA code table. Index 6 is a number of decibels, not a notch.
static inline float s_lnaGainDb(int i) { return rtlsdrLnaGainDb(i); }
static inline float s_mixGainDb(int i) { return rtlsdrMixGainDb(i); }
static const float s_vgaGainDb[16] = {
    -4.7f, -2.1f, 0.5f, 3.5f, 7.7f, 11.2f, 13.6f, 14.9f,
    16.3f, 19.5f, 23.1f, 26.5f, 30.0f, 33.7f, 37.2f, 40.8f
};

// Total stage gain in dB for one position of the percentage-tandem main Gain ladder.
static inline float s_ladderPosDb(int pos)
{
    const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos);
    return s_lnaGainDb(step.lna) + s_mixGainDb(step.mix) + r82xxIfAgcRawToGainDb(step.vgaWord);
}

// Percentage of the VGA pin-word control range (-8192..+8191).
static inline int s_vgaPercent(int word)
{
    const int w = r82xxClampIfAgcRaw(word);
    return (int) std::lround((double) (w - kR82xxIfAgcRawMin) * 100.0
                             / (double) (kR82xxIfAgcRawMax - kR82xxIfAgcRawMin));
}

// Fallback for non-R820T tuners: the stock gain value maps through librtlsdr's interleaved
// step loop, with the VGA fixed at code 8 (16.3 dB).
static void r82xxTandemGainToIndices(int gainTenths, int *lnaIdx, int *mixIdx)
{
    static const int lnaSteps[16] = { 0, 9, 13, 40, 38, 13, 31, 22, 26, 31, 26, 14, 19, 5, 35, 13 };
    static const int mixSteps[16] = { 0, 5, 10, 10, 19, 9, 10, 25, 17, 10, 8, 16, 13, 6, 3, -8 };
    int total = 0, li = 0, mi = 0;
    for (int i = 0; i < 15; i++)
    {
        if (total >= gainTenths) break;
        total += lnaSteps[++li];
        if (total >= gainTenths) break;
        total += mixSteps[++mi];
    }
    *lnaIdx = li;
    *mixIdx = mi;
}

static int rtlAgcFieldIndex(const char *key)
{
    for (int f = 0; f < kRtl2832AgcFieldCount; f++) {
        if (QString::fromLatin1(kRtl2832AgcFields[f].key) == QLatin1String(key)) return f;
    }
    return -1;
}

static int pinWordFromSettings(const QString &s)
{
    const QMap<QString, int> m = parseFieldString(s);
    if (!m.contains(QStringLiteral("if_agc_man_hi")) || !m.contains(QStringLiteral("if_agc_man_lo"))) {
        return 0;
    }
    int raw = ((m.value(QStringLiteral("if_agc_man_hi")) & 0x3f) << 8)
            | (m.value(QStringLiteral("if_agc_man_lo")) & 0xff);
    if (raw & 0x2000) raw -= 0x4000;
    return raw;
}

static QString pinWordString(const QString &s, int word)
{
    word = qBound(kR82xxIfAgcRawMin, word, kR82xxIfAgcRawMax);
    const int raw = word & 0x3fff;
    QString out = fieldStringSet(s, QStringLiteral("if_agc_man"), 1);
    out = fieldStringSet(out, QStringLiteral("if_agc_man_hi"), (raw >> 8) & 0x3f);
    out = fieldStringSet(out, QStringLiteral("if_agc_man_lo"), raw & 0xff);
    return out;
}

namespace {

class FirResponsePlot : public QWidget
{
public:
    explicit FirResponsePlot(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumSize(500, 290);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        int taps[RtlSdrFir::kTapCount];
        for (int i = 0; i < RtlSdrFir::kTapCount; i++) taps[i] = RtlSdrFir::kDefaultTaps[i];
        setTaps(taps);
    }

    void setTaps(const int taps[RtlSdrFir::kTapCount])
    {
        const int points = 577;
        m_db.resize(points);
        double maxDb = -1000.0;
        double minDb = 1000.0;
        for (int i = 0; i < points; i++) {
            const double f = (double) i * (RtlSdrFir::kSampleRateHz * 0.5) / (double) (points - 1);
            const double v = RtlSdrFir::magnitudeDb(taps, f);
            m_db[i] = v;
            maxDb = qMax(maxDb, v);
            minDb = qMin(minDb, v);
        }
        m_maxDb = qMax(6.0, std::ceil(qMin(maxDb, 60.0) / 10.0) * 10.0);
        m_minDb = qMin(-60.0, std::floor(qMax(minDb, -140.0) / 10.0) * 10.0);
        if (m_maxDb - m_minDb > 120.0) m_minDb = m_maxDb - 120.0;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor(32, 32, 32));

        const QRectF plot(54.0, 14.0, qMax(10.0, (double) width() - 68.0),
                          qMax(10.0, (double) height() - 48.0));
        p.fillRect(plot, QColor(22, 22, 22));
        p.setPen(QPen(QColor(95, 95, 95), 1.0));
        p.drawRect(plot);

        const double dbSpan = qMax(10.0, m_maxDb - m_minDb);
        const double dbStep = dbSpan > 100.0 ? 20.0 : 10.0;
        p.setFont(QFont(p.font().family(), qMax(7, p.font().pointSize() - 1)));
        for (double db = std::ceil(m_minDb / dbStep) * dbStep; db <= m_maxDb + 1e-6; db += dbStep) {
            const double y = plot.bottom() - (db - m_minDb) / dbSpan * plot.height();
            if (std::fabs(db) < 1e-9) {
                p.setPen(QPen(QColor(130, 130, 130), 1.0, Qt::DashLine));
            } else {
                p.setPen(QPen(QColor(62, 62, 62), 1.0));
            }
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(QColor(200, 200, 200));
            const QString lbl = QString::number((int) std::lround(db)) + QStringLiteral(" dB");
            p.drawText(QRectF(0.0, y - 8.0, plot.left() - 6.0, 16.0),
                       Qt::AlignRight | Qt::AlignVCenter, lbl);
        }

        const double nyquistMHz = RtlSdrFir::kSampleRateHz * 0.5 / 1e6;
        for (int mhz = 0; mhz <= 14; mhz += 2) {
            const double x = plot.left() + ((double) mhz / nyquistMHz) * plot.width();
            p.setPen(QPen(QColor(62, 62, 62), 1.0));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            p.setPen(QColor(200, 200, 200));
            p.drawText(QRectF(x - 18.0, plot.bottom() + 3.0, 36.0, 16.0),
                       Qt::AlignHCenter | Qt::AlignTop, QString::number(mhz));
        }
        p.setPen(QColor(170, 170, 170));
        p.drawText(QRectF(plot.left(), plot.bottom() + 19.0, plot.width(), 16.0),
                   Qt::AlignHCenter | Qt::AlignTop, tr("Frequency (MHz)"));
        p.drawText(QRectF(4.0, 0.0, 120.0, 13.0), Qt::AlignLeft | Qt::AlignVCenter,
                   tr("dB re 4096"));

        QPainterPath path;
        const int points = m_db.size();
        const double yMaxClamp = m_maxDb + (dbSpan * 2.0);
        const double yMinClamp = m_minDb - (dbSpan * 2.0);
        for (int i = 0; i < points; i++) {
            double v = qBound(yMinClamp, m_db[i], yMaxClamp);
            const double x = plot.left() + ((double) i / (double) (points - 1)) * plot.width();
            const double y = plot.bottom() - (v - m_minDb) / dbSpan * plot.height();
            if (i == 0) path.moveTo(x, y); else path.lineTo(x, y);
        }
        p.save();
        p.setClipRect(plot);
        p.setPen(QPen(QColor(80, 200, 255), 1.8));
        p.drawPath(path);
        p.restore();
    }

private:
    QVector<double> m_db;
    double m_maxDb = 10.0;
    double m_minDb = -80.0;
};

static bool loadFirTapsFile(const QString &path, int taps[RtlSdrFir::kTapCount], QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error) *error = file.errorString();
        return false;
    }
    QStringList tokens;
    const QRegularExpression numberRe(QStringLiteral("[-+]?\\d+"));
    QTextStream in(&file);
    while (!in.atEnd()) {
        QString line = in.readLine();
        const int hash = line.indexOf(QLatin1Char('#'));
        if (hash >= 0) line.truncate(hash);
        auto it = numberRe.globalMatch(line);
        while (it.hasNext()) tokens << it.next().captured(0);
    }
    if (tokens.size() != RtlSdrFir::kTapCount) {
        if (error) *error = QObject::tr("Expected 16 taps, found %1").arg(tokens.size());
        return false;
    }
    for (int i = 0; i < RtlSdrFir::kTapCount; i++) {
        bool ok = false;
        const int v = tokens[i].toInt(&ok);
        if (!ok || v < RtlSdrFir::tapMin(i) || v > RtlSdrFir::tapMax(i)) {
            if (error) *error = QObject::tr("Tap %1 value '%2' is outside %3..%4")
                    .arg(i).arg(tokens[i]).arg(RtlSdrFir::tapMin(i)).arg(RtlSdrFir::tapMax(i));
            return false;
        }
        taps[i] = v;
    }
    return true;
}

class FirEditorDialog : public QDialog
{
public:
    FirEditorDialog(RTLSDRInput *source,
                    const int initialTaps[RtlSdrFir::kTapCount],
                    bool rawAccess,
                    std::function<void(const int *)> applyFn,
                    QWidget *parent = nullptr)
        : QDialog(parent), m_source(source), m_apply(std::move(applyFn)), m_rawAccess(rawAccess)
    {
        setWindowTitle(tr("RTL-SDR IF FIR Editor"));
        setModal(true);
        resize(1050, 640);

        QVBoxLayout *root = new QVBoxLayout(this);

        QHBoxLayout *mainRow = new QHBoxLayout();
        root->addLayout(mainRow, 1);

        QVBoxLayout *left = new QVBoxLayout();
        mainRow->addLayout(left, 0);

        QGroupBox *tapBox = new QGroupBox(tr("RTL2832U IF FIR — 16 half-taps (outer → centre)"), this);
        QGridLayout *tapGrid = new QGridLayout(tapBox);
        tapGrid->setHorizontalSpacing(8);
        tapGrid->setVerticalSpacing(4);
        for (int i = 0; i < RtlSdrFir::kTapCount; i++) {
            const int row = i % 8;
            const int group = i / 8;
            QLabel *lbl = new QLabel(i == 15 ? tr("t15 (centre)") : tr("t%1").arg(i), tapBox);
            QSpinBox *sb = new QSpinBox(tapBox);
            sb->setRange(RtlSdrFir::tapMin(i), RtlSdrFir::tapMax(i));
            sb->setValue(initialTaps[i]);
            sb->setMinimumWidth(76);
            sb->setToolTip(i < 8
                ? tr("Half-tap %1 (outer half, signed 8-bit: -128..127).").arg(i)
                : tr("Half-tap %1 (inner half, signed 12-bit: -2048..2047).").arg(i));
            connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
                if (!m_updating) updateSummary();
            });
            tapGrid->addWidget(lbl, row, group * 2);
            tapGrid->addWidget(sb, row, group * 2 + 1);
            m_spin[i] = sb;
        }
        left->addWidget(tapBox);

        QLabel *tapNote = new QLabel(tr("t0 is the outermost half-tap and t15 is the centre pair. The chip mirrors "
                                        "these 16 values to build the 32-tap filter."), this);
        tapNote->setWordWrap(true);
        tapNote->setStyleSheet(QStringLiteral("QLabel { color: rgb(170, 170, 170); }"));
        left->addWidget(tapNote);

        QGroupBox *statBox = new QGroupBox(tr("Response summary"), this);
        QGridLayout *statGrid = new QGridLayout(statBox);
        statGrid->setHorizontalSpacing(8);
        statGrid->setVerticalSpacing(3);
        m_sumLabel = new QLabel(QStringLiteral("--"), statBox);
        m_dcLabel = new QLabel(QStringLiteral("--"), statBox);
        m_cut3Label = new QLabel(QStringLiteral("--"), statBox);
        m_cut40Label = new QLabel(QStringLiteral("--"), statBox);
        statGrid->addWidget(new QLabel(tr("Half-tap sum (full)"), statBox), 0, 0);
        statGrid->addWidget(m_sumLabel, 0, 1);
        statGrid->addWidget(new QLabel(tr("DC gain"), statBox), 1, 0);
        statGrid->addWidget(m_dcLabel, 1, 1);
        statGrid->addWidget(new QLabel(tr("-3 dB cutoff"), statBox), 2, 0);
        statGrid->addWidget(m_cut3Label, 2, 1);
        statGrid->addWidget(new QLabel(tr("-40 dB cutoff"), statBox), 3, 0);
        statGrid->addWidget(m_cut40Label, 3, 1);
        left->addWidget(statBox);

        QGroupBox *designBox = new QGroupBox(tr("Low-pass designer (32-tap windowed sinc)"), this);
        QGridLayout *designGrid = new QGridLayout(designBox);
        designGrid->setHorizontalSpacing(6);
        designGrid->setVerticalSpacing(4);
        m_cutoffSpin = new QDoubleSpinBox(designBox);
        m_cutoffSpin->setRange(0.10, 12.0);
        m_cutoffSpin->setDecimals(3);
        m_cutoffSpin->setSingleStep(0.05);
        m_cutoffSpin->setValue(1.2);
        m_cutoffSpin->setSuffix(tr(" MHz"));
        m_windowCombo = new QComboBox(designBox);
        m_windowCombo->addItem(tr("Blackman"));
        m_windowCombo->addItem(tr("Hamming"));
        m_windowCombo->addItem(tr("Hann"));
        m_windowCombo->addItem(tr("Rectangular"));
        QPushButton *designButton = new QPushButton(tr("Design"), designBox);
        designButton->setToolTip(tr("Build a normalized 32-tap windowed-sinc low-pass with the chosen cutoff and window, then clamp/round to the chip's integer ranges."));
        QPushButton *normButton = new QPushButton(tr("Normalize DC=2048"), designBox);
        normButton->setToolTip(tr("Scale all 16 half-taps so their sum is 2048 (full DC sum 4096, unity gain)."));
        designGrid->addWidget(new QLabel(tr("Cutoff"), designBox), 0, 0);
        designGrid->addWidget(m_cutoffSpin, 0, 1);
        designGrid->addWidget(new QLabel(tr("Window"), designBox), 1, 0);
        designGrid->addWidget(m_windowCombo, 1, 1);
        designGrid->addWidget(designButton, 0, 2);
        designGrid->addWidget(normButton, 1, 2);
        left->addWidget(designBox);
        left->addStretch(1);

        QVBoxLayout *right = new QVBoxLayout();
        mainRow->addLayout(right, 1);
        m_plot = new FirResponsePlot(this);
        right->addWidget(m_plot, 1);

        QLabel *info = new QLabel(tr("RTL2832U page 1 registers 0x1C..0x2F, 32 symmetric taps at 28.8 MHz. "
                                     "The response plot is the actual integer-tap magnitude in dB relative to "
                                     "4096 (the unity DC sum of the Wide flat profile)."), this);
        info->setWordWrap(true);
        info->setStyleSheet(QStringLiteral("QLabel { color: rgb(170, 170, 170); }"));
        right->addWidget(info);

        QGroupBox *utilBox = new QGroupBox(tr("Presets and files"), this);
        QHBoxLayout *utilLayout = new QHBoxLayout(utilBox);
        QPushButton *defaultButton = new QPushButton(tr("Default DAB/FM"), utilBox);
        QPushButton *wideButton = new QPushButton(tr("Wide flat 2.4 MS/s"), utilBox);
        QPushButton *readButton = new QPushButton(tr("Read chip"), utilBox);
        QPushButton *loadButton = new QPushButton(tr("Load..."), utilBox);
        QPushButton *saveButton = new QPushButton(tr("Save..."), utilBox);
        utilLayout->addWidget(defaultButton);
        utilLayout->addWidget(wideButton);
        utilLayout->addWidget(readButton);
        utilLayout->addStretch(1);
        utilLayout->addWidget(loadButton);
        utilLayout->addWidget(saveButton);
        root->addWidget(utilBox);

        m_statusLabel = new QLabel(QStringLiteral(" "), this);
        m_statusLabel->setWordWrap(true);
        m_statusLabel->setStyleSheet(QStringLiteral("QLabel { color: rgb(220, 200, 120); }"));
        root->addWidget(m_statusLabel);

        QHBoxLayout *bottom = new QHBoxLayout();
        m_chipLabel = new QLabel(tr("Chip readback: checking..."), this);
        m_chipLabel->setStyleSheet(QStringLiteral("QLabel { color: rgb(180, 180, 180); }"));
        m_chipLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        bottom->addWidget(m_chipLabel, 1);
        m_writeButton = new QPushButton(tr("Write to chip (Custom)"), this);
        m_writeButton->setEnabled(m_rawAccess);
        if (!m_rawAccess) {
            m_writeButton->setToolTip(tr("Requires a librtlsdr build with raw register access exports."));
        }
        QPushButton *closeButton = new QPushButton(tr("Close"), this);
        bottom->addWidget(m_writeButton);
        bottom->addWidget(closeButton);
        root->addLayout(bottom);

        connect(defaultButton, &QPushButton::clicked, this, [this]() {
            int t[RtlSdrFir::kTapCount];
            for (int i = 0; i < RtlSdrFir::kTapCount; i++) t[i] = RtlSdrFir::kDefaultTaps[i];
            setTaps(t);
            setStatus(tr("Loaded the stock DAB/FM default taps."));
        });
        connect(wideButton, &QPushButton::clicked, this, [this]() {
            int t[RtlSdrFir::kTapCount];
            for (int i = 0; i < RtlSdrFir::kTapCount; i++) t[i] = RtlSdrFir::kWideTaps[i];
            setTaps(t);
            setStatus(tr("Loaded the Wide flat 2.4 MS/s taps."));
        });
        connect(readButton, &QPushButton::clicked, this, [this]() {
            int t[RtlSdrFir::kTapCount];
            if (m_source && m_source->getFirTaps(t)) {
                setTaps(t);
                setStatus(tr("Loaded the 16 half-taps read back from the chip."));
            } else {
                setStatus(tr("Chip tap readback is not available yet."));
            }
            refreshChip();
        });
        connect(loadButton, &QPushButton::clicked, this, [this]() {
            const QString path = QFileDialog::getOpenFileName(
                this, tr("Load FIR taps"), QString(),
                tr("FIR tap files (*.txt *.csv);;All files (*)"));
            if (path.isEmpty()) return;
            int t[RtlSdrFir::kTapCount];
            QString err;
            if (loadFirTapsFile(path, t, &err)) {
                setTaps(t);
                setStatus(tr("Loaded %1 taps from %2").arg(RtlSdrFir::kTapCount).arg(path));
            } else {
                setStatus(tr("Load failed: %1").arg(err));
            }
        });
        connect(saveButton, &QPushButton::clicked, this, [this]() {
            const QString path = QFileDialog::getSaveFileName(
                this, tr("Save FIR taps"), QString(),
                tr("FIR tap files (*.txt *.csv);;All files (*)"));
            if (path.isEmpty()) return;
            int t[RtlSdrFir::kTapCount];
            readTaps(t);
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                setStatus(tr("Save failed: %1").arg(file.errorString()));
                return;
            }
            QTextStream out(&file);
            out << "# RTL2832U IF FIR half-taps, outer to inner (16 signed integers)\n";
            out << "# taps 0..7: -128..127, taps 8..15: -2048..2047, sample rate 28.8 MHz\n";
            for (int row = 0; row < 2; row++) {
                for (int col = 0; col < 8; col++) {
                    if (col) out << ", ";
                    out << t[row * 8 + col];
                }
                out << "\n";
            }
            setStatus(tr("Saved 16 taps to %1").arg(path));
        });
        connect(designButton, &QPushButton::clicked, this, [this]() {
            int t[RtlSdrFir::kTapCount];
            bool clamped = false;
            RtlSdrFir::designLowpass(m_cutoffSpin->value() * 1e6, m_windowCombo->currentIndex(), t, &clamped);
            setTaps(t);
            setStatus(clamped
                ? tr("Designed low-pass, but some taps were clamped to the chip's bit ranges.")
                : tr("Designed a normalized 32-tap low-pass at %1 MHz.").arg(m_cutoffSpin->value(), 0, 'f', 3));
        });
        connect(normButton, &QPushButton::clicked, this, [this]() {
            int t[RtlSdrFir::kTapCount];
            readTaps(t);
            bool clamped = false;
            if (RtlSdrFir::normalizeTaps(t, &clamped)) {
                setTaps(t);
                setStatus(clamped
                    ? tr("Normalized to DC sum 2048, but some taps were clamped to the chip's bit ranges.")
                    : tr("Normalized to DC sum 2048 (full sum 4096)."));
            } else {
                setStatus(tr("Cannot normalize: the half-tap sum must be positive."));
            }
        });
        connect(m_writeButton, &QPushButton::clicked, this, [this]() {
            int t[RtlSdrFir::kTapCount];
            readTaps(t);
            if (!RtlSdrFir::tapsValid(t)) {
                setStatus(tr("Invalid taps: values are outside the chip ranges."));
                return;
            }
            if (m_apply) m_apply(t);
            setStatus(tr("Custom FIR write requested. The chip readback will update when the device thread completes it."));
            refreshChip();
        });
        connect(closeButton, &QPushButton::clicked, this, [this]() { accept(); });

        connect(&m_chipTimer, &QTimer::timeout, this, [this]() { refreshChip(); });
        m_chipTimer.start(400);

        updateSummary();
        refreshChip();
    }

private:
    void readTaps(int taps[RtlSdrFir::kTapCount]) const
    {
        for (int i = 0; i < RtlSdrFir::kTapCount; i++) taps[i] = m_spin[i]->value();
    }

    void setTaps(const int taps[RtlSdrFir::kTapCount])
    {
        m_updating = true;
        for (int i = 0; i < RtlSdrFir::kTapCount; i++) m_spin[i]->setValue(taps[i]);
        m_updating = false;
        updateSummary();
    }

    void setStatus(const QString &text)
    {
        m_statusLabel->setText(text);
    }

    void updateSummary()
    {
        int t[RtlSdrFir::kTapCount];
        readTaps(t);
        const int half = RtlSdrFir::sumHalf(t);
        const double dcDb = RtlSdrFir::magnitudeDb(t, 0.0);
        m_sumLabel->setText(tr("%1 (%2)").arg(half).arg(2 * half));
        m_dcLabel->setText(tr("%1 dB re 4096").arg(dcDb, 0, 'f', 2));
        double f = 0.0;
        if (RtlSdrFir::findCutoffDb(t, 3.0, &f)) {
            m_cut3Label->setText(tr("%1 MHz").arg(f / 1e6, 0, 'f', 3));
        } else {
            m_cut3Label->setText(tr("not reached below 14.4 MHz"));
        }
        if (RtlSdrFir::findCutoffDb(t, 40.0, &f)) {
            m_cut40Label->setText(tr("%1 MHz").arg(f / 1e6, 0, 'f', 3));
        } else {
            m_cut40Label->setText(tr("not reached below 14.4 MHz"));
        }
        m_plot->setTaps(t);
    }

    void refreshChip()
    {
        int chip[RtlSdrFir::kTapCount];
        if (!m_source || !m_source->getFirTaps(chip)) {
            m_chipLabel->setText(tr("Chip readback: unavailable (device not running or raw access missing)"));
            return;
        }
        int edited[RtlSdrFir::kTapCount];
        readTaps(edited);
        bool same = true;
        for (int i = 0; i < RtlSdrFir::kTapCount; i++) {
            if (chip[i] != edited[i]) { same = false; break; }
        }
        if (same) {
            m_chipLabel->setText(tr("Chip readback: matches editor (half-sum %1)").arg(RtlSdrFir::sumHalf(chip)));
        } else {
            m_chipLabel->setText(tr("Chip readback: differs (chip half-sum %1, editor half-sum %2)")
                    .arg(RtlSdrFir::sumHalf(chip)).arg(RtlSdrFir::sumHalf(edited)));
        }
    }

    RTLSDRInput *m_source = nullptr;
    std::function<void(const int *)> m_apply;
    bool m_rawAccess = false;
    bool m_updating = false;
    QSpinBox *m_spin[RtlSdrFir::kTapCount] = {};
    FirResponsePlot *m_plot = nullptr;
    QLabel *m_sumLabel = nullptr;
    QLabel *m_dcLabel = nullptr;
    QLabel *m_cut3Label = nullptr;
    QLabel *m_cut40Label = nullptr;
    QDoubleSpinBox *m_cutoffSpin = nullptr;
    QComboBox *m_windowCombo = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_chipLabel = nullptr;
    QPushButton *m_writeButton = nullptr;
    QTimer m_chipTimer;
};

} // namespace

RTLSDRGui::RTLSDRGui(DeviceUISet *deviceUISet, QWidget* parent) :
	DeviceGUI(parent),
	ui(new Ui::RTLSDRGui),
	m_doApplySettings(true),
	m_forceSettings(true),
	m_settings(),
    m_sampleRateMode(true),
	m_sampleSource(nullptr)
{
    m_deviceUISet = deviceUISet;
    setAttribute(Qt::WA_DeleteOnClose, true);
    m_sampleSource = (RTLSDRInput*) m_deviceUISet->m_deviceAPI->getSampleSource();

    ui->setupUi(getContents());
    // Stock SDRangel pins the window size, but this panel has many sliders: the width is
    // resizable (min 360) so the sliders get the room; height follows the visible controls.
    {
        QWidget *host = getContents();
        QSizePolicy sp = host->sizePolicy();
        sp.setHorizontalPolicy(QSizePolicy::Expanding);
        sp.setVerticalPolicy(QSizePolicy::Fixed);
        host->setSizePolicy(sp);
        host->setMinimumSize(360, 240);
        host->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    }
    setupRegisterPanel();
    sizeToContents();
    getContents()->setStyleSheet("#RTLSDRGui { background-color: rgb(64, 64, 64); }");
    m_helpURL = "plugins/samplesource/rtlsdr/readme.md";
	ui->centerFrequency->setColorMapper(ColorMapper(ColorMapper::GrayGold));
	updateFrequencyLimits();

    ui->sampleRate->setColorMapper(ColorMapper(ColorMapper::GrayGreenYellow));

    ui->rfBW->setColorMapper(ColorMapper(ColorMapper::GrayYellow));
    ui->rfBW->setValueRange(4, 0, 10000);

    connect(this, SIGNAL(customContextMenuRequested(const QPoint &)), this, SLOT(openDeviceSettingsDialog(const QPoint &)));
	connect(&m_updateTimer, SIGNAL(timeout()), this, SLOT(updateHardware()));
	connect(deviceUISet->m_deviceAPI, &DeviceAPI::stateChanged, this, &RTLSDRGui::updateStatus);
	connect(&m_levelTimer, &QTimer::timeout, this, &RTLSDRGui::updateLevel);
	connect(&m_swAgcTimer, &QTimer::timeout, this, &RTLSDRGui::updateSwAgcReadback);
	m_levelTimer.start(500);
	m_swAgcTimer.start(50);
	// Progress polling while the auto-gain sweep is running: fast enough to show each step.
	m_autoTimer.setTimerType(Qt::PreciseTimer);
	m_autoTimer.setInterval(50);
	connect(&m_autoTimer, &QTimer::timeout, this, [this]() {
		if (!m_sampleSource) {
			m_autoTimer.stop();
			return;
		}
		updateRegisterReadback();
		if (!m_sampleSource->isDeRunning() && !m_deRequested) {
			m_autoTimer.stop();
		} else if (m_deRequested && !m_sampleSource->isDeRunning()
		           && !m_sampleSource->deRan() && m_sampleSource->getDeProgress() == 0
		           && m_autoClock.elapsed() > 2000) {
			// The sweep never started (device stopped or no thread): give up quietly.
			// Progress must still be zero: a sweep that has run takes longer than 2 s on weak
			// signals, and deStop briefly clears running before setting deRan.
			m_deRequested = false;
			if (m_autoButton) { m_autoButton->setText(tr("A")); }
			m_autoTimer.stop();
			updateRegisterReadback();
		}
	});
	updateStatus();

	displaySettings();
    makeUIConnections();
    m_resizer.enableChildMouseTracking();

	m_gains = m_sampleSource->getGains();
    rtlsdr_tuner tunerType = m_sampleSource->getTunerType();
    m_agcGainLadder = (tunerType == RTLSDR_TUNER_R820T) || (tunerType == RTLSDR_TUNER_R828D);
	displayGains();

    // Disable widgets not relevant for this tuner
    bool offsetTuningEnabled = (tunerType != RTLSDR_TUNER_R820T) && (tunerType != RTLSDR_TUNER_R828D);
    if (!offsetTuningEnabled) {
        ui->offsetTuning->setEnabled(false);
    }
    ui->tunerType->setText("Tuner: " + m_sampleSource->getTunerName());

	connect(&m_inputMessageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()), Qt::QueuedConnection);
    m_sampleSource->setMessageQueueToGUI(&m_inputMessageQueue);
}

RTLSDRGui::~RTLSDRGui()
{
    qDebug("RTLSDRGui::~RTLSDRGui");
	delete ui;
    qDebug("RTLSDRGui::~RTLSDRGui: end");
}

void RTLSDRGui::resetToDefaults()
{
	m_settings.resetToDefaults();
	displaySettings();
    m_forceSettings = true;
	sendSettings();
}

void RTLSDRGui::on_dcOffset_toggled(bool checked)
{
	m_settings.m_dcBlock = checked;
    m_settingsKeys.append("dcBlock");
	sendSettings();
}

void RTLSDRGui::on_iqImbalance_toggled(bool checked)
{
	m_settings.m_iqImbalance = checked;
    m_settingsKeys.append("iqImbalance");
	sendSettings();
}

QByteArray RTLSDRGui::serialize() const
{
    return m_settings.serialize();
}

bool RTLSDRGui::deserialize(const QByteArray& data)
{
    if(m_settings.deserialize(data))
    {
        displayGains();
        displaySettings();
        m_forceSettings = true;
        sendSettings();
        return true;
    }
    else
    {
        resetToDefaults();
        return false;
    }
}

bool RTLSDRGui::handleMessage(const Message& message)
{
	if (RTLSDRInput::MsgConfigureRTLSDR::match(message))
	{
        auto& cfg = (const RTLSDRInput::MsgConfigureRTLSDR&) message;

        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }

        blockApplySettings(true);
        displayGains();
        displaySettings();
        blockApplySettings(false);
        return true;
	}
	else if (RTLSDRInput::MsgStartStop::match(message))
    {
        auto& notif = (const RTLSDRInput::MsgStartStop&) message;
        blockApplySettings(true);
        ui->startStop->setChecked(notif.getStartStop());
        blockApplySettings(false);

        return true;
    }
	else
	{
		return false;
	}
}

void RTLSDRGui::handleInputMessages()
{
    Message* message;

    while ((message = m_inputMessageQueue.pop()) != nullptr)
    {
        qDebug("RTLSDRGui::handleInputMessages: message: %s", message->getIdentifier());

        if (DSPSignalNotification::match(*message))
        {
            auto* notif = (const DSPSignalNotification*) message;
            m_sampleRate = notif->getSampleRate();
            m_deviceCenterFrequency = notif->getCenterFrequency();
            qDebug("RTLSDRGui::handleInputMessages: DSPSignalNotification: SampleRate:%d, CenterFrequency:%llu", notif->getSampleRate(), notif->getCenterFrequency());
            updateSampleRateAndFrequency();

            delete message;
        }
        else
        {
            if (!handleMessage(*message))
            {
                qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
            }
            delete message;
        }
    }
}

void RTLSDRGui::updateSampleRateAndFrequency()
{
    m_deviceUISet->getSpectrum()->setSampleRate(m_sampleRate);
    m_deviceUISet->getSpectrum()->setCenterFrequency(m_deviceCenterFrequency);
    displaySampleRate();
}

void RTLSDRGui::updateFrequencyLimits()
{
    // values in kHz
    qint64 deltaFrequency = m_settings.m_transverterMode ? m_settings.m_transverterDeltaFrequency/1000 : 0;
    qint64 minLimit = (m_settings.m_noModMode ? RTLSDRInput::frequencyLowRangeMin : m_sampleSource->getFrequencyHighRangeMin()) + deltaFrequency;
    qint64 maxLimit = (m_settings.m_noModMode ? RTLSDRInput::frequencyLowRangeMax : RTLSDRInput::frequencyHighRangeMax) + deltaFrequency;

    if (m_settings.m_transverterMode)
    {
        minLimit = minLimit < 0 ? 0 : minLimit > 999999999 ? 999999999 : minLimit;
        maxLimit = maxLimit < 0 ? 0 : maxLimit > 999999999 ? 999999999 : maxLimit;
        ui->centerFrequency->setValueRange(9, minLimit, maxLimit);
    }
    else
    {
        minLimit = minLimit < 0 ? 0 : minLimit > 9999999 ? 9999999 : minLimit;
        maxLimit = maxLimit < 0 ? 0 : maxLimit > 9999999 ? 9999999 : maxLimit;
        ui->centerFrequency->setValueRange(7, minLimit, maxLimit);
    }
    qDebug("RTLSDRGui::updateFrequencyLimits: delta: %lld min: %lld max: %lld", deltaFrequency, minLimit, maxLimit);
}



void RTLSDRGui::displayGains()
{
    if (m_agcGainLadder)
    {
        // R820T/R828D: LNA/MIX/VGA move in parallel by percentage of each control range.
        // Read the stages the chip is actually using - including the LNA/MIX indices an AGC
        // has settled on - and place the slider at their common percentage. Reading VGA alone
        // loses the front-end stages when an AGC owns them.
        int lna = m_settings.m_lnaGain & 0x0f;
        int mix = m_settings.m_mixGain & 0x0f;
        if (m_sampleSource) {
            const int r05 = m_sampleSource->getReg05();
            const int r07 = m_sampleSource->getReg07();
            if (r05 >= 0) lna = r05 & 0x0f;
            if (r07 >= 0) mix = r07 & 0x0f;
        }
        int vgaWord = m_sVgaCode ? m_sVgaCode->value() : pinWordFromSettings(m_settings.m_rtlAgc);
        if (m_settings.m_swAgc && m_sampleSource) {
            const int driven = m_sampleSource->getSwAgcDriven();
            if (driven >= kR82xxIfAgcRawMin) vgaWord = driven;
        }
        const int pos = rtlSdrAgcLadderPosForStages(lna, mix, vgaWord);
        float lnaDb = s_lnaGainDb(qBound(0, lna, 15));
        float mixDb = s_mixGainDb(qBound(0, mix, 15));
        bool approx = false;
        if (m_sampleSource) {
            const int r05 = m_sampleSource->getReg05();
            const int r07 = m_sampleSource->getReg07();
            const bool lnaAgc = (r05 >= 0) && ((r05 & 0x10) == 0);
            const bool mixAgc = (r07 >= 0) && ((r07 & 0x10) != 0);
            const int pLna = m_sampleSource->getAgcProbeLnaDbTenths();
            const int pMix = m_sampleSource->getAgcProbeMixDbTenths();
            if (lnaAgc) {
                if (pLna > -90000) lnaDb = pLna / 10.0f; else approx = true;
            }
            if (mixAgc) {
                if (pMix > -90000) mixDb = pMix / 10.0f; else approx = true;
            }
        }
        const float totalDb = lnaDb + mixDb + r82xxIfAgcRawToGainDb(vgaWord);
        const QSignalBlocker b(ui->gain);
        ui->gainText->setText(tr("%1%2 dB").arg(approx ? QStringLiteral("~") : QString())
                                          .arg(totalDb, 0, 'f', 1));
        ui->gain->setMaximum(kRtlSdrAgcLadderSize - 1);
        ui->gain->setEnabled(!m_settings.m_swAgc);
        ui->gain->setValue(pos);
        return;
    }

    if (!m_gains.empty())
    {
        // Stock front-end Gain slider: nearest driver gain value for current LNA/MIX indices.
        const int lna = m_settings.m_lnaGain & 0x0f;
        const int mix = m_settings.m_mixGain & 0x0f;
        const int gainTenths = qRound((s_lnaGainDb(lna) + s_mixGainDb(mix)) * 10.0f);
        int dist = abs(gainTenths - m_gains[0]);
        int pos = 0;
        for (uint i = 1; i < m_gains.size(); i++) {
            if (abs(gainTenths - m_gains[i]) < dist) {
                dist = abs(gainTenths - m_gains[i]);
                pos = i;
            }
        }
        const QSignalBlocker b(ui->gain);
        ui->gainText->setText(tr("%1.%2").arg(m_gains[pos] / 10).arg(abs(m_gains[pos] % 10)));
        ui->gain->setMaximum((int) (m_gains.size() - 1));
        ui->gain->setEnabled(true);
        ui->gain->setValue(pos);
    }
    else
    {
        ui->gain->setMaximum(0);
        ui->gain->setEnabled(false);
        ui->gain->setValue(0);
    }
}

void RTLSDRGui::displaySampleRate()
{
    ui->sampleRate->blockSignals(true);
    displayFcTooltip();

    if (m_sampleRateMode)
    {
        ui->sampleRateMode->setStyleSheet("QToolButton { background:rgb(60,60,60); }");
        ui->sampleRateMode->setText("SR");

        if (m_settings.m_lowSampleRate) {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateLowRangeMin, RTLSDRInput::sampleRateLowRangeMax);
        } else {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateHighRangeMin, RTLSDRInput::sampleRateHighRangeMax);
        }

        ui->sampleRate->setValue(m_settings.m_devSampleRate);
        ui->sampleRate->setToolTip("Device to host sample rate (S/s)");
        ui->deviceRateText->setToolTip("Baseband sample rate (S/s)");
        uint32_t basebandSampleRate = m_settings.m_devSampleRate/(1<<m_settings.m_log2Decim);
        ui->deviceRateText->setText(tr("%1k").arg(QString::number((float) basebandSampleRate / 1000.0f, 'g', 5)));
    }
    else
    {
        ui->sampleRateMode->setStyleSheet("QToolButton { background:rgb(50,50,50); }");
        ui->sampleRateMode->setText("BB");

        if (m_settings.m_lowSampleRate) {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateLowRangeMin/(1<<m_settings.m_log2Decim), RTLSDRInput::sampleRateLowRangeMax/(1<<m_settings.m_log2Decim));
        } else {
            ui->sampleRate->setValueRange(7, RTLSDRInput::sampleRateHighRangeMin/(1<<m_settings.m_log2Decim), RTLSDRInput::sampleRateHighRangeMax/(1<<m_settings.m_log2Decim));
        }

        ui->sampleRate->setValue(m_settings.m_devSampleRate/(1<<m_settings.m_log2Decim));
        ui->sampleRate->setToolTip("Baseband sample rate (S/s)");
        ui->deviceRateText->setToolTip("Device to host sample rate (S/s)");
        ui->deviceRateText->setText(tr("%1k").arg(QString::number((float) m_settings.m_devSampleRate / 1000.0f, 'g', 5)));
    }

    ui->sampleRate->blockSignals(false);
}

void RTLSDRGui::displayFcTooltip()
{
    int32_t fShift = DeviceSampleSource::calculateFrequencyShift(
        m_settings.m_log2Decim,
        (DeviceSampleSource::fcPos_t) m_settings.m_fcPos,
        m_settings.m_devSampleRate,
        DeviceSampleSource::FrequencyShiftScheme::FSHIFT_STD
    );
    ui->fcPos->setToolTip(tr("Relative position of device center frequency: %1 kHz").arg(QString::number((float) fShift / 1000.0f, 'g', 5)));
}

void RTLSDRGui::displaySettings()
{
    setTitle(m_settings.m_title);
    getDeviceUISet()->m_mainSpectrumGUI->setTitle(m_settings.m_title);
    ui->transverter->setDeltaFrequency(m_settings.m_transverterDeltaFrequency);
    ui->transverter->setDeltaFrequencyActive(m_settings.m_transverterMode);
    ui->transverter->setIQOrder(m_settings.m_iqOrder);
    updateFrequencyLimits();
	ui->centerFrequency->setValue(m_settings.m_centerFrequency / 1000);
	displaySampleRate();
	ui->rfBW->setValue(m_settings.m_rfBandwidth / 1000);
	ui->dcOffset->setChecked(m_settings.m_dcBlock);
	ui->iqImbalance->setChecked(m_settings.m_iqImbalance);
	ui->ppm->setValue(m_settings.m_loPpmCorrection);
	ui->ppmText->setText(tr("%1").arg(m_settings.m_loPpmCorrection));
	ui->decim->setCurrentIndex(m_settings.m_log2Decim);
	ui->fcPos->setCurrentIndex((int) m_settings.m_fcPos);
	ui->checkBox->setChecked(m_settings.m_noModMode);
	// Legacy combined hardware AGC checkbox state (hidden in the UI): reflects both tuner
	// hardware AGC loops being on, LNA AGC and MIX AGC. SAGC and DAGC are not touched by it.
	{
		const QSignalBlocker b(ui->agc);
		ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode);
	}
	if (m_cAgcExt) {
		const QSignalBlocker b(m_cAgcExt);
		m_cAgcExt->setChecked(m_settings.m_agc);
	}
	ui->lowSampleRate->setChecked(m_settings.m_lowSampleRate);
	ui->offsetTuning->setChecked(m_settings.m_offsetTuning);
	ui->biasT->setChecked(m_settings.m_biasTee);
    displayReplayLength();
    displayReplayOffset();
    displayReplayStep();
    ui->replayLoop->setChecked(m_settings.m_replayLoop);
    if (m_wideToggle) {
        const QSignalBlocker b(m_wideToggle);
        m_wideToggle->setChecked(m_settings.m_showControls == RTLSDRSettings::SHOW_WIDE);
    }
    applyShowControls();
}

void RTLSDRGui::sendSettings(int intervalMs)
{
	if (!m_updateTimer.isActive()) {
		m_updateTimer.start(intervalMs);
	} else if (intervalMs < m_updateTimer.interval()) {
		m_updateTimer.start(intervalMs);
	}
}

void RTLSDRGui::on_centerFrequency_changed(quint64 value)
{
	m_settings.m_centerFrequency = value * 1000;
    m_settingsKeys.append("centerFrequency");
	sendSettings();
}

void RTLSDRGui::on_decim_currentIndexChanged(int index)
{
	if ((index <0) || (index > 6)) {
		return;
	}

	m_settings.m_log2Decim = index;
    displaySampleRate();

    if (m_sampleRateMode) {
        m_settings.m_devSampleRate = (int) ui->sampleRate->getValueNew();
    } else {
        m_settings.m_devSampleRate = (int) ui->sampleRate->getValueNew() * (1 << m_settings.m_log2Decim);
    }

    m_settingsKeys.append("log2Decim");
    m_settingsKeys.append("devSampleRate");
	sendSettings();
}

void RTLSDRGui::on_fcPos_currentIndexChanged(int index)
{
    m_settings.m_fcPos = (RTLSDRSettings::fcPos_t) (index < 0 ? 0 : index > 2 ? 2 : index);
    displayFcTooltip();
    m_settingsKeys.append("fcPos");
    sendSettings();
}

void RTLSDRGui::on_ppm_valueChanged(int value)
{
	if ((value > 200) || (value < -200)) {
		return;
	}

	ui->ppmText->setText(tr("%1").arg(value));
	m_settings.m_loPpmCorrection = value;
    m_settingsKeys.append("loPpmCorrection");

	sendSettings();
}

void RTLSDRGui::applyGainStaircase(int pos)
{
    int gain = 0, lna = 0, mix = 0, vgaWord = 0;
    if (m_agcGainLadder)
    {
        if (m_settings.m_swAgc) {
            displayGains(); // SAGC owns all three stages
            return;
        }
        if (pos < 0 || pos >= kRtlSdrAgcLadderSize) return;
        const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos);
        lna = step.lna;
        mix = step.mix;
        vgaWord = step.vgaWord;
        gain = rtlSdrAgcLadderGainTenths(pos);
    }
    else
    {
        if (pos < 0 || pos >= (int) m_gains.size()) return;
        gain = m_gains[pos];
        r82xxTandemGainToIndices(gain, &lna, &mix);
    }
    {
        const QSignalBlocker b1(m_sLnaGain);
        const QSignalBlocker b2(m_sMixGain);
        const QSignalBlocker b3(m_cLnaMode);
        const QSignalBlocker b4(m_cMixMode);
        const QSignalBlocker b5(ui->agc);
        if (m_sLnaGain) m_sLnaGain->setValue(lna);
        if (m_sMixGain) m_sMixGain->setValue(mix);
        if (m_cLnaMode) m_cLnaMode->setChecked(false);
        if (m_cMixMode) m_cMixMode->setChecked(false);
        if (ui->agc) ui->agc->setChecked(false);
    }
    if (m_agcGainLadder) {
        ui->gainText->setText(tr("%1 dB").arg(s_ladderPosDb(pos), 0, 'f', 1));
    } else {
        ui->gainText->setText(tr("%1.%2").arg(gain / 10).arg(abs(gain % 10)));
    }
    m_settings.m_gain = gain;
    m_settings.m_lnaGain = lna;
    m_settings.m_lnaGainMode = true;    // manual
    m_settings.m_mixGain = mix;
    m_settings.m_mixGainMode = false;   // manual
    m_regEditHold.restart();
    m_settingsKeys.append("gain");
    m_settingsKeys.append("lnaGain");
    m_settingsKeys.append("lnaGainMode");
    m_settingsKeys.append("mixGain");
    m_settingsKeys.append("mixGainMode");
    if (m_agcGainLadder && !m_settings.m_swAgc)
    {
        // Manual mode: the main Gain slider also drives the VGA pin word in tandem.
        m_settings.m_vgaMode = true;
        m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, vgaWord);
        if (m_sVgaCode) {
            const QSignalBlocker b(m_sVgaCode);
            m_sVgaCode->setRange(kR82xxIfAgcRawMin, kR82xxIfAgcRawMax);
            m_sVgaCode->setValue(vgaWord);
        }
        m_settingsKeys.append("vgaMode");
        m_settingsKeys.append("rtlAgc");
    }
    sendSettings(200);
}

void RTLSDRGui::on_gain_valueChanged(int value)
{
    if (m_agcGainLadder)
    {
        if (value < 0 || value >= kRtlSdrAgcLadderSize) return;
    }
    else if (value < 0 || value >= (int) m_gains.size())
    {
        return;
    }
    applyGainStaircase(value);
}


void RTLSDRGui::on_startStop_toggled(bool checked)
{
    if (m_doApplySettings)
    {
        RTLSDRInput::MsgStartStop *message = RTLSDRInput::MsgStartStop::create(checked);
        m_sampleSource->getInputMessageQueue()->push(message);
    }
}

void RTLSDRGui::on_transverter_clicked()
{
    m_settings.m_transverterMode = ui->transverter->getDeltaFrequencyAcive();
    m_settings.m_transverterDeltaFrequency = ui->transverter->getDeltaFrequency();
    m_settings.m_iqOrder = ui->transverter->getIQOrder();
    qDebug("RTLSDRGui::on_transverter_clicked: %lld Hz %s", m_settings.m_transverterDeltaFrequency, m_settings.m_transverterMode ? "on" : "off");
    updateFrequencyLimits();
    m_settings.m_centerFrequency = ui->centerFrequency->getValueNew()*1000;
    m_settingsKeys.append("transverterMode");
    m_settingsKeys.append("transverterDeltaFrequency");
    m_settingsKeys.append("iqOrder");
    m_settingsKeys.append("centerFrequency");
    sendSettings();
}

void RTLSDRGui::on_sampleRateMode_toggled(bool checked)
{
    m_sampleRateMode = checked;
    displaySampleRate();
}

void RTLSDRGui::on_biasT_stateChanged(int state)
{
	m_settings.m_biasTee = (state == Qt::Checked);
    m_settingsKeys.append("biasTee");
	sendSettings();
}

void RTLSDRGui::updateHardware()
{
    if (m_doApplySettings)
    {
        RTLSDRInput::MsgConfigureRTLSDR* message = RTLSDRInput::MsgConfigureRTLSDR::create(m_settings, m_settingsKeys, m_forceSettings);
        m_sampleSource->getInputMessageQueue()->push(message);
        m_forceSettings = false;
        m_settingsKeys.clear();
        m_updateTimer.stop();
    }
}

void RTLSDRGui::updateStatus()
{
    int state = m_deviceUISet->m_deviceAPI->state();

    switch(state)
    {
        case DeviceAPI::StNotStarted:
            ui->startStop->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
            break;
        case DeviceAPI::StIdle:
            ui->startStop->setStyleSheet("QToolButton { background-color : blue; }");
            break;
        case DeviceAPI::StRunning:
            ui->startStop->setStyleSheet("QToolButton { background-color : green; }");
            break;
        case DeviceAPI::StError:
            ui->startStop->setStyleSheet("QToolButton { background-color : red; }");
            MessageDialog::information(this, tr("Message"), m_deviceUISet->m_deviceAPI->errorMessage());
            break;
        default:
            break;
    }
}

void RTLSDRGui::updateLevel()
{
    updateRegisterReadback();

    const int state = m_deviceUISet->m_deviceAPI->state();

    // StReady is a running engine that has not yet been started from the API/UI; the samples
    // are flowing in both cases, so both are worth showing a level for
    if ((state != DeviceAPI::StRunning) && (state != DeviceAPI::StReady)) {
        if (m_levelTable) {
            const QColor normalColor(225, 225, 225);
            const QColor mutedColor(170, 170, 170);
            auto resetCell = [&](int row, int col, const QString &text, const QColor &color) {
                QTableWidgetItem *it = m_levelTable->item(row, col);
                if (!it) return;
                it->setText(text);
                it->setForeground(QBrush(color));
                QFont f = it->font();
                f.setBold(false);
                it->setFont(f);
            };
            resetCell(0, 1, QStringLiteral("--"), normalColor);
            resetCell(0, 2, QStringLiteral("--"), normalColor);
            resetCell(0, 3, QStringLiteral("--"), normalColor);
            resetCell(1, 1, QStringLiteral("--"), normalColor);
            resetCell(1, 2, QStringLiteral("--"), normalColor);
            resetCell(1, 3, QStringLiteral("--"), normalColor);
        }
        return;
    }

    const float peak = m_sampleSource->getPeakDbfs();
    const float rms = m_sampleSource->getRmsDbfs();
    const float clip = m_sampleSource->getClipPercent();
    const bool overload = clip >= 0.1f;

    if (m_levelTable) {
        const QColor normalColor(225, 225, 225);
        const QColor warnColor(255, 90, 90);
        auto setCell = [&](int row, int col, const QString &text, bool warning) {
            QTableWidgetItem *it = m_levelTable->item(row, col);
            if (!it) return;
            it->setText(text);
            it->setForeground(QBrush(warning ? warnColor : normalColor));
            QFont f = it->font();
            f.setBold(warning);
            it->setFont(f);
        };

        setCell(0, 1, QString::number(peak, 'f', 1), false);
        setCell(0, 2, QString::number(rms, 'f', 1), false);
        setCell(0, 3, QString::number(clip, 'f', 2), overload);

        const float latchedPeak = m_sampleSource->getLatchedPeakDbfs();
        const float latchedRms = m_sampleSource->getLatchedRmsDbfs();
        const float latchedClip = m_sampleSource->getLatchedClipPercent();
        setCell(1, 1, QString::number(latchedPeak, 'f', 1), latchedPeak >= -0.5f);
        setCell(1, 2, QString::number(latchedRms, 'f', 1), false);
        setCell(1, 3, QString::number(latchedClip, 'f', 2), latchedClip > 0.0f);
    }
}

void RTLSDRGui::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void RTLSDRGui::on_checkBox_stateChanged(int state)
{
	if (state == Qt::Checked)
	{
        ui->offsetTuning->setEnabled(false);
        m_settings.m_noModMode = true;
	    updateFrequencyLimits();
		ui->centerFrequency->setValue(7000);
		m_settings.m_centerFrequency = 7000 * 1000;
	}
	else
	{
        ui->offsetTuning->setEnabled(true);
        m_settings.m_noModMode = false;
	    updateFrequencyLimits();
		ui->centerFrequency->setValue(435000);
		m_settings.m_centerFrequency = 435000 * 1000;
	}

    m_settingsKeys.append("noModMode");
    m_settingsKeys.append("centerFrequency");
	sendSettings();
}

void RTLSDRGui::on_agc_stateChanged(int state)
{
    // Legacy combined hardware AGC handler (its checkbox is hidden; the separate LNA and MIX
    // AGC checkboxes are the visible controls). It switches the tuner's own hardware AGC loops
    // together: LNA AGC (R05[4] = 0) and MIX AGC (R07[4] = 1). SAGC and RTL2832U DAGC are
    // independent and not touched here.
    const bool on = (state == Qt::Checked);
    m_settings.m_lnaGainMode = !on;   // bit 4 = 1 means manual
    m_settings.m_mixGainMode = on;    // bit 4 = 1 means AGC
    if (m_cLnaMode) {
        const QSignalBlocker b(m_cLnaMode);
        m_cLnaMode->setChecked(on);
    }
    if (m_cMixMode) {
        const QSignalBlocker b(m_cMixMode);
        m_cMixMode->setChecked(on);
    }
    m_settingsKeys.append("lnaGainMode");
    m_settingsKeys.append("mixGainMode");
    sendSettings();
}

void RTLSDRGui::on_sampleRate_changed(quint64 value)
{
    if (m_sampleRateMode) {
        m_settings.m_devSampleRate = (int) value;
    } else {
        m_settings.m_devSampleRate = (int) (value * (1 << m_settings.m_log2Decim));
    }

    displayFcTooltip();
    m_settingsKeys.append("devSampleRate");
    sendSettings();
}

void RTLSDRGui::on_offsetTuning_toggled(bool checked)
{
    m_settings.m_offsetTuning = checked;
    m_settingsKeys.append("offsetTuning");
    sendSettings();
}

void RTLSDRGui::on_rfBW_changed(quint64 value)
{
    m_settings.m_rfBandwidth = (quint32) (value * 1000);
    m_settingsKeys.append("rfBandwidth");
    sendSettings();
}

void RTLSDRGui::on_lowSampleRate_toggled(bool checked)
{
    m_settings.m_lowSampleRate = checked;

    displaySampleRate();

    if (m_sampleRateMode) {
        m_settings.m_devSampleRate = (int) ui->sampleRate->getValueNew();
    } else {
        m_settings.m_devSampleRate = (int) (ui->sampleRate->getValueNew() * (1 << m_settings.m_log2Decim));
    }

    qDebug("RTLSDRGui::on_lowSampleRate_toggled: %d S/s", m_settings.m_devSampleRate);

    m_settingsKeys.append("lowSampleRate");
    m_settingsKeys.append("devSampleRate");
    sendSettings();
}

void RTLSDRGui::openDeviceSettingsDialog(const QPoint& p)
{
    if (m_contextMenuType == ContextMenuDeviceSettings)
    {
        BasicDeviceSettingsDialog dialog(this);
        dialog.setReplayBytesPerSecond(m_settings.m_devSampleRate * 2);
        dialog.setReplayLength(m_settings.m_replayLength);
        dialog.setReplayStep(m_settings.m_replayStep);
        dialog.setUseReverseAPI(m_settings.m_useReverseAPI);
        dialog.setReverseAPIAddress(m_settings.m_reverseAPIAddress);
        dialog.setReverseAPIPort(m_settings.m_reverseAPIPort);
        dialog.setReverseAPIDeviceIndex(m_settings.m_reverseAPIDeviceIndex);
        dialog.setDefaultTitle(getDefaultTitle());
        dialog.setTitle(m_settings.m_title);

        dialog.move(p);
        new DialogPositioner(&dialog, false);
        dialog.exec();

        if (dialog.result() == QDialog::Accepted)
        {
            m_settings.m_useReverseAPI = dialog.useReverseAPI();
            m_settings.m_reverseAPIAddress = dialog.getReverseAPIAddress();
            m_settings.m_reverseAPIPort = dialog.getReverseAPIPort();
            m_settings.m_reverseAPIDeviceIndex = dialog.getReverseAPIDeviceIndex();
            m_settings.m_replayLength = dialog.getReplayLength();
            m_settings.m_replayStep = dialog.getReplayStep();
            m_settings.m_title = dialog.getTitle();
            setTitle(m_settings.m_title);
            getDeviceUISet()->m_mainSpectrumGUI->setTitle(m_settings.m_title);
            displayReplayLength();
            displayReplayOffset();
            displayReplayStep();
            m_settingsKeys.append("useReverseAPI");
            m_settingsKeys.append("reverseAPIAddress");
            m_settingsKeys.append("reverseAPIPort");
            m_settingsKeys.append("reverseAPIDeviceIndex");
            m_settingsKeys.append("replayLength");
            m_settingsKeys.append("replayStep");
            m_settingsKeys.append("title");

            sendSettings();
        }
    }

    resetContextMenuType();
}

void RTLSDRGui::displayReplayLength()
{
    bool replayEnabled = m_settings.m_replayLength > 0.0f;
    if (!replayEnabled) {
        ui->replayOffset->setMaximum(0);
    } else {
        ui->replayOffset->setMaximum((int) (m_settings.m_replayLength * 10 - 1));
    }
    ui->replayLabel->setEnabled(replayEnabled);
    ui->replayOffset->setEnabled(replayEnabled);
    ui->replayOffsetText->setEnabled(replayEnabled);
    ui->replaySave->setEnabled(replayEnabled);
}

void RTLSDRGui::displayReplayOffset()
{
    bool replayEnabled = m_settings.m_replayLength > 0.0f;
    ui->replayOffset->setValue((int) (m_settings.m_replayOffset * 10));
    ui->replayOffsetText->setText(QString("%1s").arg(m_settings.m_replayOffset, 0, 'f', 1));
    ui->replayNow->setEnabled(replayEnabled && (m_settings.m_replayOffset > 0.0f));
    ui->replayPlus->setEnabled(replayEnabled && (std::round(m_settings.m_replayOffset * 10) < (float) ui->replayOffset->maximum()));
    ui->replayMinus->setEnabled(replayEnabled && (m_settings.m_replayOffset > 0.0f));
}

void RTLSDRGui::displayReplayStep()
{
    QString step;
    float intpart;
    float frac = modf(m_settings.m_replayStep, &intpart);
    if (frac == 0.0f) {
        step = QString::number((int)intpart);
    } else {
        step = QString::number(m_settings.m_replayStep, 'f', 1);
    }
    ui->replayPlus->setText(QString("+%1s").arg(step));
    ui->replayPlus->setToolTip(QString("Add %1 seconds to time delay").arg(step));
    ui->replayMinus->setText(QString("-%1s").arg(step));
    ui->replayMinus->setToolTip(QString("Remove %1 seconds from time delay").arg(step));
}

void RTLSDRGui::on_replayOffset_valueChanged(int value)
{
    m_settings.m_replayOffset = (float) value / 10.0f;
    displayReplayOffset();
    m_settingsKeys.append("replayOffset");
    sendSettings();
}

void RTLSDRGui::on_replayNow_clicked()
{
    ui->replayOffset->setValue(0);
}

void RTLSDRGui::on_replayPlus_clicked()
{
    ui->replayOffset->setValue((int) ((float) ui->replayOffset->value() + m_settings.m_replayStep * 10));
}

void RTLSDRGui::on_replayMinus_clicked()
{
    ui->replayOffset->setValue((int) ((float) ui->replayOffset->value() - m_settings.m_replayStep * 10));
}

void RTLSDRGui::on_replaySave_clicked()
{
    QFileDialog fileDialog(nullptr, "Select file to save IQ data to", "", "*.wav");
    fileDialog.setAcceptMode(QFileDialog::AcceptSave);
    if (fileDialog.exec())
    {
        QStringList fileNames = fileDialog.selectedFiles();
        if (!fileNames.empty())
        {
            RTLSDRInput::MsgSaveReplay *message = RTLSDRInput::MsgSaveReplay::create(fileNames[0]);
            m_sampleSource->getInputMessageQueue()->push(message);
        }
    }
}

void RTLSDRGui::on_replayLoop_toggled(bool checked)
{
    m_settings.m_replayLoop = checked;
    m_settingsKeys.append("replayLoop");
    sendSettings();
}

void RTLSDRGui::setReplayTime(float time)
{
    ui->replayOffset->setValue((int) std::ceil(time * 10.0f));
}

void RTLSDRGui::makeUIConnections() const
{
    QObject::connect(ui->centerFrequency, &ValueDial::changed, this, &RTLSDRGui::on_centerFrequency_changed);
    QObject::connect(ui->sampleRate, &ValueDial::changed, this, &RTLSDRGui::on_sampleRate_changed);
    QObject::connect(ui->offsetTuning, &QCheckBox::toggled, this, &RTLSDRGui::on_offsetTuning_toggled);
    QObject::connect(ui->rfBW, &ValueDial::changed, this, &RTLSDRGui::on_rfBW_changed);
    QObject::connect(ui->lowSampleRate, &ButtonSwitch::toggled, this, &RTLSDRGui::on_lowSampleRate_toggled);
    QObject::connect(ui->dcOffset, &ButtonSwitch::toggled, this, &RTLSDRGui::on_dcOffset_toggled);
    QObject::connect(ui->iqImbalance, &ButtonSwitch::toggled, this, &RTLSDRGui::on_iqImbalance_toggled);
    QObject::connect(ui->decim, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RTLSDRGui::on_decim_currentIndexChanged);
    QObject::connect(ui->fcPos, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RTLSDRGui::on_fcPos_currentIndexChanged);
    QObject::connect(ui->ppm, &QSlider::valueChanged, this, &RTLSDRGui::on_ppm_valueChanged);
    QObject::connect(ui->gain, &QSlider::valueChanged, this, &RTLSDRGui::on_gain_valueChanged);
    QObject::connect(ui->checkBox, &QCheckBox::stateChanged, this, &RTLSDRGui::on_checkBox_stateChanged);
    QObject::connect(ui->agc, &QCheckBox::stateChanged, this, &RTLSDRGui::on_agc_stateChanged);
    QObject::connect(ui->startStop, &ButtonSwitch::toggled, this, &RTLSDRGui::on_startStop_toggled);
    QObject::connect(ui->transverter, &TransverterButton::clicked, this, &RTLSDRGui::on_transverter_clicked);
    QObject::connect(ui->sampleRateMode, &QToolButton::toggled, this, &RTLSDRGui::on_sampleRateMode_toggled);
    QObject::connect(ui->biasT, &QCheckBox::stateChanged, this, &RTLSDRGui::on_biasT_stateChanged);
    QObject::connect(ui->replayOffset, &QSlider::valueChanged, this, &RTLSDRGui::on_replayOffset_valueChanged);
    QObject::connect(ui->replayNow, &QToolButton::clicked, this, &RTLSDRGui::on_replayNow_clicked);
    QObject::connect(ui->replayPlus, &QToolButton::clicked, this, &RTLSDRGui::on_replayPlus_clicked);
    QObject::connect(ui->replayMinus, &QToolButton::clicked, this, &RTLSDRGui::on_replayMinus_clicked);
    QObject::connect(ui->replaySave, &QToolButton::clicked, this, &RTLSDRGui::on_replaySave_clicked);
    QObject::connect(ui->replayLoop, &ButtonSwitch::toggled, this, &RTLSDRGui::on_replayLoop_toggled);
}


void RTLSDRGui::setupRegisterPanel()
{
    // The real UI lives on the child widget from setupUi(getContents()), not on this widget:
    // adding the panel to this->layout() put it on top of everything, which is what made the
    // device UI overlap.
    QWidget *host = getContents();
    QVBoxLayout *root = qobject_cast<QVBoxLayout *>(ui->verticalLayout);

    if (!root) {
        return;
    }

    m_wideWidgets.clear();

    // View toggle at the end of the last (replay) row, after the save icon: off = Normal
    // (stock UI), on = Wide (all added controls). A tooltip explains it.
    m_wideToggle = new QToolButton(host);
    m_wideToggle->setCheckable(true);
    m_wideToggle->setFixedSize(22, 22);
    m_wideToggle->setText(tr("W"));
    m_wideToggle->setToolTip(tr("Wide controls: off = Normal (stock UI), on = Wide (added gain and AGC controls)"));
    // Clear on/off look: same orange highlight the other active toggle buttons use.
    m_wideToggle->setStyleSheet(
        "QToolButton { background-color: rgb(64,64,64); color: rgb(210,210,210); border: 1px solid rgb(35,35,35); }"
        "QToolButton:checked { background-color: rgb(255,150,50); color: black; border: 1px solid rgb(180,100,20); }");
    ui->replayLayout->addWidget(m_wideToggle);
    connect(m_wideToggle, &QToolButton::toggled, this, [this](bool on) {
        m_settings.m_showControls = on ? RTLSDRSettings::SHOW_WIDE : RTLSDRSettings::SHOW_NORMAL;
        m_settingsKeys.append("showControls");
        applyShowControls();
        sendSettings();
    });

    QWidget *wideArea = new QWidget(host);
    QVBoxLayout *wideAreaLayout = new QVBoxLayout(wideArea);
    wideAreaLayout->setContentsMargins(0, 0, 0, 0);
    wideAreaLayout->setSpacing(2);

    // ---- Front end rows: shown in the Wide view. RF filter bypass and SAGC are the controls a
    // listener actually touches; no box title, it would waste a whole line. ----
    QWidget *feBox = new QWidget(wideArea);
    QGridLayout *feGrid = new QGridLayout(feBox);
    feGrid->setContentsMargins(0, 0, 0, 0);
    feGrid->setVerticalSpacing(2);
    feGrid->setHorizontalSpacing(6);
    feGrid->setColumnStretch(0, 0);
    feGrid->setColumnStretch(1, 1);
    feGrid->setColumnStretch(2, 0);
    feGrid->setRowMinimumHeight(0, 21);
    feGrid->setRowMinimumHeight(1, 21);

    // R26[7:6] RFMUX : tracking filter in circuit (00) or bypassed (01), write-only. SAGC
    // shares this row; DAGC sits in the Gain row.
    feGrid->addWidget(new QLabel(tr("RF filter bypass"), feBox), 0, 0);
    QWidget *rfRow = new QWidget(feBox);
    QHBoxLayout *rfRowLayout = new QHBoxLayout(rfRow);
    rfRowLayout->setContentsMargins(0, 0, 0, 0);
    rfRowLayout->setSpacing(2);
    m_cRfFilt = new QCheckBox(rfRow);
    m_cRfFilt->setChecked(m_settings.m_rfFiltBypass);
    m_cRfFilt->setToolTip(tr("RF filter bypass (R26[7:6]). Automatically follows the tuner's original band table when tuning: tracking filter in circuit below 310 MHz, bypassed at 310 MHz and above. Checked = bypass, unchecked = filter in path; toggling overrides the current setting. Write-only; the box shows the setting."));
    rfRowLayout->addWidget(m_cRfFilt);
    // SAGC switch: when on, its 14-bit output is routed to the VGA input; when off, the VGA
    // slider determines the VGA input. Output readout is always shown.
    rfRowLayout->addStretch(1);
    m_cSwAgc = new QCheckBox(rfRow);
    m_cSwAgc->setChecked(m_settings.m_swAgc);
    m_cSwAgc->setToolTip(tr("SAGC switch. ON routes the SAGC 14-bit output to the VGA input; OFF lets the VGA slider drive the VGA input."));
    rfRowLayout->addWidget(m_cSwAgc);
    rfRowLayout->addWidget(new QLabel(tr("SAGC"), rfRow));
    m_rbSwAgc = new QLabel(QStringLiteral("--"), rfRow);
    m_rbSwAgc->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbSwAgc->setFixedWidth(104);
    m_rbSwAgc->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbSwAgc->setToolTip(tr("SAGC output word; the VGA row shows the actual value driven into the RTL2832U IF_AGC_MAN input / VGA pin."));
    rfRowLayout->addWidget(m_rbSwAgc);
    rfRowLayout->addStretch(1);
    // The combined LNA+MIX hardware AGC checkbox is removed: the separate LNA and MIX AGC
    // checkboxes already control both loops.
    if (ui->gridLayout_gain) ui->gridLayout_gain->removeWidget(ui->agc);
    ui->agc->hide();
    feGrid->addWidget(rfRow, 0, 1, 1, 2);
    // DAGC takes the original position of the hardware AGC checkbox in the Gain row.
    // Effective RTL2832U digital AGC: page 0 0x19 bit 5 via rtlsdr_set_agc_mode().
    // Its +18 dB weak-signal boost is DAGC action, not a fixed gain stage.
    m_cAgcExt = new QCheckBox(tr("DAGC"));
    m_cAgcExt->setChecked(m_settings.m_agc);
    m_cAgcExt->setToolTip(tr("RTL2832U page 0 0x19 bit 5: Digital AGC (DAGC), after the ADC. It does not drive or alter the VGA input. On: digital loop boosts weak signals up to +18 dB and rescales samples. Off: raw sample level. The page 1 0x11 en_dagc bit had no observable effect and remains API-only."));
    if (ui->gridLayout_gain) ui->gridLayout_gain->addWidget(m_cAgcExt, 0, 3);
    connect(m_cRfFilt, &QCheckBox::stateChanged, this, [this](int state) {
        m_settings.m_rfFiltBypass = (state == Qt::Checked);
        m_settingsKeys.append("rfFiltBypass"); sendSettings();
    });
    connect(m_cAgcExt, &QCheckBox::stateChanged, this, [this](int state) {
        const bool on = (state == Qt::Checked);
        m_settings.m_agc = on;
        // DAGC is a digital loop after the ADC; it does not drive or alter the VGA input.
        // Software AGC and DAGC are mutually exclusive, so selecting DAGC switches Software
        // AGC off and freezes its last 14-bit VGA output as the manual VGA word. The VGA
        // slider itself is never rewritten and stays enabled in DAGC mode.
        if (on) {
            const bool swWasOn = m_settings.m_swAgc;
            m_settings.m_swAgc = false;
            m_settings.m_agcMode = RTLSDRSettings::AGC_MODE_OFF;
            if (swWasOn) {
                const int word = m_sVgaCode ? qBound(kR82xxIfAgcRawMin, m_sVgaCode->value(), kR82xxIfAgcRawMax)
                                            : pinWordFromSettings(m_settings.m_rtlAgc);
                m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, word);
                m_settingsKeys.append("rtlAgc");
            }
            if (m_cSwAgc) { const QSignalBlocker b(m_cSwAgc); m_cSwAgc->setChecked(false); }
            m_settingsKeys.append("swAgc");
            m_settingsKeys.append("agcMode");
        }
        m_regEditHold.restart();
        m_settingsKeys.append("agc");
        sendSettings();
    });
    ui->agc->setToolTip(tr("Hardware AGC: switches LNA AGC (R05[4]=0) and MIX AGC (R07[4]=1) on/off together."));

    connect(m_cSwAgc, &QCheckBox::stateChanged, this, [this](int state) {
        const bool on = (state == Qt::Checked);
        // Selecting SAGC first turns DAGC off so the +18 dB digital DAGC stage is not active
        // when Software AGC drives the VGA input.
        if (on) {
            m_settings.m_agc = false;
            if (m_cAgcExt) { const QSignalBlocker b(m_cAgcExt); m_cAgcExt->setChecked(false); }
            m_settingsKeys.append("agc");
        }
        m_settings.m_swAgc = on;
        m_settings.m_agcMode = on ? RTLSDRSettings::AGC_MODE_SOFTWARE_PIN : RTLSDRSettings::AGC_MODE_OFF;
        m_settings.m_vgaMode = true;
        if (!on) {
            const int word = m_sVgaCode ? qBound(kR82xxIfAgcRawMin, m_sVgaCode->value(), kR82xxIfAgcRawMax)
                                        : pinWordFromSettings(m_settings.m_rtlAgc);
            m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, word);
            m_settingsKeys.append("rtlAgc");
        }
        m_regEditHold.restart();
        m_settingsKeys.append("vgaMode");
        m_settingsKeys.append("swAgc");
        m_settingsKeys.append("agcMode");
        sendSettings();
    });

    // Adjustable Software AGC target level.
    feGrid->addWidget(new QLabel(tr("SW AGC target"), feBox), 1, 0);
    m_sSwAgcTarget = new QSlider(Qt::Horizontal, feBox);
    m_sSwAgcTarget->setRange(-600, 0); // tenths of dBFS (-60.0..0.0)
    m_sSwAgcTarget->setValue(qBound(-600, m_settings.m_swAgcTargetTenths, 0));
    m_sSwAgcTarget->setSingleStep(1);  // 0.1 dB
    m_sSwAgcTarget->setPageStep(10);   // 1 dB
    m_sSwAgcTarget->setToolTip(tr("SAGC RMS target in dBFS, adjustable in 0.1 dB steps (default -10.0 dBFS; measured DAGC setpoint is about -11.7 dBFS)."));
    feGrid->addWidget(m_sSwAgcTarget, 1, 1);
    // Editable tenths readout: the slider gives quick coarse moves; the spin box / Up-Down
    // keys let the target be set exactly to 0.1 dB (e.g. -11.7 dBFS to match DAGC).
    m_sSwAgcTargetBox = new QDoubleSpinBox(feBox);
    m_sSwAgcTargetBox->setDecimals(1);
    m_sSwAgcTargetBox->setRange(-60.0, 0.0);
    m_sSwAgcTargetBox->setSingleStep(0.1);
    m_sSwAgcTargetBox->setSuffix(QStringLiteral(" dBFS"));
    m_sSwAgcTargetBox->setValue(qBound(-600, m_settings.m_swAgcTargetTenths, 0) / 10.0);
    m_sSwAgcTargetBox->setFixedWidth(104);
    m_sSwAgcTargetBox->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_sSwAgcTargetBox->setToolTip(m_sSwAgcTarget->toolTip());
    feGrid->addWidget(m_sSwAgcTargetBox, 1, 2);
    auto applyTargetTenths = [this](int tenths) {
        tenths = qBound(-600, tenths, 0);
        if (m_settings.m_swAgcTargetTenths == tenths) return;
        m_settings.m_swAgcTargetTenths = tenths;
        m_settings.m_swAgcTargetDb = (tenths >= 0) ? 0 : (tenths - 5) / 10;
        if (m_sSwAgcTarget) { const QSignalBlocker b(m_sSwAgcTarget); m_sSwAgcTarget->setValue(tenths); }
        if (m_sSwAgcTargetBox) { const QSignalBlocker b(m_sSwAgcTargetBox); m_sSwAgcTargetBox->setValue(tenths / 10.0); }
        m_settingsKeys.append("swAgcTarget");
        sendSettings(200);
    };
    connect(m_sSwAgcTarget, &QSlider::valueChanged, this, [applyTargetTenths](int v) {
        applyTargetTenths(v);
    });
    connect(m_sSwAgcTargetBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [applyTargetTenths](double v) {
        applyTargetTenths((int) std::lround(v * 10.0));
    });

    // SAGC loop constants profile: the target slider above remains the per-signal level trim;
    // this selector changes the averaging, attack/release and deadband constants.
    feGrid->addWidget(new QLabel(tr("SAGC profile"), feBox), 2, 0);
    m_comboSwAgcProfile = new QComboBox(feBox);
    m_comboSwAgcProfile->addItem(tr("FM broadcast"));
    m_comboSwAgcProfile->addItem(tr("NFM"));
    m_comboSwAgcProfile->addItem(tr("AM broadcast"));
    m_comboSwAgcProfile->addItem(tr("Ham SSB"));
    m_comboSwAgcProfile->addItem(tr("DAGC match"));
    m_comboSwAgcProfile->addItem(tr("ADS-B clip guard"));
    m_comboSwAgcProfile->setCurrentIndex(qBound(0, m_settings.m_swAgcProfile, (int) RTLSDRSettings::SWAGC_PROFILE_COUNT - 1));
    m_comboSwAgcProfile->setToolTip(tr("SAGC loop constants: averaging time, attack/release time constants and deadband. FM broadcast: 60 ms average, 400 ms attack, 550 ms release; NFM: 80/350/650 ms; AM broadcast: 1 s average, 600 ms attack, 1100 ms release; Ham SSB: 100 ms average, 300 ms attack, 700 ms release; DAGC match: 50 ms average, 400 ms attack, 500 ms release. ADS-B clip guard ignores the RMS target: it holds maximum gain for weak aircraft pulses and backs off only when clipping or peaks near full scale are detected, then probes slowly upward after a clean period. Deadband is 0.05 dB (0.1 dB for AM), so tenths-of-a-dB target changes take effect; the measured DAGC setpoint is about -11.7 dBFS."));
    feGrid->addWidget(m_comboSwAgcProfile, 2, 1, 1, 2);
    connect(m_comboSwAgcProfile, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_settings.m_swAgcProfile = idx;
        m_settingsKeys.append("swAgcProfile");
        sendSettings();
    });

    wideAreaLayout->addWidget(feBox);

    // ---- Register panel: Standard shows the tuner controls that do something, All adds the
    // detector thresholds and the DE search, Min hides the panel entirely. ----
    QWidget *box = new QWidget(wideArea);
    QGridLayout *grid = new QGridLayout(box);
    grid->setContentsMargins(6, 0, 6, 0);
    grid->setVerticalSpacing(2);
    grid->setHorizontalSpacing(6);
    grid->setColumnStretch(0, 0);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 0);
    grid->setColumnStretch(3, 0);
    grid->setColumnStretch(4, 0);

    int row = 0;
    QVector<QWidget*> *bucket = nullptr;   // controls created next go into this visibility bucket

    auto name = [&](const QString &text) {
        QLabel *lbl = new QLabel(text, box);
        grid->addWidget(lbl, row, 0);
        if (bucket) bucket->append(lbl);
    };

    auto readback = [&](QLabel **rb) {
        *rb = new QLabel(QStringLiteral("--"), box);
        (*rb)->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
        (*rb)->setFixedWidth(104);           // constant, so the slider cannot change width as the text does
        (*rb)->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(*rb, row, 4);
        if (bucket) bucket->append(*rb);
    };

    auto slider = [&](QSlider **sl, int max, int value, int colSpan = 1) {
        *sl = new QSlider(Qt::Horizontal, box);
        (*sl)->setRange(0, max);
        (*sl)->setValue(value);
        // Let the sliders shrink with the dock width; a hard 100 px minimum pushed the
        // register grid wider than the device window and produced a horizontal scrollbar
        // that covered the bottom row above the level table.
        (*sl)->setMinimumWidth(40);
        (*sl)->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        (*sl)->setSingleStep(1);
        (*sl)->setPageStep(1);
        grid->addWidget(*sl, row, 1, 1, colSpan);
        if (bucket) bucket->append(*sl);
    };

    auto check = [&](QCheckBox **cb, const QString &label, bool on, const QString &tip) {
        *cb = new QCheckBox(box);
        (*cb)->setChecked(on);
        (*cb)->setToolTip(tip);
        grid->addWidget(*cb, row, 2, Qt::AlignLeft | Qt::AlignVCenter);
        if (bucket) bucket->append(*cb);
        QLabel *lbl = new QLabel(label, box);
        grid->addWidget(lbl, row, 3, Qt::AlignLeft | Qt::AlignVCenter);
        if (bucket) bucket->append(lbl);
    };

    // One row per gain stage: gain slider, its AGC/pin mode checkbox and value readback.
    // R05[3:0] LNA_GAIN, R05[4] LNA_GAIN_MODE (0 = AGC, 1 = manual)
    bucket = nullptr;
    name(tr("LNA"));
    slider(&m_sLnaGain, 15, m_settings.m_lnaGain);
    check(&m_cLnaMode, tr("AGC"), !m_settings.m_lnaGainMode, tr("Checked = LNA AGC on (R05[4] = 0)"));
    readback(&m_rbLnaGain);
    row++;
    connect(m_sLnaGain, &QSlider::valueChanged, this, [this](int v) {
        m_settings.m_lnaGain = v; m_regEditHold.restart(); m_settingsKeys.append("lnaGain"); sendSettings(200);
    });
    connect(m_cLnaMode, &QCheckBox::stateChanged, this, [this](int state) {
        m_settings.m_lnaGainMode = (state != Qt::Checked);   // bit 4 = 1 means manual
        { const QSignalBlocker b(ui->agc); ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode); }
        m_regEditHold.restart(); m_settingsKeys.append("lnaGainMode"); sendSettings();
    });

    // R07[3:0] MIX_GAIN, R07[4] MIXGAIN_MODE (1 = AGC)
    name(tr("MIX"));
    slider(&m_sMixGain, 15, m_settings.m_mixGain);
    check(&m_cMixMode, tr("AGC"), m_settings.m_mixGainMode, tr("Checked = mixer AGC on (R07[4] = 1)"));
    readback(&m_rbMixGain);
    row++;
    connect(m_sMixGain, &QSlider::valueChanged, this, [this](int v) {
        m_settings.m_mixGain = v; m_regEditHold.restart(); m_settingsKeys.append("mixGain"); sendSettings(200);
    });
    connect(m_cMixMode, &QCheckBox::stateChanged, this, [this](int state) {
        m_settings.m_mixGainMode = (state == Qt::Checked);
        { const QSignalBlocker b(ui->agc); ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode); }
        m_regEditHold.restart(); m_settingsKeys.append("mixGainMode"); sendSettings();
    });

    // R0C[3:0] VGA_CODE, R0C[4] VGA_MODE (1 = IF gain from the VAGC pin). With the pin on, the
    // effective VGA gain control is the 14-bit RTL2832U IF_AGC_MAN_VAL word (page 1 0x0C/0x0D).
    name(tr("VGA"));
    slider(&m_sVgaCode, 15, m_settings.m_vgaCode);
    m_sVgaCode->setRange(kR82xxIfAgcRawMin, kR82xxIfAgcRawMax);
    m_sVgaCode->setValue(pinWordFromSettings(m_settings.m_rtlAgc));
    readback(&m_rbVgaCode);
    row++;
    connect(m_sVgaCode, &QSlider::valueChanged, this, [this](int v) {
        m_settings.m_vgaMode = true;
        m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, v);
        m_regEditHold.restart();
        m_settingsKeys.append("vgaMode");
        m_settingsKeys.append("rtlAgc");
        sendSettings(200);
    });

    // Per-device VGA calibration: runs in the device thread at the current frequency and
    // saves/applies a corrected word->dB curve. SAGC/DAGC and the manual gain state are restored
    // when the sweep ends.
    bucket = nullptr;
    name(tr("Calibration"));
    m_calButton = new QPushButton(tr("Calibrate"), box);
    m_calButton->setToolTip(tr("Run a per-device calibration of the VGA pin-word curve and the LNA/MIX stage gain tables at the current tuned frequency. Tune to a strong steady signal first. SAGC/DAGC and the current gain state are paused and restored. Saves the tables in the SDRangel config directory and applies them immediately."));
    grid->addWidget(m_calButton, row, 1, 1, 2);
    m_rbCal = new QLabel(QStringLiteral("--"), box);
    m_rbCal->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbCal->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    grid->addWidget(m_rbCal, row, 3, 1, 2);
    row++;
    connect(m_calButton, &QPushButton::clicked, this, [this]() {
        if (!m_sampleSource) return;
        if (m_sampleSource->isCalRunning()) {
            m_sampleSource->requestCalStop();
        } else {
            m_sampleSource->requestCalStart();
        }
    });

    // Actual R820T IF filter bandwidth decoded from registers 0x0A/0x0B; the RF bandwidth
    // dial above only sends a request and the driver quantises it to these filter settings.
    bucket = nullptr;
    name(tr("IF filter BW"));
    m_rbIfBw = new QLabel(QStringLiteral("--"), box);
    m_rbIfBw->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbIfBw->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_rbIfBw->setToolTip(tr("Actual R820T IF low-pass + high-pass bandwidth decoded from registers 0x0A/0x0B. The RF bandwidth control is the requested value and the driver quantises it."));
    grid->addWidget(m_rbIfBw, row, 1, 1, 4);
    row++;

    // RTL2832U 32-tap IF FIR profiles (page 1 registers 0x1C..0x2F): default DAB/FM taps,
    // a wide flat set for 2.4 MS/s, or the edited custom profile. Readback is the sum of the
    // 16 half-taps read from the chip (2119 for default, 2048 for wide flat).
    bucket = nullptr;
    name(tr("IF FIR"));
    m_firCombo = new QComboBox(box);
    m_firCombo->addItem(tr("Default DAB/FM"));
    m_firCombo->addItem(tr("Wide flat 2.4 MS/s"));
    m_firCombo->addItem(tr("Custom"));
    m_firCombo->setCurrentIndex(qBound(0, m_settings.m_firProfile, 2));
    m_firCombo->setFixedHeight(21);
    m_firCombo->setToolTip(tr("RTL2832U 32-tap IF FIR at 28.8 MHz (page 1 0x1C..0x2F). Default is the stock DAB/FM taps; Wide flat is flatter to ~1.05 MHz for 2.4 MS/s and about -50 dB at 2.4 MHz. Custom uses the taps from the FIR editor."));
    grid->addWidget(m_firCombo, row, 1, 1, 2);
    m_firEditButton = new QPushButton(tr("Editor..."), box);
    m_firEditButton->setFixedHeight(21);
    m_firEditButton->setToolTip(tr("Open the IF FIR editor: edit the 16 half-taps, view the magnitude response, design a windowed-sinc low-pass, load/save taps, read the chip and write a custom filter."));
    grid->addWidget(m_firEditButton, row, 3);
    m_rbFir = new QLabel(QStringLiteral("--"), box);
    m_rbFir->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
    m_rbFir->setFixedWidth(84);
    m_rbFir->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbFir->setToolTip(tr("Sum of the 16 half-taps read back from the chip: default 2119, Wide flat 2048."));
    grid->addWidget(m_rbFir, row, 4);
    row++;
    connect(m_firCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        const int profile = qBound(0, idx, 2);
        bool changed = false;
        if (profile == 2) {
            int dummy[RtlSdrFir::kTapCount];
            if (!RtlSdrFir::parseTapsExact(m_settings.m_firTaps, dummy)) {
                int seed[RtlSdrFir::kTapCount];
                if (!m_sampleSource || !m_sampleSource->getFirTaps(seed)) {
                    for (int i = 0; i < RtlSdrFir::kTapCount; i++) seed[i] = RtlSdrFir::kDefaultTaps[i];
                }
                m_settings.m_firTaps = RtlSdrFir::formatTaps(seed);
                m_settingsKeys.append("firTaps");
                changed = true;
            }
        }
        if (m_settings.m_firProfile != profile) {
            m_settings.m_firProfile = profile;
            m_settingsKeys.append("firProfile");
            changed = true;
        }
        if (changed) sendSettings();
    });
    connect(m_firEditButton, &QPushButton::clicked, this, [this]() {
        if (!m_sampleSource) return;
        int taps[RtlSdrFir::kTapCount];
        if (!m_sampleSource->getFirTaps(taps)) {
            if (m_settings.m_firProfile == 2 && RtlSdrFir::parseTapsExact(m_settings.m_firTaps, taps)) {
                // keep parsed custom taps
            } else if (m_settings.m_firProfile == 1) {
                for (int i = 0; i < RtlSdrFir::kTapCount; i++) taps[i] = RtlSdrFir::kWideTaps[i];
            } else if (m_settings.m_firProfile == 0) {
                for (int i = 0; i < RtlSdrFir::kTapCount; i++) taps[i] = RtlSdrFir::kDefaultTaps[i];
            } else {
                for (int i = 0; i < RtlSdrFir::kTapCount; i++) taps[i] = RtlSdrFir::kDefaultTaps[i];
            }
        }
        FirEditorDialog dialog(
            m_sampleSource, taps, m_rawAccess,
            [this](const int *newTaps) {
                m_settings.m_firProfile = 2;
                m_settings.m_firTaps = RtlSdrFir::formatTaps(newTaps);
                m_settingsKeys.append("firProfile");
                m_settingsKeys.append("firTaps");
                if (m_firCombo) {
                    const QSignalBlocker b(m_firCombo);
                    m_firCombo->setCurrentIndex(2);
                }
                sendSettings();
            },
            this);
        dialog.exec();
    });

    // Detector thresholds: hi and lo on one row per stage, each with its own slider and readback.
    // R0D LNA threshold nibbles, R0E mixer threshold nibbles.
    bucket = nullptr;

    auto thresholdRow = [&](const QString &label, QSlider **hiSlider, int hiVal, QLabel **hiRb,
                            QSlider **loSlider, int loVal, QLabel **loRb) {
        QLabel *lbl = new QLabel(label, box);
        grid->addWidget(lbl, row, 0);

        QWidget *rowWidget = new QWidget(box);
        QHBoxLayout *hl = new QHBoxLayout(rowWidget);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(4);
        auto cap = [&](const QString &t) {
            QLabel *l = new QLabel(t, rowWidget);
            l->setStyleSheet(QStringLiteral("QLabel { color: rgb(170, 170, 170); }"));
            return l;
        };
        auto makeSlider = [&](QSlider **sl, int val) {
            *sl = new QSlider(Qt::Horizontal, rowWidget);
            (*sl)->setRange(0, 15);
            (*sl)->setValue(val);
            (*sl)->setMinimumWidth(40);
            (*sl)->setSingleStep(1);
            (*sl)->setPageStep(1);
            return *sl;
        };
        auto makeRb = [&](QLabel **rb, int val) {
            *rb = new QLabel(QString::number(val), rowWidget);
            (*rb)->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
            (*rb)->setFixedWidth(18);
            (*rb)->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            return *rb;
        };

        hl->addWidget(cap(tr("lo")));
        hl->addWidget(makeSlider(loSlider, loVal), 1);
        hl->addWidget(makeRb(loRb, loVal));
        hl->addSpacing(4);
        hl->addWidget(cap(tr("hi")));
        hl->addWidget(makeSlider(hiSlider, hiVal), 1);
        hl->addWidget(makeRb(hiRb, hiVal));

        grid->addWidget(rowWidget, row, 1, 1, 4);
        row++;
    };

    thresholdRow(tr("LNA Vth"), &m_sLnaVthHigh, m_settings.m_lnaVthHigh, &m_rbLnaVth,
                 &m_sLnaVthLow, m_settings.m_lnaVthLow, &m_rbLnaVthLow);
    connect(m_sLnaVthHigh, &QSlider::valueChanged, this, [this](int v) {
        int hi = v;
        int lo = m_settings.m_lnaVthLow;
        if (hi <= lo) {
            if (hi > 0) lo = hi - 1;
            else { hi = 1; lo = 0; }
        }
        m_settings.m_lnaVthHigh = hi;
        m_settings.m_lnaVthLow = lo;
        { const QSignalBlocker b(m_sLnaVthHigh); m_sLnaVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sLnaVthLow); m_sLnaVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("lnaVthHigh");
        m_settingsKeys.append("lnaVthLow");
        sendSettings(200);
    });
    connect(m_sLnaVthLow, &QSlider::valueChanged, this, [this](int v) {
        int lo = v;
        int hi = m_settings.m_lnaVthHigh;
        if (lo >= hi) {
            if (lo < 15) hi = lo + 1;
            else { hi = 15; lo = 14; }
        }
        m_settings.m_lnaVthHigh = hi;
        m_settings.m_lnaVthLow = lo;
        { const QSignalBlocker b(m_sLnaVthHigh); m_sLnaVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sLnaVthLow); m_sLnaVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("lnaVthHigh");
        m_settingsKeys.append("lnaVthLow");
        sendSettings(200);
    });

    thresholdRow(tr("MIX Vth"), &m_sMixVthHigh, m_settings.m_mixVthHigh, &m_rbMixVth,
                 &m_sMixVthLow, m_settings.m_mixVthLow, &m_rbMixVthLow);
    connect(m_sMixVthHigh, &QSlider::valueChanged, this, [this](int v) {
        int hi = v;
        int lo = m_settings.m_mixVthLow;
        if (hi <= lo) {
            if (hi > 0) lo = hi - 1;
            else { hi = 1; lo = 0; }
        }
        m_settings.m_mixVthHigh = hi;
        m_settings.m_mixVthLow = lo;
        { const QSignalBlocker b(m_sMixVthHigh); m_sMixVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sMixVthLow); m_sMixVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("mixVthHigh");
        m_settingsKeys.append("mixVthLow");
        sendSettings(200);
    });
    connect(m_sMixVthLow, &QSlider::valueChanged, this, [this](int v) {
        int lo = v;
        int hi = m_settings.m_mixVthHigh;
        if (lo >= hi) {
            if (lo < 15) hi = lo + 1;
            else { hi = 15; lo = 14; }
        }
        m_settings.m_mixVthHigh = hi;
        m_settings.m_mixVthLow = lo;
        { const QSignalBlocker b(m_sMixVthHigh); m_sMixVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sMixVthLow); m_sMixVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("mixVthHigh");
        m_settingsKeys.append("mixVthLow");
        sendSettings(200);
    });

    // How the three gain stages are currently controlled. The old summed "total gain"
    // readout was misleading because the stage dB tables are relative/anchored differently
    // and VGA can be owned by SAGC; show the actual control relationship instead.
    bucket = nullptr;
    name(tr("Total gain"));
    {
        QWidget *totalRow = new QWidget(box);
        QHBoxLayout *totalLayout = new QHBoxLayout(totalRow);
        totalLayout->setContentsMargins(0, 0, 0, 0);
        totalLayout->setSpacing(4);
        m_rbTotal = new QLabel(QStringLiteral("--"), totalRow);
        m_rbTotal->setFont(QFont(QStringLiteral("Liberation Mono"), 9, QFont::Bold));
        m_rbTotal->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        totalLayout->addWidget(m_rbTotal, 1);
        // Shown only when a hardware LNA or MIX AGC is on: runs the VAGC-difference probe to
        // measure the AGC stage gain(s) and make Total gain accurate.
        m_agcTestButton = new QPushButton(tr("T"), totalRow);
        m_agcTestButton->setFixedSize(22, 20);
        m_agcTestButton->setToolTip(tr("Test for AGC gain: temporarily switches the LNA/MIX AGC(s) off and back on while SAGC holds the level, measures the VAGC word difference, and calculates the AGC gain for an accurate Total gain."));
        m_agcTestButton->setVisible(false);
        totalLayout->addWidget(m_agcTestButton);
        connect(m_agcTestButton, &QPushButton::clicked, this, [this]() {
            if (m_sampleSource) m_sampleSource->requestAgcGainProbe();
        });
        grid->addWidget(totalRow, row, 1, 1, 4);
    }
    row++;
    bucket = nullptr;

    for (int r = 0; r < row; r++) {
        grid->setRowMinimumHeight(r, 21);
    }

    // Short tooltips: what each register field is.
    if (m_sLnaGain) {
        m_sLnaGain->setToolTip(tr("LNA gain index (register 05 bits 3:0). With LNA AGC on the loop controls the gain."));
    }
    if (m_cLnaMode) {
        m_cLnaMode->setToolTip(tr("LNA AGC (register 05 bit 4)."));
    }
    if (m_sMixGain) {
        m_sMixGain->setToolTip(tr("Mixer gain index (register 07 bits 3:0). Index 14 is the maximum; 15 is 0.8 dB lower on the R820T."));
    }
    if (m_cMixMode) {
        m_cMixMode->setToolTip(tr("Mixer AGC (register 07 bit 4)."));
    }
    if (m_sVgaCode) {
        m_sVgaCode->setToolTip(tr("14-bit signed IF_AGC_MAN word (-8192..8191) on RTL2832U page 1 0x0C/0x0D. Moving this slider selects VAGC pin mode (R0C[4]=1); the dB figure comes from the bench-calibrated R820T VGA spline."));
    }
    if (m_sLnaVthHigh) {
        m_sLnaVthHigh->setToolTip(tr("LNA AGC detector threshold, high nibble (register 0D)."));
    }
    if (m_sLnaVthLow) {
        m_sLnaVthLow->setToolTip(tr("LNA AGC detector threshold, low nibble (register 0D)."));
    }
    if (m_sMixVthHigh) {
        m_sMixVthHigh->setToolTip(tr("Mixer AGC detector threshold, high nibble (register 0E)."));
    }
    if (m_sMixVthLow) {
        m_sMixVthLow->setToolTip(tr("Mixer AGC detector threshold, low nibble (register 0E)."));
    }
    if (m_rbTotal) {
        m_rbTotal->setText(QStringLiteral("--"));
        m_rbTotal->setToolTip(tr("Sum of the live LNA + MIX + active VGA stage gains in dB from the calibrated tables. In VGA code mode it uses the VGA code table; in VGA pin mode it uses the calibrated pin-word curve (the SAGC-driven word when SAGC is on). '~' marks a stage whose hardware AGC is on and whose internal gain is not readable from its register."));
    }

    // The RTL2832U's own AAGC loop registers and state are API-only diagnostics: those loops
    // are disabled and bypassed in SDR mode, so there is nothing about them a GUI control could
    // honestly show. The tuner register panel sits in a scroll area so it keeps its natural row
    // height and font size whatever the device window height is.
    QScrollArea *scroll = new QScrollArea(wideArea);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    // Never show a horizontal scrollbar: it sits between the Gain mode row and the level
    // table and covers the bottom line. The grid is laid out to fit the dock width instead.
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumHeight(140);
    scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    box->setMinimumWidth(0);
    box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    QWidget *panel = new QWidget(scroll);
    QVBoxLayout *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(6);
    panelLayout->addWidget(box);
    panelLayout->addStretch(1);
    scroll->setWidget(panel);
    m_regScroll = scroll;
    m_regPanel = panel;
    wideAreaLayout->addWidget(scroll);

    // Level readout: same font as the rest of the panel, on the line just above the stock
    // bottom icon row (second to last line), with the full window width. It used to share the
    // top row with a checkbox in a monospace font and was often too wide for its space.
    QWidget *wideBottom = new QWidget(wideArea);
    QVBoxLayout *wideBottomLayout = new QVBoxLayout(wideBottom);
    wideBottomLayout->setContentsMargins(4, 0, 4, 0);
    wideBottomLayout->setSpacing(2);
    m_rawNotice = new QLabel(
        tr("librtlsdr has no raw register access: added controls disabled; stock Gain and AGC use the standard API."),
        wideBottom);
    m_rawNotice->setWordWrap(true);
    m_rawNotice->setStyleSheet(QStringLiteral("QLabel { color: rgb(255,180,60); }"));
    m_rawNotice->setVisible(false);
    wideBottomLayout->addWidget(m_rawNotice);
    // Compact level table with a header row: one row for live values, one for the 10 s worst
    // values. Units live in the column headers; only the offending value turns red.
    m_levelTable = new QTableWidget(2, 4, wideBottom);
    m_levelTable->setHorizontalHeaderLabels(QStringList{
        tr("Window"), tr("Pk dBFS"), tr("RMS dBFS"), tr("Clip %")});
    m_levelTable->verticalHeader()->setVisible(false);
    m_levelTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_levelTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_levelTable->setFocusPolicy(Qt::NoFocus);
    m_levelTable->setShowGrid(false);
    m_levelTable->setAlternatingRowColors(false);
    m_levelTable->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_levelTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_levelTable->setFrameShape(QFrame::NoFrame);
    m_levelTable->setToolTip(tr("Level of the device samples in dBFS (0 dBFS = full scale). "
                                "max 10 s latches the worst peak sample, highest block RMS and highest block clip percentage "
                                "over the current 10 s window, so a brief pulse clip is not missed between live updates."));
    m_levelTable->horizontalHeader()->setHighlightSections(false);
    m_levelTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_levelTable->setColumnWidth(0, 72);
    m_levelTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_levelTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_levelTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_levelTable->horizontalHeader()->setFixedHeight(21);
    m_levelTable->verticalHeader()->setDefaultSectionSize(19);
    m_levelTable->setFixedHeight(21 + 2 * 19 + 4);
    m_levelTable->setMinimumWidth(0);
    m_levelTable->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_levelTable->setStyleSheet(
        "QTableWidget { background-color: rgb(52, 52, 52); color: rgb(225, 225, 225);"
        " border: 1px solid rgb(82, 82, 82); gridline-color: rgb(68, 68, 68); }"
        "QTableWidget::item { padding: 1px 8px; border: none; }"
        "QHeaderView::section { background-color: rgb(58, 58, 58); color: rgb(185, 185, 185);"
        " border: none; border-bottom: 1px solid rgb(92, 92, 92); padding: 1px 8px; font-weight: normal; }");

    const QColor normalColor(225, 225, 225);
    const QColor mutedColor(170, 170, 170);
    auto makeItem = [&](int row, int col, const QString &text, Qt::Alignment align, const QColor &color) {
        QTableWidgetItem *it = new QTableWidgetItem(text);
        it->setFlags(Qt::ItemIsEnabled);
        it->setTextAlignment((int) align);
        it->setForeground(QBrush(color));
        m_levelTable->setItem(row, col, it);
    };
    makeItem(0, 0, tr("live"), Qt::AlignLeft | Qt::AlignVCenter, mutedColor);
    makeItem(0, 1, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(0, 2, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(0, 3, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(1, 0, tr("max 10 s"), Qt::AlignLeft | Qt::AlignVCenter, mutedColor);
    makeItem(1, 1, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(1, 2, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);
    makeItem(1, 3, QStringLiteral("--"), Qt::AlignRight | Qt::AlignVCenter, normalColor);

    if (QTableWidgetItem *h0 = m_levelTable->horizontalHeaderItem(0)) {
        h0->setTextAlignment((int) (Qt::AlignLeft | Qt::AlignVCenter));
    }
    for (int c = 1; c < 4; c++) {
        if (QTableWidgetItem *h = m_levelTable->horizontalHeaderItem(c)) {
            h->setTextAlignment((int) (Qt::AlignRight | Qt::AlignVCenter));
        }
    }

    wideBottomLayout->addWidget(m_levelTable);
    wideAreaLayout->addWidget(wideBottom);
    root->addWidget(wideArea);
    m_wideWidgets << wideArea;

    // Stock librtlsdr lacks the raw R82xx/RTL2832U exports. The standard tuning path, the Gain
    // slider and the combined hardware AGC path still work through the driver API (see
    // rtlsdrthread.cpp), but the added register controls would only be silent no-ops, so
    // disable them clearly.
    m_rawAccess = m_sampleSource && m_sampleSource->hasRawRegisterAccess();
    if (!m_rawAccess) {
        if (box) box->setEnabled(false);
        if (m_cRfFilt) m_cRfFilt->setEnabled(false);
        if (m_cSwAgc) m_cSwAgc->setEnabled(false);
        if (m_comboSwAgcProfile) m_comboSwAgcProfile->setEnabled(false);
        if (m_calButton) m_calButton->setEnabled(false);
        if (m_rawNotice) m_rawNotice->setVisible(true);
    }
}

// Normal shows the stock SDRangel RTL-SDR panel unchanged (original Gain slider row and AGC
// checkbox, original window footprint). Wide keeps every stock control exactly as it is and
// only adds the plugin's extra panels below them. Persisted as showControls (0/1).
// Always size the window height to the controls that are visible at the current width.
// Width is never touched here: the user's chosen width persists, so the W button keeps the
// same x position, and because the added rows are below the replay row, same y as well.
void RTLSDRGui::fitWindowHeight()
{
    QWidget *host = getContents();
    if (!host) {
        return;
    }
    QLayout *lay = host->layout();
    if (!lay) {
        return;
    }

    if (m_settings.m_showControls == RTLSDRSettings::SHOW_WIDE && m_regScroll && m_regPanel)
    {
        m_regScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_regScroll->setMinimumHeight(0);
        m_regScroll->setMaximumHeight(QWIDGETSIZE_MAX);
        if (QLayout *pl = m_regPanel->layout()) {
            pl->activate();
        }
        const int ph = m_regPanel->sizeHint().height();
        if (ph > 0) {
            m_regScroll->setFixedHeight(ph);
        }
    }

    lay->activate();
    const int h = qMax(lay->sizeHint().height(), lay->minimumSize().height());
    host->setMinimumHeight(h);
    host->setMaximumHeight(h);
    // Height is set only when the view changes (never on width drags, never user-dragged).
    // Just the contents height plus the device window's own top/bottom bars (the bottom bar
    // is the two-icon row). No extra margin: it only padded that last row above and below.
    const int targetH = h + getAdditionalHeight();
    setFixedHeight(targetH);
}

void RTLSDRGui::applyShowControls()
{
    const int level = qBound((int) RTLSDRSettings::SHOW_NORMAL, m_settings.m_showControls, (int) RTLSDRSettings::SHOW_WIDE);
    const bool showWide = level == (int) RTLSDRSettings::SHOW_WIDE;

    for (int i = 0; i < m_wideWidgets.size(); i++) {
        if (m_wideWidgets[i]) m_wideWidgets[i]->setVisible(showWide);
    }

    if (level == m_appliedShowLevel) {
        return;
    }
    m_appliedShowLevel = level;
    fitWindowHeight();
}


// SAGC: the device thread measures sample RMS and clipping and drives the RTL2832U
// IF_AGC_MAN 14-bit value (page 1 0x0C/0x0D) into the R820T VAGC pin. Its output state is
// computed continuously; when the SAGC switch is on that output is routed to the VGA pin,
// and when off the last word is frozen as the manual VGA setting. This slot only displays
// the loop's command word and, while SAGC is on, the verified value driven into the pin; it
// does not run the control loop.
void RTLSDRGui::updateSwAgcReadback()
{
    if (!m_rbSwAgc) return;
    // SAGC output is always shown, engaged or not, so it can be compared with the actual
    // VGA-pin input value.
    {
        const int output = m_sampleSource->getSwAgcOutput();
        m_rbSwAgc->setText(output >= kR82xxIfAgcRawMin
            ? tr("%1 %2dB").arg(output).arg(r82xxIfAgcRawToGainDb(output), 0, 'f', 1)
            : tr("--"));
        m_rbSwAgc->setToolTip(tr("SAGC output word; the VGA row shows the actual value driven into the RTL2832U IF_AGC_MAN input / VGA pin."));
    }
    const bool pinAgc = m_settings.m_swAgc;
    if (pinAgc) {
        const int driven = m_sampleSource->getSwAgcDriven();
        if (driven >= kR82xxIfAgcRawMin) {
            const float gainDb = r82xxIfAgcRawToGainDb(driven);
            if (m_rbVgaCode) m_rbVgaCode->setText(tr("%1 %2dB %3%").arg(driven).arg(gainDb, 0, 'f', 1).arg(s_vgaPercent(driven)));
            if (m_sVgaCode) {
                const QSignalBlocker b(m_sVgaCode);
                m_sVgaCode->setRange(kR82xxIfAgcRawMin, kR82xxIfAgcRawMax);
                m_sVgaCode->setValue(driven);
            }
        }
    }
    if (m_calButton && m_rbCal) {
        if (m_sampleSource->isCalRunning()) {
            m_calButton->setText(tr("Stop cal"));
            m_rbCal->setText(tr("%1/%2").arg(m_sampleSource->getCalProgress()).arg(m_sampleSource->getCalTotal()));
        } else {
            m_calButton->setText(tr("Calibrate"));
            const QString msg = m_sampleSource->getCalMessage();
            if (m_sampleSource->calRan() && !msg.isEmpty()) {
                m_rbCal->setText(m_sampleSource->calOk() ? tr("saved") : tr("failed"));
            } else {
                m_rbCal->setText(rtlsdrCalibrationIsCustom() ? tr("custom") : tr("built-in"));
            }
            m_calButton->setEnabled(m_rawAccess && !m_sampleSource->isDeRunning());
        }
        const QString msg = m_sampleSource->getCalMessage();
        m_rbCal->setToolTip(msg.isEmpty()
            ? tr("Active VGA curve: %1\nCalibration file: %2").arg(rtlsdrCalibrationInfo(), rtlsdrCalibrationPath())
            : tr("%1\nCalibration file: %2").arg(msg, rtlsdrCalibrationPath()));
    }
    m_softAgcClock.invalidate();
    m_softAgcStepClock.invalidate();
    m_softAgcFilterInit = false;
}

void RTLSDRGui::updateRegisterReadback()
{
    const int r05 = m_sampleSource->getReg05();
    const int r07 = m_sampleSource->getReg07();
    const int r0c = m_sampleSource->getReg0c();
    const int r0d = m_sampleSource->getReg0d();
    const int r0e = m_sampleSource->getReg0e();

    // While the user is moving a control, and briefly after, the readback must not adopt chip
    // values into the controls: the chip can still hold an intermediate value from a message
    // sent a moment ago, and following it would drag sliders back or flip an AGC checkbox.
    // After the hold the chip is expected to match the controls; a mismatch then is a real
    // external change (API edit, preset, search) and is adopted as before.
    // While the auto-gain sweep is stepping through candidate gains, the chip registers hold
    // intermediate test values. Do not let those transient registers drive the controls.
    const bool deSweeping = m_deRequested || m_sampleSource->isDeRunning();
    const bool followChip = !deSweeping && (!m_regEditHold.isValid() || (m_regEditHold.elapsed() >= 600));

    // The controls follow the chip whenever it changes on its own - a search stepping through
    // candidates, an API write, a loaded preset - and stay put when it changed because you moved
    // them. Keying on "this register changed since the last refresh" is what makes that
    // distinction: a value still travelling back from your own change is not a change, so nothing
    // snaps back under your finger, and an outside change is adopted within one refresh.
    bool frontEndChanged = false;
    if (r05 >= 0)
    {
        const int idx = r05 & 0x0f;
        const bool agc = (r05 & 0x10) == 0;
        if (followChip && r05 != m_lastR05 && (idx != m_sLnaGain->value() || agc != m_cLnaMode->isChecked()))
        {
            const QSignalBlocker b1(m_sLnaGain); const QSignalBlocker b2(m_cLnaMode);
            m_sLnaGain->setValue(idx);
            m_cLnaMode->setChecked(agc);
            m_settings.m_lnaGain = idx;
            m_settings.m_lnaGainMode = !agc;
            frontEndChanged = true;
        }
        if (followChip) m_lastR05 = r05;
    }
    if (r07 >= 0)
    {
        const int idx = r07 & 0x0f;
        const bool agc = (r07 & 0x10) != 0;
        if (followChip && r07 != m_lastR07 && (idx != m_sMixGain->value() || agc != m_cMixMode->isChecked()))
        {
            const QSignalBlocker b1(m_sMixGain); const QSignalBlocker b2(m_cMixMode);
            m_sMixGain->setValue(idx);
            m_cMixMode->setChecked(agc);
            m_settings.m_mixGain = idx;
            m_settings.m_mixGainMode = agc;
            frontEndChanged = true;
        }
        if (followChip) m_lastR07 = r07;
    }
    if (r0c >= 0)
    {
        if (followChip && r0c != m_lastR0c)
        {
            const QSignalBlocker b1(m_sVgaCode);
            m_sVgaCode->setRange(kR82xxIfAgcRawMin, kR82xxIfAgcRawMax);
            m_settings.m_vgaMode = (r0c & 0x10) != 0;
        }
        if (followChip) m_lastR0c = r0c;
    }
    if (frontEndChanged) {
        displayGains();
    }
    if (m_cSwAgc) {
        const QSignalBlocker b(m_cSwAgc);
        m_cSwAgc->setChecked(m_settings.m_swAgc);
    }
    if (m_sLnaGain) m_sLnaGain->setEnabled(!m_settings.m_swAgc);
    if (m_sMixGain) m_sMixGain->setEnabled(!m_settings.m_swAgc);
    if (r0d >= 0)
    {
        if (followChip && r0d != m_lastR0d)
        {
            const QSignalBlocker b1(m_sLnaVthHigh); const QSignalBlocker b2(m_sLnaVthLow);
            m_sLnaVthHigh->setValue((r0d >> 4) & 0x0f);
            m_sLnaVthLow->setValue(r0d & 0x0f);
        }
        if (followChip) m_lastR0d = r0d;
    }
    // R26 is write-only; the checkbox itself shows what was last written.
    if (m_cRfFilt)
    {
        const QSignalBlocker b1(m_cRfFilt);
        m_cRfFilt->setChecked(m_settings.m_rfFiltBypass);
    }
    if (r0e >= 0)
    {
        if (followChip && r0e != m_lastR0e)
        {
            const QSignalBlocker b1(m_sMixVthHigh); const QSignalBlocker b2(m_sMixVthLow);
            m_sMixVthHigh->setValue((r0e >> 4) & 0x0f);
            m_sMixVthLow->setValue(r0e & 0x0f);
        }
        if (followChip) m_lastR0e = r0e;
    }

    // A search in progress reports every step on the total line (the button shows it can be
    // stopped by pressing again).
    const bool deRunning = m_sampleSource->isDeRunning();
    if (deRunning)
    {
        if (m_autoButton) { m_autoButton->setText(tr("...")); }
        if (m_rbTotal) {
            const int done = m_sampleSource->getDeProgress();
            const int total = m_sampleSource->getDeTotal();
            const int stage = m_sampleSource->getDeStage();
            const int best = m_sampleSource->getDeStageBest();
            const QString label = stage == 1 ? tr("MIX") : (stage == 2 ? tr("VGA") : tr("LNA"));
            m_rbTotal->setText(best >= 0
                ? tr("%1 %2/%3 best %4").arg(label).arg(done).arg(total).arg(best)
                : tr("%1 %2/%3").arg(label).arg(done).arg(total));
        }
    }

    // When it ends, adopt the value the thread published - not whatever the registers happen to
    // hold - and send it through the settings path so the device's own copy matches the chip.
    if (m_deRequested && !m_sampleSource->isDeRunning() && m_sampleSource->deRan())
    {
        const int resVga = m_sampleSource->deResultVga();
        const int resMix = m_sampleSource->deResultMix();
        const int resLna = m_sampleSource->deResultLna();

        if (resVga >= 0 && resMix >= 0 && resLna >= 0)
        {
            const QSignalBlocker b1(m_sLnaGain);  const QSignalBlocker b2(m_sMixGain);
            const QSignalBlocker b3(m_sVgaCode);  const QSignalBlocker b4(m_cLnaMode);
            const QSignalBlocker b5(m_cMixMode);

            m_settings.m_lnaGain = resLna;
            m_settings.m_lnaGainMode = true;
            m_settings.m_mixGain = resMix;
            m_settings.m_mixGainMode = false;

            m_sLnaGain->setValue(resLna);
            m_sMixGain->setValue(resMix);
            m_cLnaMode->setChecked(false);
            m_cMixMode->setChecked(false);

            m_settingsKeys.append("lnaGain");
            m_settingsKeys.append("lnaGainMode");
            m_settingsKeys.append("mixGain");
            m_settingsKeys.append("mixGainMode");

            m_settings.m_vgaCode = resVga;
            m_sVgaCode->setValue(resVga);
            m_settingsKeys.append("vgaCode");
            if (!m_settings.m_swAgc) {
                m_settings.m_vgaMode = false;
                m_settingsKeys.append("vgaMode");
            } else {
                // AGC mode stays selected; the swept (or fixed trim) VGA code remains behind
                // the pin for when the mode is changed back to manual.
            }

            m_regEditHold.restart();
            sendSettings();

            m_sampleSource->clearDeResult();
            m_deRequested = false;
            m_autoTimer.stop();

            if (m_autoButton) { m_autoButton->setText(tr("A")); }
        }
    }

    // Text beside each control: the index and its real gain, straight from the registers
    const bool lnaAgc = (r05 >= 0) && ((r05 & 0x10) == 0);
    const bool mixAgc = (r07 >= 0) && ((r07 & 0x10) != 0);
    const bool vgaPin = (r0c >= 0) && ((r0c & 0x10) != 0);
    const int probeState = m_sampleSource ? m_sampleSource->getAgcProbeState() : 0;
    const int probeLnaTenths = m_sampleSource ? m_sampleSource->getAgcProbeLnaDbTenths() : -99999;
    const int probeMixTenths = m_sampleSource ? m_sampleSource->getAgcProbeMixDbTenths() : -99999;
    const bool probeLnaValid = probeLnaTenths > -90000;
    const bool probeMixValid = probeMixTenths > -90000;

    if (r05 >= 0) {
        const int idx = r05 & 0x0f;
        const int pct = (idx * 100 + 7) / 15;
        if (lnaAgc) {
            if (probeLnaValid) {
                const float db = probeLnaTenths / 10.0f;
                int bestIdx = 0;
                float bestDist = 1e9f;
                for (int i = 0; i <= 15; i++) {
                    const float d = std::fabs(s_lnaGainDb(i) - db);
                    if (d < bestDist) { bestDist = d; bestIdx = i; }
                }
                const int agcPct = (bestIdx * 100 + 7) / 15;
                m_rbLnaGain->setText(tr("AGC %1dB %2%").arg(db, 0, 'f', 1).arg(agcPct));
            } else {
                m_rbLnaGain->setText(tr("%1 AGC").arg(idx));
            }
        } else {
            m_rbLnaGain->setText(tr("%1 %2dB %3%").arg(idx).arg(s_lnaGainDb(idx), 0, 'f', 1).arg(pct));
        }
    }
    if (r07 >= 0) {
        const int idx = r07 & 0x0f;
        const int pct = (idx * 100 + 7) / 14;
        if (mixAgc) {
            if (probeMixValid) {
                const float db = probeMixTenths / 10.0f;
                int bestIdx = 0;
                float bestDist = 1e9f;
                for (int i = 0; i <= 14; i++) {
                    const float d = std::fabs(s_mixGainDb(i) - db);
                    if (d < bestDist) { bestDist = d; bestIdx = i; }
                }
                const int agcPct = (bestIdx * 100 + 7) / 14;
                m_rbMixGain->setText(tr("AGC %1dB %2%").arg(db, 0, 'f', 1).arg(agcPct));
            } else {
                m_rbMixGain->setText(tr("%1 AGC").arg(idx));
            }
        } else {
            m_rbMixGain->setText(tr("%1 %2dB %3%").arg(idx).arg(s_mixGainDb(idx), 0, 'f', 1).arg(pct));
        }
    }
    if (m_agcTestButton) {
        const bool showTest = lnaAgc || mixAgc;
        const bool rmsMode = !m_settings.m_swAgc && !m_settings.m_agc;
        m_agcTestButton->setVisible(showTest);
        m_agcTestButton->setEnabled(showTest && m_rawAccess && probeState != 1
                                    && (m_settings.m_swAgc || rmsMode));
        m_agcTestButton->setText(probeState == 1 ? tr("...") : tr("T"));
        if (probeState == 1) {
            m_agcTestButton->setToolTip(tr("Testing AGC gain: switching the stage(s) off and on and waiting for the level to settle..."));
        } else if (!m_settings.m_swAgc && m_settings.m_agc) {
            m_agcTestButton->setToolTip(tr("Turn DAGC off to test AGC gain with SAGC off (the test holds a reference level with the calibrated VGA control)."));
        } else if (probeState == 3) {
            m_agcTestButton->setToolTip(tr("AGC gain test failed or timed out. Keep SAGC settled (or DAGC off if SAGC is off) and click T to retry."));
        } else if (probeState == 2 && probeLnaValid && probeMixValid) {
            m_agcTestButton->setToolTip(tr("Deduced AGC gain: LNA %1 dB, MIX %2 dB. Click T to test again.")
                .arg(probeLnaTenths / 10.0, 0, 'f', 1).arg(probeMixTenths / 10.0, 0, 'f', 1));
        } else if (m_settings.m_swAgc) {
            m_agcTestButton->setToolTip(tr("Test for AGC gain: temporarily switches the LNA/MIX AGC(s) off and back on while SAGC holds the level, measures the VAGC word difference, and calculates the AGC gain for an accurate Total gain."));
        } else {
            m_agcTestButton->setToolTip(tr("Test for AGC gain with SAGC off: temporarily switches the LNA/MIX AGC(s) off and back on while holding the output at a fixed reference level with the calibrated VGA control, then calculates the AGC gain from the VGA word difference."));
        }
    }
    float activeVgaDb = 0.0f;
    const int vgaCodeIdx = qBound(0, r0c >= 0 ? (r0c & 0x0f) : (m_settings.m_vgaCode & 0x0f), 15);
    if (!vgaPin) {
        activeVgaDb = s_vgaGainDb[vgaCodeIdx];
    }
    if (r0c >= 0) {
        int word = 0;
        const int hiIdx = rtlAgcFieldIndex("if_agc_man_hi");
        const int loIdx = rtlAgcFieldIndex("if_agc_man_lo");
        const int hi = hiIdx >= 0 ? m_sampleSource->getRtlAgcField(hiIdx) : -1;
        const int lo = loIdx >= 0 ? m_sampleSource->getRtlAgcField(loIdx) : -1;
        if (hi >= 0 && lo >= 0) {
            word = ((hi & 0x3f) << 8) | (lo & 0xff);
            if (word & 0x2000) word -= 0x4000;
        }
        if (m_settings.m_swAgc) {
            const int driven = m_sampleSource->getSwAgcDriven();
            if (driven >= kR82xxIfAgcRawMin) word = driven;
        }
        if (vgaPin) {
            activeVgaDb = r82xxIfAgcRawToGainDb(word);
        }
        if (followChip) {
            const QSignalBlocker b(m_sVgaCode);
            m_sVgaCode->setRange(kR82xxIfAgcRawMin, kR82xxIfAgcRawMax);
            m_sVgaCode->setValue(word);
        }
        m_rbVgaCode->setText(tr("%1 %2dB %3%").arg(word).arg(r82xxIfAgcRawToGainDb(word), 0, 'f', 1).arg(s_vgaPercent(word)));
        m_sVgaCode->setToolTip(tr("14-bit signed IF_AGC_MAN word (-8192..8191) on RTL2832U page 1 0x0C/0x0D. Moving this slider selects VAGC pin mode (R0C[4]=1); the dB figure comes from the bench-calibrated R820T VGA spline."));
        // DAGC does not own the VGA input: the slider stays enabled in DAGC mode too. Only
        // Software AGC, which drives the VGA pin, locks it out while active.
        m_sVgaCode->setEnabled(!m_settings.m_swAgc);
    }

    if (m_rbTotal && !deRunning) {
        const int lnaIdx = r05 >= 0 ? (r05 & 0x0f) : (m_settings.m_lnaGain & 0x0f);
        const int mixIdx = r07 >= 0 ? (r07 & 0x0f) : (m_settings.m_mixGain & 0x0f);
        float lnaDb = s_lnaGainDb(qBound(0, lnaIdx, 15));
        float mixDb = s_mixGainDb(qBound(0, mixIdx, 15));
        bool approximate = false;
        if (lnaAgc) {
            if (probeLnaValid) lnaDb = probeLnaTenths / 10.0f;
            else approximate = true;
        }
        if (mixAgc) {
            if (probeMixValid) mixDb = probeMixTenths / 10.0f;
            else approximate = true;
        }
        const float totalDb = lnaDb + mixDb + activeVgaDb;
        m_rbTotal->setText(tr("%1%2 dB").arg(approximate ? QStringLiteral("~") : QString())
                                       .arg(totalDb, 0, 'f', 1));
    }
    if (r0d >= 0) {
        m_rbLnaVth->setText(QString::number((r0d >> 4) & 0x0f));
        m_rbLnaVthLow->setText(QString::number(r0d & 0x0f));
    }
    if (r0e >= 0) {
        m_rbMixVth->setText(QString::number((r0e >> 4) & 0x0f));
        m_rbMixVthLow->setText(QString::number(r0e & 0x0f));
    }
    if (m_rbIfBw) {
        const int bw = m_sampleSource->getIfBandwidthHz();
        if (bw > 0) {
            m_rbIfBw->setText(bw >= 1000000 ? tr("%1 MHz").arg(bw / 1e6, 0, 'f', 2)
                                            : tr("%1 kHz").arg(bw / 1000));
        } else {
            m_rbIfBw->setText(QStringLiteral("--"));
        }
    }
    if (m_firCombo) {
        const QSignalBlocker b(m_firCombo);
        m_firCombo->setCurrentIndex(qBound(0, m_settings.m_firProfile, 2));
    }
    if (m_rbFir) {
        const int sum = m_sampleSource->getFirSumHalf();
        m_rbFir->setText(sum >= 0 ? tr("sum %1").arg(sum) : QStringLiteral("--"));
    }

    // SAGC switch and target follow the settings. The switch stays clickable while DAGC is
    // on so clicking SAGC can turn DAGC off first; the 14-bit VGA word is left untouched and
    // adjustable.
    if (m_cSwAgc) {
        const QSignalBlocker b(m_cSwAgc);
        m_cSwAgc->setChecked(m_settings.m_swAgc);
        m_cSwAgc->setEnabled(m_rawAccess);
    }
    if (m_sSwAgcTarget) {
        const int tenths = qBound(-600, m_settings.m_swAgcTargetTenths, 0);
        const QSignalBlocker b(m_sSwAgcTarget);
        m_sSwAgcTarget->setValue(tenths);
        if (m_sSwAgcTargetBox) {
            const QSignalBlocker bb(m_sSwAgcTargetBox);
            m_sSwAgcTargetBox->setValue(tenths / 10.0);
        }
    }
    if (m_comboSwAgcProfile) {
        const QSignalBlocker b(m_comboSwAgcProfile);
        m_comboSwAgcProfile->setCurrentIndex(qBound(0, m_settings.m_swAgcProfile, (int) RTLSDRSettings::SWAGC_PROFILE_COUNT - 1));
        m_comboSwAgcProfile->setEnabled(m_rawAccess);
    }
    if (m_autoButton) {
        m_autoButton->setEnabled(m_sampleSource->isDeRunning());
    }
    // The hidden combined hardware AGC checkbox state tracks both tuner AGC loops being on.
    if (ui->agc) {
        const QSignalBlocker b(ui->agc);
        ui->agc->setChecked(lnaAgc && mixAgc);
    }

    // Keep the stock Gain slider (Normal view) in step with the LNA/MIX fields (Wide view).
    if (followChip) {
        displayGains();
    }
}

// ---- auto gain -------------------------------------------------------------------------
// Raises one stage at a time until the ADC starts clipping, then leaves that stage one step
// below the first clipping index. It measures what the panel measures (the clip counter), so
// it needs no extra instrumentation, and it never touches a stage it is not testing.

void RTLSDRGui::autoGainStart()
{
    if (!m_rawAccess) {
        if (m_rbTotal) m_rbTotal->setText(tr("librtlsdr: no register access"));
        return;
    }
    // Call the device directly: this action is not a setting, and sending it through the
    // settings queue was where the request kept getting lost. A second press stops the run and
    // keeps the best candidate measured so far, instead of restarting it and losing progress.
    if (m_sampleSource->isDeRunning()) {
        m_sampleSource->requestDeStop();
        if (m_autoButton) { m_autoButton->setText(tr("A")); }
        if (m_rbTotal)   { m_rbTotal->setText(tr("stopping")); }
    } else {
        // Auto gain sets manual LNA/MIX/VGA codes. SAGC owns the VGA pin, so the thread pauses
        // the loop for the sweep (and restores it afterwards if it was on) and runs the same
        // full LNA/VGA/MIX sweep regardless of the loop state. The user's SAGC setting is
        // preserved.
        m_deRequested = true;
        m_autoClock.restart();
        m_sampleSource->requestDeStart();
        // answer the press immediately; the progress timer reports each candidate
        if (m_autoButton) { m_autoButton->setText(tr("...")); }
        if (m_rbTotal)   { m_rbTotal->setText(tr("LNA 0/%1").arg(m_sampleSource->getDeTotal())); }
        m_autoTimer.start();
    }
}
