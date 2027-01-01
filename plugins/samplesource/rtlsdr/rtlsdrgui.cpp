///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014-2015 John Greb <hexameron@spam.no>                         //
// Copyright (C) 2015-2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2021-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
// Copyright (C) 2021 Kacper MichajÃ…â€šow <kasper93@gmail.com>                      //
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
#include <QGridLayout>
#include <QHBoxLayout>
#include <QSlider>
#include <QDial>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QLabel>
#include <QScrollArea>
#include <QDoubleSpinBox>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QTabWidget>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QStackedWidget>
#include <QToolButton>
#include <QIcon>
#include <QElapsedTimer>
#include <QEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QFile>
#include <QMessageBox>
#include <QFileDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QDialog>
#include <QSpinBox>
#include <QPainter>
#include <QPainterPath>
#include <QFontMetrics>
#include <QTimer>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QTextStream>
#include <QWheelEvent>
#include <functional>

#include "rtlsdrgui.h"
#include "rtlsdrfir.h"

#include "device/deviceapi.h"
#include "device/deviceuiset.h"

#include "ui_rtlsdrgui.h"
#include "gui/messagedialog.h"
#include "gui/buttonswitch.h"
#include "gui/dialpopup.h"
#include "gui/levelmeter.h"
#include "util/db.h"
#include "gui/colormapper.h"
#include "gui/glspectrum.h"
#include "mainspectrum/mainspectrumgui.h"
#include "gui/basicdevicesettingsdialog.h"
#include "gui/dialogpositioner.h"
#include "dsp/dspcommands.h"
#include "rtlsdrfields.h"
#include "rtlsdrgainmap.h"
#include "rtlsdrvgain.h"
#include "rtlsdrgaincurve.h"
#include "rtlsdrthread.h"
#include "rtlsdrswagcprofileeditor.h"

static QString rtlSdrEffectiveProfileStore(const RTLSDRSettings &s)
{
    if (!s.m_swAgcProfiles.trimmed().isEmpty()) return s.m_swAgcProfiles;
    return RtlSdrSwAgcProfileStore::loadFile();
}

static bool rtlSdrProfileIsPeakSensor(const RTLSDRSettings &s)
{
    return RtlSdrSwAgcProfileStore::resolve(
            qBound(0, s.m_swAgcProfile, 255),
            rtlSdrEffectiveProfileStore(s), s.m_swAgcCustom).mode == RtlSdrSwAgcCustomProfile::SENSOR_PEAK;
}

static void rtlSdrFillProfileCombo(QComboBox *combo, const RTLSDRSettings &s)
{
    if (!combo) return;
    const auto entries = RtlSdrSwAgcProfileStore::entries(rtlSdrEffectiveProfileStore(s));
    bool same = combo->count() == entries.size();
    if (same) {
        for (int i = 0; i < entries.size(); ++i) {
            if (combo->itemData(i).toInt() != entries[i].id
                    || combo->itemText(i) != entries[i].name) {
                same = false;
                break;
            }
        }
    }
    if (!same) {
        const QSignalBlocker b(combo);
        combo->clear();
        for (const auto &e : entries) {
            combo->addItem(e.name, e.id);
        }
    }
    int selected = -1;
    for (int i = 0; i < combo->count(); ++i) {
        if (combo->itemData(i).toInt() == s.m_swAgcProfile) {
            selected = i;
            break;
        }
    }
    if (selected < 0 && combo->count() > 0) selected = 0;
    if (combo->currentIndex() != selected) {
        const QSignalBlocker b(combo);
        combo->setCurrentIndex(selected);
    }
}

// Reference gain of each index, in dB: nominal LNA/MIX tables and the VGA code table.
// Index 6 is a number of decibels, not a notch. Actual stage gain varies with unit and
// frequency; these values are for the reference readouts, not per-device calibration.
static inline float s_lnaGainDb(int i) { return rtlsdrLnaGainDb(i); }
static inline float s_mixGainDb(int i) { return rtlsdrMixGainDb(i); }
static const float s_vgaGainDb[16] = {
    -4.7f, -2.1f, 0.5f, 3.5f, 7.7f, 11.2f, 13.6f, 14.9f,
    16.3f, 19.5f, 23.1f, 26.5f, 30.0f, 33.7f, 37.2f, 40.8f
};

// Total stage gain in dB for one position of the percentage-tandem main Gain ladder.
static inline float s_ladderPosDb(int pos, int dist)
{
    const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos, dist);
    return s_lnaGainDb(step.lna) + s_mixGainDb(step.mix) + r82xxIfAgcRawToGainDb(step.vgaWord);
}

// Percentage of each stage's maximum gain in dB, so all three can be compared directly.
static inline int s_lnaPercent(int idx)
{
    idx = qBound(0, idx, kRtlSdrGainMaxLnaIndex);
    return (int) std::lround((double) rtlsdrLnaGainDb(idx) * 100.0 / (double) kRtlSdrLnaMaxDb);
}
static inline int s_mixPercent(int idx)
{
    // Hardware AGC can select mixer index 15 (0xF in R03[7:4]), the top register code.
    // The measured step table puts index 15 at 15.3 dB, 0.8 dB below index 14 (16.1 dB),
    // so the readback must not clamp 15 to 14 (which falsely showed 100% for both).
    idx = qBound(0, idx, 15);
    return (int) std::lround((double) rtlsdrMixGainDb(idx) * 100.0 / (double) kRtlSdrMixMaxDb);
}
static inline int s_vgaPercent(int word)
{
    const int w = r82xxClampIfAgcRaw(word);
    return (int) std::lround((double) r82xxIfAgcRawToGainDb(w) * 100.0 / (double) kRtlSdrVgaMaxDb);
}
static inline int s_lnaIndexFromPercent(int pct)
{
    const float target = (float) qBound(0, pct, 100) * 0.01f * kRtlSdrLnaMaxDb;
    int best = 0; float bestDist = 1e9f;
    for (int i = 0; i <= kRtlSdrGainMaxLnaIndex; i++) {
        const float d = std::fabs(rtlsdrLnaGainDb(i) - target);
        if (d < bestDist) { bestDist = d; best = i; }
    }
    return best;
}
static inline int s_mixIndexFromPercent(int pct)
{
    const float target = (float) qBound(0, pct, 100) * 0.01f * kRtlSdrMixMaxDb;
    int best = 0; float bestDist = 1e9f;
    for (int i = 0; i <= kRtlSdrGainMaxMixIndex; i++) {
        const float d = std::fabs(rtlsdrMixGainDb(i) - target);
        if (d < bestDist) { bestDist = d; best = i; }
    }
    return best;
}
static inline int s_vgaWordFromPercent(int pct)
{
    const float gain = (float) qBound(0, pct, 100) * 0.01f * kRtlSdrVgaMaxDb;
    return r82xxGainDbToIfAgcRaw(gain);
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

        QGroupBox *tapBox = new QGroupBox(tr("RTL2832U IF FIR â€” 16 half-taps (outer â†’ centre)"), this);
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
            sb->setToolTip(i < 8 ? tr("Outer half-tap") : tr("Inner half-tap"));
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
        designButton->setToolTip(tr("Design low-pass FIR"));
        QPushButton *normButton = new QPushButton(tr("Normalize DC=2048"), designBox);
        normButton->setToolTip(tr("Normalize DC gain"));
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
        root->addWidget(m_statusLabel);

        QHBoxLayout *bottom = new QHBoxLayout();
        m_chipLabel = new QLabel(tr("Chip readback: checking..."), this);
        m_chipLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        bottom->addWidget(m_chipLabel, 1);
        m_writeButton = new QPushButton(tr("Write to chip (Custom)"), this);
        m_writeButton->setEnabled(m_rawAccess);
        if (!m_rawAccess) {
            m_writeButton->setToolTip(tr("Raw register access unavailable"));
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

// Editor for the user-defined SAGC profile. It exposes every constant used by the two built-in
// control laws (RMS target loop and peak/clip guard loop), including the clip-guard constants
// that were previously hard-coded in rtlsdrclipguard.h. The profile is stored in a single
// semicolon-separated parameter string so it round-trips through presets and the WebAPI.
class SwAgcCustomEditorDialog : public QDialog
{
public:
    SwAgcCustomEditorDialog(const RtlSdrSwAgcCustomProfile &initial,
                            std::function<void(const RtlSdrSwAgcCustomProfile &)> applyFn,
                            QWidget *parent = nullptr)
        : QDialog(parent), m_apply(std::move(applyFn))
    {
        setWindowTitle(tr("RTL-SDR Custom Software AGC Profile"));
        setModal(true);
        resize(760, 640);

        QVBoxLayout *root = new QVBoxLayout(this);

        QGroupBox *lawBox = new QGroupBox(tr("Control law"), this);
        QGridLayout *lawGrid = new QGridLayout(lawBox);
        m_mode = new QComboBox(lawBox);
        m_mode->addItem(tr("RMS target loop"));
        m_mode->addItem(tr("Peak / clip guard loop"));
        lawGrid->addWidget(new QLabel(tr("Loop type"), lawBox), 0, 0);
        lawGrid->addWidget(m_mode, 0, 1, 1, 2);
        QLabel *lawNote = new QLabel(tr("Both laws run on the same ~20 ms control step and drive the R820T VAGC pin through the RTL2832U IF_AGC_MAN word. In RMS mode the target is the swAgcTarget control; in peak/clip guard mode swAgcTarget is ignored."), lawBox);
        lawNote->setWordWrap(true);
        lawGrid->addWidget(lawNote, 1, 0, 1, 3);
        root->addWidget(lawBox);

        QGroupBox *clipBox = new QGroupBox(tr("Clipping response (common)"), this);
        QGridLayout *clipGrid = new QGridLayout(clipBox);
        m_clipBackoff = makeDoubleSpin(clipBox, 0.0, 40.0, 2, 0.1, tr(" dB"),
            tr("Gain drop per clip event."));
        m_clipThreshold = makeDoubleSpin(clipBox, 0.0, 100.0, 3, 0.01, tr(" %"),
            tr("RMS loop clip threshold."));
        clipGrid->addWidget(new QLabel(tr("Clip backoff"), clipBox), 0, 0);
        clipGrid->addWidget(m_clipBackoff, 0, 1);
        clipGrid->addWidget(new QLabel(tr("RMS clip threshold"), clipBox), 1, 0);
        clipGrid->addWidget(m_clipThreshold, 1, 1);
        root->addWidget(clipBox);

        m_rmsBox = new QGroupBox(tr("RMS target loop"), this);
        QGridLayout *rmsGrid = new QGridLayout(m_rmsBox);
        m_rmsTau = makeDoubleSpin(m_rmsBox, 1.0, 5000.0, 1, 10.0, tr(" ms"),
            tr("RMS averaging time constant."));
        m_attack = makeDoubleSpin(m_rmsBox, 1.0, 5000.0, 1, 10.0, tr(" ms"),
            tr("Gain-drop time constant."));
        m_release = makeDoubleSpin(m_rmsBox, 1.0, 5000.0, 1, 10.0, tr(" ms"),
            tr("Gain-rise time constant."));
        m_deadband = makeDoubleSpin(m_rmsBox, 0.0, 20.0, 3, 0.01, tr(" dB"),
            tr("Error band ignored by the loop."));
        m_maxStep = makeDoubleSpin(m_rmsBox, 0.01, 20.0, 3, 0.05, tr(" dB"),
            tr("Max gain change per step"));
        rmsGrid->addWidget(new QLabel(tr("RMS averaging"), m_rmsBox), 0, 0);
        rmsGrid->addWidget(m_rmsTau, 0, 1);
        rmsGrid->addWidget(new QLabel(tr("Attack time"), m_rmsBox), 1, 0);
        rmsGrid->addWidget(m_attack, 1, 1);
        rmsGrid->addWidget(new QLabel(tr("Release time"), m_rmsBox), 2, 0);
        rmsGrid->addWidget(m_release, 2, 1);
        rmsGrid->addWidget(new QLabel(tr("Deadband"), m_rmsBox), 3, 0);
        rmsGrid->addWidget(m_deadband, 3, 1);
        rmsGrid->addWidget(new QLabel(tr("Max step"), m_rmsBox), 4, 0);
        rmsGrid->addWidget(m_maxStep, 4, 1);
        root->addWidget(m_rmsBox);

        m_guardBox = new QGroupBox(tr("Peak / clip guard loop"), this);
        QGridLayout *guardGrid = new QGridLayout(m_guardBox);
        m_peakGuard = makeDoubleSpin(m_guardBox, -60.0, 0.0, 2, 0.1, tr(" dBFS"),
            tr("Peak level that triggers backoff."));
        m_targetPeak = makeDoubleSpin(m_guardBox, -120.0, 0.0, 2, 0.1, tr(" dBFS"),
            tr("Peak headroom target."));
        m_peakDecay = makeDoubleSpin(m_guardBox, 0.0, 10.0, 4, 0.001, tr(" dB/step"),
            tr("Peak tracker release per 20 ms step (2.5 dB/s at 0.05)."));
        m_maxRise = makeDoubleSpin(m_guardBox, 0.0, 20.0, 4, 0.01, tr(" dB/step"),
            tr("Max upward gain step."));
        m_riseGain = makeDoubleSpin(m_guardBox, 0.0, 1.0, 3, 0.01, QString(),
            tr("Fraction of headroom added per step."));
        m_holdoff = new QSpinBox(m_guardBox);
        m_holdoff->setRange(0, 1000);
        m_holdoff->setSuffix(tr(" steps"));
        guardGrid->addWidget(new QLabel(tr("Guard peak"), m_guardBox), 0, 0);
        guardGrid->addWidget(m_peakGuard, 0, 1);
        guardGrid->addWidget(new QLabel(tr("Target peak"), m_guardBox), 1, 0);
        guardGrid->addWidget(m_targetPeak, 1, 1);
        guardGrid->addWidget(new QLabel(tr("Peak release"), m_guardBox), 2, 0);
        guardGrid->addWidget(m_peakDecay, 2, 1);
        guardGrid->addWidget(new QLabel(tr("Max rise"), m_guardBox), 3, 0);
        guardGrid->addWidget(m_maxRise, 3, 1);
        guardGrid->addWidget(new QLabel(tr("Rise gain"), m_guardBox), 4, 0);
        guardGrid->addWidget(m_riseGain, 4, 1);
        guardGrid->addWidget(new QLabel(tr("Holdoff"), m_guardBox), 5, 0);
        guardGrid->addWidget(m_holdoff, 5, 1);
        root->addWidget(m_guardBox);

        m_summary = new QLabel(QStringLiteral("--"), this);
        m_summary->setWordWrap(true);
        root->addWidget(m_summary);

        QGroupBox *fileBox = new QGroupBox(tr("Presets and files"), this);
        QHBoxLayout *fileLayout = new QHBoxLayout(fileBox);
        QPushButton *defaultButton = new QPushButton(tr("Defaults"), fileBox);
        QPushButton *fmButton = new QPushButton(tr("Copy FM"), fileBox);
        QPushButton *adsbButton = new QPushButton(tr("Copy ADS-B guard"), fileBox);
        QPushButton *loadButton = new QPushButton(tr("Load..."), fileBox);
        QPushButton *saveButton = new QPushButton(tr("Save..."), fileBox);
        fileLayout->addWidget(defaultButton);
        fileLayout->addWidget(fmButton);
        fileLayout->addWidget(adsbButton);
        fileLayout->addStretch(1);
        fileLayout->addWidget(loadButton);
        fileLayout->addWidget(saveButton);
        root->addWidget(fileBox);

        m_status = new QLabel(QStringLiteral(" "), this);
        m_status->setWordWrap(true);
        root->addWidget(m_status);

        QHBoxLayout *bottom = new QHBoxLayout();
        bottom->addStretch(1);
        QPushButton *applyButton = new QPushButton(tr("Apply (Custom)"), this);
        QPushButton *closeButton = new QPushButton(tr("Close"), this);
        bottom->addWidget(applyButton);
        bottom->addWidget(closeButton);
        root->addLayout(bottom);

        connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updateEnabled(); });
        QList<QDoubleSpinBox*> allSpins = {m_clipBackoff, m_clipThreshold, m_rmsTau, m_attack, m_release,
                m_deadband, m_maxStep, m_peakGuard, m_targetPeak, m_peakDecay, m_maxRise, m_riseGain};
        for (QDoubleSpinBox *sb : allSpins) {
            connect(sb, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { updateSummary(); });
        }
        connect(m_holdoff, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { updateSummary(); });

        connect(defaultButton, &QPushButton::clicked, this, [this]() {
            setProfile(RtlSdrSwAgcCustomProfile::defaults());
            setStatus(tr("Loaded the default custom profile."));
        });
        connect(fmButton, &QPushButton::clicked, this, [this]() {
            RtlSdrSwAgcCustomProfile p = RtlSdrSwAgcCustomProfile::defaults();
            p.mode = RtlSdrSwAgcCustomProfile::MODE_RMS;
            p.rmsTauMs = 60.0; p.attackTauMs = 400.0; p.releaseTauMs = 550.0;
            p.deadbandDb = 0.05; p.maxStepDb = 0.8; p.clipBackoffDb = 0.7; p.clipThresholdPct = 0.1;
            setProfile(p);
            setStatus(tr("Copied the FM broadcast RMS constants."));
        });
        connect(adsbButton, &QPushButton::clicked, this, [this]() {
            RtlSdrSwAgcCustomProfile p = RtlSdrSwAgcCustomProfile::defaults();
            p.mode = RtlSdrSwAgcCustomProfile::MODE_CLIP_GUARD;
            p.clipBackoffDb = 1.2;
            p.peakGuardDb = -2.0; p.targetPeakDb = -3.3; p.holdoffSteps = 158;
            p.peakDecayPerStepDb = 0.021; p.maxRiseStepDb = 0.006; p.riseGain = 0.5263157895;
            setProfile(p);
            setStatus(tr("Copied the ADS-B clip guard constants."));
        });
        connect(loadButton, &QPushButton::clicked, this, [this]() {
            const QString path = QFileDialog::getOpenFileName(
                this, tr("Load custom SAGC profile"), QString(),
                tr("SAGC profile files (*.txt *.csv);;All files (*)"));
            if (path.isEmpty()) return;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                setStatus(tr("Load failed: %1").arg(file.errorString()));
                return;
            }
            const QString text = QString::fromUtf8(file.readAll());
            setProfile(RtlSdrSwAgcCustomProfile::parse(text));
            setStatus(tr("Loaded custom SAGC profile from %1").arg(path));
        });
        connect(saveButton, &QPushButton::clicked, this, [this]() {
            const QString path = QFileDialog::getSaveFileName(
                this, tr("Save custom SAGC profile"), QString(),
                tr("SAGC profile files (*.txt *.csv);;All files (*)"));
            if (path.isEmpty()) return;
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                setStatus(tr("Save failed: %1").arg(file.errorString()));
                return;
            }
            QTextStream out(&file);
            out << "# RTL-SDR custom SAGC profile\n";
            out << "# mode: 0 RMS target loop, 1 peak/clip guard loop\n";
            out << readProfile().toString() << "\n";
            setStatus(tr("Saved custom SAGC profile to %1").arg(path));
        });
        connect(applyButton, &QPushButton::clicked, this, [this]() {
            const RtlSdrSwAgcCustomProfile p = readProfile();
            if (m_apply) m_apply(p);
            setStatus(tr("Applied the custom profile and selected Custom in the SAGC profile list."));
        });
        connect(closeButton, &QPushButton::clicked, this, [this]() { accept(); });

        setProfile(initial);
    }

private:
    QDoubleSpinBox *makeDoubleSpin(QWidget *parent, double min, double max, int decimals,
                                   double step, const QString &suffix, const QString &tip)
    {
        QDoubleSpinBox *sb = new QDoubleSpinBox(parent);
        sb->setRange(min, max);
        sb->setDecimals(decimals);
        sb->setSingleStep(step);
        sb->setSuffix(suffix);
        sb->setToolTip(tip);
        sb->setMinimumWidth(130);
        return sb;
    }

    RtlSdrSwAgcCustomProfile readProfile() const
    {
        RtlSdrSwAgcCustomProfile p;
        p.mode = m_mode->currentIndex() == 1 ? RtlSdrSwAgcCustomProfile::MODE_CLIP_GUARD
                                             : RtlSdrSwAgcCustomProfile::MODE_RMS;
        p.rmsTauMs = m_rmsTau->value();
        p.attackTauMs = m_attack->value();
        p.releaseTauMs = m_release->value();
        p.deadbandDb = m_deadband->value();
        p.maxStepDb = m_maxStep->value();
        p.clipBackoffDb = m_clipBackoff->value();
        p.clipThresholdPct = m_clipThreshold->value();
        p.peakGuardDb = m_peakGuard->value();
        p.targetPeakDb = m_targetPeak->value();
        p.peakDecayPerStepDb = m_peakDecay->value();
        p.maxRiseStepDb = m_maxRise->value();
        p.riseGain = m_riseGain->value();
        p.holdoffSteps = m_holdoff->value();
        p.clamp();
        return p;
    }

    void setProfile(const RtlSdrSwAgcCustomProfile &p)
    {
        const RtlSdrSwAgcCustomProfile v = [&]() { RtlSdrSwAgcCustomProfile q = p; q.clamp(); return q; }();
        m_mode->setCurrentIndex(v.mode == RtlSdrSwAgcCustomProfile::MODE_CLIP_GUARD ? 1 : 0);
        m_rmsTau->setValue(v.rmsTauMs);
        m_attack->setValue(v.attackTauMs);
        m_release->setValue(v.releaseTauMs);
        m_deadband->setValue(v.deadbandDb);
        m_maxStep->setValue(v.maxStepDb);
        m_clipBackoff->setValue(v.clipBackoffDb);
        m_clipThreshold->setValue(v.clipThresholdPct);
        m_peakGuard->setValue(v.peakGuardDb);
        m_targetPeak->setValue(v.targetPeakDb);
        m_peakDecay->setValue(v.peakDecayPerStepDb);
        m_maxRise->setValue(v.maxRiseStepDb);
        m_riseGain->setValue(v.riseGain);
        m_holdoff->setValue(v.holdoffSteps);
        updateEnabled();
        updateSummary();
    }

    void updateEnabled()
    {
        const bool rms = m_mode->currentIndex() == 0;
        m_rmsBox->setEnabled(rms);
        m_clipThreshold->setEnabled(rms);
        m_guardBox->setEnabled(!rms);
    }

    void updateSummary()
    {
        const RtlSdrSwAgcCustomProfile p = readProfile();
        if (p.mode == RtlSdrSwAgcCustomProfile::MODE_RMS) {
            m_summary->setText(tr("RMS loop: average %1 ms, attack %2 ms, release %3 ms, deadband %4 dB, max step %5 dB, clip backoff %6 dB above %7% clip.")
                .arg(p.rmsTauMs, 0, 'f', 1).arg(p.attackTauMs, 0, 'f', 1)
                .arg(p.releaseTauMs, 0, 'f', 1).arg(p.deadbandDb, 0, 'f', 3)
                .arg(p.maxStepDb, 0, 'f', 3).arg(p.clipBackoffDb, 0, 'f', 2)
                .arg(p.clipThresholdPct, 0, 'f', 3));
        } else {
            m_summary->setText(tr("Peak / clip guard: guard %1 dBFS, target %2 dBFS, backoff %3 dB, holdoff %4 steps (%5 ms), max rise %6 dB/s, rise gain %7.")
                .arg(p.peakGuardDb, 0, 'f', 2).arg(p.targetPeakDb, 0, 'f', 2)
                .arg(p.clipBackoffDb, 0, 'f', 2).arg(p.holdoffSteps)
                .arg(p.holdoffSteps * 20).arg(p.maxRiseStepDb * 50.0, 0, 'f', 3)
                .arg(p.riseGain, 0, 'f', 3));
        }
    }

    void setStatus(const QString &text)
    {
        m_status->setText(text);
    }

    std::function<void(const RtlSdrSwAgcCustomProfile &)> m_apply;
    QComboBox *m_mode = nullptr;
    QDoubleSpinBox *m_clipBackoff = nullptr;
    QDoubleSpinBox *m_clipThreshold = nullptr;
    QDoubleSpinBox *m_rmsTau = nullptr;
    QDoubleSpinBox *m_attack = nullptr;
    QDoubleSpinBox *m_release = nullptr;
    QDoubleSpinBox *m_deadband = nullptr;
    QDoubleSpinBox *m_maxStep = nullptr;
    QDoubleSpinBox *m_peakGuard = nullptr;
    QDoubleSpinBox *m_targetPeak = nullptr;
    QDoubleSpinBox *m_peakDecay = nullptr;
    QDoubleSpinBox *m_maxRise = nullptr;
    QDoubleSpinBox *m_riseGain = nullptr;
    QSpinBox *m_holdoff = nullptr;
    QGroupBox *m_rmsBox = nullptr;
    QGroupBox *m_guardBox = nullptr;
    QLabel *m_summary = nullptr;
    QLabel *m_status = nullptr;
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
    // Place the tuning-error readback on the original frequency row's right edge as an
    // overlay: it does not participate in the layout, so the original controls keep their
    // exact geometry. Half-height font keeps it clear of the frequency widgets.
    {
        QFont errorFont = ui->freqError->font();
        const qreal dialPointSize = ui->centerFrequency->font().pointSizeF();
        errorFont.setPointSizeF(dialPointSize > 0.0 ? qMax(6.0, dialPointSize * 0.5) : 8.0);
        ui->freqError->setFont(errorFont);
        ui->freqError->setFixedWidth(qMax(40, ui->freqError->fontMetrics().horizontalAdvance(QStringLiteral("-00000.0 Hz")) + 4));
        ui->freqError->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        getContents()->installEventFilter(this);
        positionFreqError();
        QTimer::singleShot(0, this, [this]() { positionFreqError(); });
    }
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
    DialPopup::addPopupsToChildDials(this);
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
	m_levelTimer.start(50);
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
    // The linear-dB ladder needs the raw R82xx/RTL2832U register exports. With stock
    // librtlsdr use the stock driver gain list and the real stock gain value instead.
    m_agcGainLadder = m_rawAccess && ((tunerType == RTLSDR_TUNER_R820T) || (tunerType == RTLSDR_TUNER_R828D));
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
        refreshDeviceCapabilities();
        updateStatus();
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
        // R820T/R828D: the manual gain ladder moves LNA/MIX/VGA in parallel by percentage of
        // each control range. Read the stages the chip is actually using - including the
        // LNA/MIX indices an AGC or SAGC start left in place - and place the slider at their
        // common reference percentage. Reading VGA alone loses the front-end stages.
        int lna = m_settings.m_lnaGain & 0x0f;
        int mix = m_settings.m_mixGain & 0x0f;
        if (m_sampleSource) {
            const int r05 = m_sampleSource->getReg05();
            const int r07 = m_sampleSource->getReg07();
            if (r05 >= 0) lna = r05 & 0x0f;
            if (r07 >= 0) mix = r07 & 0x0f;
        }
        int vgaWord = pinWordFromSettings(m_settings.m_rtlAgc);
        if (m_settings.m_swAgc && m_sampleSource) {
            const int driven = m_sampleSource->getSwAgcDriven();
            if (driven >= kR82xxIfAgcRawMin) vgaWord = driven;
        }
        float lnaDb = s_lnaGainDb(qBound(0, lna, 15));
        float mixDb = s_mixGainDb(qBound(0, mix, 15));
        bool approx = false;
        if (m_sampleSource) {
            const int r05 = m_sampleSource->getReg05();
            const int r07 = m_sampleSource->getReg07();
            const bool lnaAgc = (r05 >= 0) && ((r05 & 0x10) == 0);
            const bool mixAgc = (r07 >= 0) && ((r07 & 0x10) != 0);
            // Prefer the live hardware AGC indices decoded from R3 (RF_INDICATOR) by
            // librtlsdr; fall back to the software AGC-gain probe when R3 is unavailable.
            const int r3Lna = m_sampleSource->getAgcR3LnaIndex();
            const int r3Mix = m_sampleSource->getAgcR3MixIndex();
            const int r3LnaTenths = m_sampleSource->getAgcR3LnaDbTenths();
            const int r3MixTenths = m_sampleSource->getAgcR3MixDbTenths();
            const int r3Raw = m_sampleSource->getReg03();
            const int pLna = m_sampleSource->getAgcProbeLnaDbTenths();
            const int pMix = m_sampleSource->getAgcProbeMixDbTenths();
            if (lnaAgc) {
                if (r3Raw >= 0 && r3Lna >= 0 && r3LnaTenths > -90000) {
                    lnaDb = r3LnaTenths / 10.0f;
                    lna = qBound(0, r3Lna, 15);
                }
                else if (pLna > -90000) lnaDb = pLna / 10.0f; else approx = true;
            }
            if (mixAgc) {
                if (r3Raw >= 0 && r3Mix >= 0 && r3MixTenths > -90000) {
                    mixDb = r3MixTenths / 10.0f;
                    mix = qBound(0, r3Mix, 15);
                }
                else if (pMix > -90000) mixDb = pMix / 10.0f; else approx = true;
            }
        }
        const float totalDb = lnaDb + mixDb + r82xxIfAgcRawToGainDb(vgaWord);
        // Slider position from the same dB total shown in gainText, so the slider, gain text and
        // the dialog's stage readback agree (also when hardware AGC owns LNA/MIX).
        const int pos = qBound(0, (int) std::lround(totalDb / kRtlSdrAgcLadderStepDb),
                               (int) kRtlSdrAgcLadderSize - 1);
        const QSignalBlocker b(ui->gain);
        ui->gainText->setText(tr("%1%2 dB").arg(approx ? QStringLiteral("~") : QString())
                                          .arg(totalDb, 0, 'f', 2));
        ui->gain->setMaximum(kRtlSdrAgcLadderSize - 1);
        ui->gain->setSingleStep(1);    // 0.01 dB
        ui->gain->setPageStep(100);    // 1.00 dB
        const bool clipGuardOverride = m_settings.m_swAgc
                && rtlSdrProfileIsPeakSensor(m_settings);
        ui->gain->setEnabled(!m_settings.m_swAgc || clipGuardOverride);
        ui->gain->setToolTip(clipGuardOverride
                ? tr("Reseed SAGC gain")
                : tr("Reference gain (dB)"));
        ui->gain->setValue(pos);
        return;
    }

    if (!m_gains.empty())
    {
        // Stock front-end Gain slider: show the stock gain actually applied by librtlsdr
        // (m_settings.m_gain is tenths of a dB on the driver's gain scale).
        const int gainTenths = m_settings.m_gain;
        int dist = abs(gainTenths - m_gains[0]);
        int pos = 0;
        for (uint i = 1; i < m_gains.size(); i++) {
            if (abs(gainTenths - m_gains[i]) < dist) {
                dist = abs(gainTenths - m_gains[i]);
                pos = i;
            }
        }
        const QSignalBlocker b(ui->gain);
        ui->gainText->setText(tr("%1.%2 dB").arg(m_gains[pos] / 10).arg(abs(m_gains[pos] % 10)));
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
    ui->fcPos->setToolTip(tr("Center offset %1 kHz").arg(QString::number((float) fShift / 1000.0f, 'g', 5)));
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
	{
		// Loading a preset or applying settings must only display the DS state; the
		// handler is for user clicks and would otherwise rewrite the frequency.
		const QSignalBlocker b(ui->checkBox);
		ui->checkBox->setChecked(m_settings.m_noModMode);
	}
	{
		const rtlsdr_tuner tunerType = m_sampleSource ? m_sampleSource->getTunerType() : RTLSDR_TUNER_UNKNOWN;
		const bool offsetTuningSupported = (tunerType != RTLSDR_TUNER_R820T)
				&& (tunerType != RTLSDR_TUNER_R828D);
		ui->offsetTuning->setEnabled(offsetTuningSupported && !m_settings.m_noModMode);
	}
	ui->rfBWabel->setEnabled(!m_settings.m_noModMode);
	ui->rfBW->setEnabled(!m_settings.m_noModMode);
	if (m_rbIfBw) m_rbIfBw->setEnabled(!m_settings.m_noModMode);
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

void RTLSDRGui::clearManualIfNcoOverride()
{
    bool agcChanged = false;
    const char *keys[] = { "p1_19", "p1_1a", "p1_1b" };
    for (const char *rawKey : keys) {
        const QString key = QString::fromLatin1(rawKey);
        const QString oldAgc = m_settings.m_rtlAgc;
        m_settings.m_rtlAgc = fieldStringRemove(m_settings.m_rtlAgc, key);
        if (m_settings.m_rtlAgc != oldAgc) agcChanged = true;
    }
    if (agcChanged && !m_settingsKeys.contains(QStringLiteral("rtlAgc"))) {
        m_settingsKeys.append(QStringLiteral("rtlAgc"));
    }
}

void RTLSDRGui::on_centerFrequency_changed(quint64 value)
{
    clearManualIfNcoOverride();
	m_settings.m_centerFrequency = value * 1000;
    if (m_settings.m_noModMode) {
        m_settings.m_centerFrequencyDs = m_settings.m_centerFrequency;
        m_settingsKeys.append("centerFrequencyDs");
    } else {
        m_settings.m_centerFrequencyNormal = m_settings.m_centerFrequency;
        m_settingsKeys.append("centerFrequencyNormal");
    }
    m_settingsKeys.append("centerFrequency");
	sendSettings();
}

void RTLSDRGui::on_decim_currentIndexChanged(int index)
{
	if ((index <0) || (index > 6)) {
		return;
	}

    clearManualIfNcoOverride();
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
    clearManualIfNcoOverride();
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
    clearManualIfNcoOverride();
	m_settings.m_loPpmCorrection = value;
    m_settingsKeys.append("loPpmCorrection");

	sendSettings();
}

void RTLSDRGui::applyGainStaircase(int pos)
{
    if (!m_agcGainLadder)
    {
        // Stock librtlsdr fallback: the slider indexes the driver's own gain list and the
        // value sent is the real stock tuner gain (tenths of a dB). Raw stage fields are left
        // untouched because there is no raw register access to back them.
        if (pos < 0 || pos >= (int) m_gains.size()) return;
        const int gain = m_gains[pos];
        ui->gainText->setText(tr("%1.%2 dB").arg(gain / 10).arg(abs(gain % 10)));
        m_settings.m_gain = gain;
        m_settings.m_lnaGainMode = true;    // manual tuner gain mode for the stock API
        m_regEditHold.restart();
        m_settingsKeys.append("gain");
        m_settingsKeys.append("lnaGainMode");
        sendSettings(200);
        return;
    }

    int gain = 0, lna = 0, mix = 0, vgaWord = 0;
    if (m_settings.m_swAgc) {
        const bool clipGuard = rtlSdrProfileIsPeakSensor(m_settings);
        if (clipGuard && pos >= 0 && pos < kRtlSdrAgcLadderSize) {
            // ADS-B clip guard tracks peak headroom: the main Gain slider stays
            // active as a controlled override/reseed of the SAGC gain. Hardware AGC stages
            // remain under their own control because the SAGC apply path skips them.
            const int dist = rtlSdrEffectiveGainDist(m_settings.m_gainDistribution, true);
            const float gainDb = s_ladderPosDb(pos, dist);
            ui->gainText->setText(tr("%1 dB").arg(gainDb, 0, 'f', 2));
            m_settings.m_gain = rtlSdrAgcLadderGainTenths(pos);
            m_regEditHold.restart();
            if (m_sampleSource) {
                m_sampleSource->requestSwAgcGainOverride(gainDb);
            }
            return;
        }
        displayGains(); // SAGC owns the VGA pin; manual LNA/MIX edits are ignored while on
        return;
    }
    if (pos < 0 || pos >= kRtlSdrAgcLadderSize) return;
    const int dist = rtlSdrEffectiveGainDist(m_settings.m_gainDistribution, false);
    const RtlSdrGainStep step = rtlSdrAgcLadderEntry(pos, dist);
    lna = step.lna;
    mix = step.mix;
    vgaWord = step.vgaWord;
    gain = rtlSdrAgcLadderGainTenths(pos);
    {
        const QSignalBlocker b1(m_dLnaGain);
        const QSignalBlocker b2(m_dMixGain);
        const QSignalBlocker b3(m_cLnaMode);
        const QSignalBlocker b4(m_cMixMode);
        const QSignalBlocker b5(ui->agc);
        if (m_dLnaGain) m_dLnaGain->setValue(s_lnaPercent(lna));
        if (m_dMixGain) m_dMixGain->setValue(s_mixPercent(mix));
        if (m_cLnaMode) m_cLnaMode->setChecked(false);
        if (m_cMixMode) m_cMixMode->setChecked(false);
        if (ui->agc) ui->agc->setChecked(false);
    }
    ui->gainText->setText(tr("%1 dB").arg(s_ladderPosDb(pos, dist), 0, 'f', 2));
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
    if (!m_settings.m_swAgc)
    {
        // Manual mode: the main Gain slider also drives the VGA pin word in tandem.
        m_settings.m_vgaMode = true;
        m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, vgaWord);
        if (m_dVgaCode) {
            const QSignalBlocker b(m_dVgaCode);
            m_dVgaCode->setRange(0, 100);
            m_dVgaCode->setValue(s_vgaPercent(vgaWord));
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
    clearManualIfNcoOverride();
    m_settings.m_transverterMode = ui->transverter->getDeltaFrequencyAcive();
    m_settings.m_transverterDeltaFrequency = ui->transverter->getDeltaFrequency();
    m_settings.m_iqOrder = ui->transverter->getIQOrder();
    qDebug("RTLSDRGui::on_transverter_clicked: %lld Hz %s", m_settings.m_transverterDeltaFrequency, m_settings.m_transverterMode ? "on" : "off");
    updateFrequencyLimits();
    m_settings.m_centerFrequency = ui->centerFrequency->getValueNew()*1000;
    if (m_settings.m_noModMode) {
        m_settings.m_centerFrequencyDs = m_settings.m_centerFrequency;
        m_settingsKeys.append("centerFrequencyDs");
    } else {
        m_settings.m_centerFrequencyNormal = m_settings.m_centerFrequency;
        m_settingsKeys.append("centerFrequencyNormal");
    }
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
    const int state = m_deviceUISet->m_deviceAPI->state();
    const bool deviceUnavailable = m_sampleSource && m_sampleSource->isDeviceUnavailable();
    const bool running = (state == DeviceAPI::StRunning) || (state == DeviceAPI::StReady);
    const bool errorState = (state == DeviceAPI::StError)
        || (((state == DeviceAPI::StIdle) || (state == DeviceAPI::StNotStarted)) && deviceUnavailable);

    {
        const QSignalBlocker blocker(ui->startStop);
        ui->startStop->setChecked(running);
    }
    ui->startStop->setToolButtonStyle(Qt::ToolButtonIconOnly);
    ui->startStop->setText(QString());

    if (errorState) {
        ui->startStop->setStyleSheet("QToolButton { background-color : red; }");
        ui->startStop->setToolTip(tr("RTL-SDR is not streaming.\nPress Run to retry; if it cannot open, unplug and replug the dongle, then press Run."));
    } else if (running) {
        ui->startStop->setStyleSheet("QToolButton { background-color : green; }");
        ui->startStop->setToolTip(tr("RTL-SDR is running. Press Stop to stop acquisition."));
    } else if (state == DeviceAPI::StIdle) {
        ui->startStop->setStyleSheet("QToolButton { background-color : blue; }");
        ui->startStop->setToolTip(tr("RTL-SDR is stopped. Press Run to start acquisition."));
    } else {
        ui->startStop->setStyleSheet("QToolButton { background:rgb(79,79,79); }");
        ui->startStop->setToolTip(tr("RTL-SDR is not started. Press Run to start acquisition."));
    }
}

void RTLSDRGui::updateLevel()
{
    if (!m_regReadbackClock.isValid() || (m_regReadbackClock.elapsed() >= 20)) {
        updateRegisterReadback();
        m_regReadbackClock.restart();
    }

    const int state = m_deviceUISet->m_deviceAPI->state();
    // StReady is a running engine that has not yet been started from the API/UI; the samples
    // are flowing in both cases, so both are worth showing a level for
    if ((state != DeviceAPI::StRunning) && (state != DeviceAPI::StReady)) {
        if (m_levelMeter) {
            m_levelMeter->reset();
            updateLevelTable(false, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            m_levelTableClock.invalidate();
        }
        return;
    }

    double magsqAvg = 0.0, magsqPeak = 0.0;
    int nbMagsqSamples = 1;
    m_sampleSource->getMagSqLevels(magsqAvg, magsqPeak, nbMagsqSamples);
    const double powDbAvg = CalcDb::dbPower(magsqAvg);
    const double powDbPeak = CalcDb::dbPower(magsqPeak);

    if (m_levelMeter) {
        m_levelMeter->levelChanged(
                (100.0f + powDbAvg) / 100.0f,
                (100.0f + powDbPeak) / 100.0f,
                nbMagsqSamples);
        if (!m_levelTableClock.isValid() || (m_levelTableClock.elapsed() >= 500)) {
            updateLevelTable(true,
                    m_sampleSource->getWindowRmsDbfs(),
                    m_sampleSource->getWindowPeakDbfs(),
                    m_sampleSource->getWindowClipPercent(),
                    m_sampleSource->getLatchedRmsDbfs(),
                    m_sampleSource->getLatchedPeakDbfs(),
                    m_sampleSource->getLatchedClipPercent());
            m_levelTableClock.restart();
        }
    }
}

void RTLSDRGui::updateLevelTable(bool valid, float winRms, float winPeak, float winClip,
                                  float latRms, float latPeak, float latClip)
{
    if (!m_levelTable) {
        return;
    }
    const float values[2][3] = {
        { winRms, winPeak, winClip },
        { latRms, latPeak, latClip }
    };
    for (int col = 0; col < 3; ++col) {
        QString texts[2];
        int maxWidth = 0;
        for (int row = 0; row < 2; ++row) {
            QLabel *cell = m_levelTableValue[row][col];
            if (!cell) {
                continue;
            }
            texts[row] = valid
                    ? QString::number(values[row][col], 'f', col == 2 ? 2 : 1)
                        + (col == 2 ? QStringLiteral("%") : QString())
                    : QStringLiteral("--");
            const QFontMetricsF metrics(cell->font());
            maxWidth = qMax(maxWidth, (int) std::ceil(metrics.horizontalAdvance(texts[row])));
        }
        for (int row = 0; row < 2; ++row) {
            QLabel *cell = m_levelTableValue[row][col];
            if (!cell) {
                continue;
            }
            cell->setText(texts[row]);
            // ADS-B column formatting: right-aligned numbers in a block as wide as the
            // widest value, with the block centred in a fixed-width column so the
            // whitespace splits evenly on both sides.
            cell->setFixedWidth(maxWidth);
        }
    }
}

void RTLSDRGui::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void RTLSDRGui::on_checkBox_stateChanged(int state)
{
    clearManualIfNcoOverride();
    const bool directSampling = (state == Qt::Checked);
    const rtlsdr_tuner tunerType = m_sampleSource ? m_sampleSource->getTunerType() : RTLSDR_TUNER_UNKNOWN;
    const bool offsetTuningSupported = (tunerType != RTLSDR_TUNER_R820T)
            && (tunerType != RTLSDR_TUNER_R828D);

    if (directSampling)
    {
        // Save the non-DS frequency and recall the saved DS frequency (1000 kHz by default).
        m_settings.m_centerFrequencyNormal = m_settings.m_centerFrequency;
        m_settings.m_centerFrequency = m_settings.m_centerFrequencyDs;
        m_settings.m_noModMode = true;
    }
    else
    {
        // Save the DS frequency and recall the saved non-DS frequency.
        m_settings.m_centerFrequencyDs = m_settings.m_centerFrequency;
        m_settings.m_centerFrequency = m_settings.m_centerFrequencyNormal;
        m_settings.m_noModMode = false;
    }
    ui->offsetTuning->setEnabled(offsetTuningSupported && !directSampling);
    ui->rfBWabel->setEnabled(!directSampling);
    ui->rfBW->setEnabled(!directSampling);
    if (m_rbIfBw) m_rbIfBw->setEnabled(!directSampling);

    {
        const QSignalBlocker b(ui->centerFrequency);
        updateFrequencyLimits();
        // ValueDial::setValue() clamps to the range limits if the saved frequency is out
        // of range for the newly selected mode.
        ui->centerFrequency->setValue(m_settings.m_centerFrequency / 1000);
        m_settings.m_centerFrequency = ui->centerFrequency->getValueNew() * 1000;
    }
    if (directSampling) {
        m_settings.m_centerFrequencyDs = m_settings.m_centerFrequency;
    } else {
        m_settings.m_centerFrequencyNormal = m_settings.m_centerFrequency;
    }

    m_settingsKeys.append("noModMode");
    m_settingsKeys.append("centerFrequency");
    m_settingsKeys.append("centerFrequencyNormal");
    m_settingsKeys.append("centerFrequencyDs");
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
    clearManualIfNcoOverride();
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
    clearManualIfNcoOverride();
    m_settings.m_rfBandwidth = (quint32) (value * 1000);
    m_settingsKeys.append("rfBandwidth");
    sendSettings();
}

void RTLSDRGui::on_lowSampleRate_toggled(bool checked)
{
    clearManualIfNcoOverride();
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
    ui->replayPlus->setToolTip(QString("+%1 s delay").arg(step));
    ui->replayMinus->setText(QString("-%1s").arg(step));
    ui->replayMinus->setToolTip(QString("-%1 s delay").arg(step));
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




void RTLSDRGui::setSwAgcProfileIndex(int profileId)
{
    if (m_settings.m_swAgcProfile != profileId) {
        m_settings.m_swAgcProfile = profileId;
        m_settingsKeys.append("swAgcProfile");
        sendSettings();
    }
}

void RTLSDRGui::setupRegisterPanel()
{
    QWidget *host = getContents();
    QVBoxLayout *root = qobject_cast<QVBoxLayout *>(ui->verticalLayout);
    if (!root) {
        return;
    }
    m_wideWidgets.clear();

    // SAGC and DAGC are single-character boxes in the stock Gain row, in the place of the
    // legacy combined AGC checkbox. Everything else lives in the settings dialog.
    if (ui->gridLayout_gain) ui->gridLayout_gain->removeWidget(ui->agc);
    ui->agc->hide();
    ui->agc->setToolTip(tr("Hardware AGC"));

    QWidget *agcBox = new QWidget(host);
    QHBoxLayout *agcLayout = new QHBoxLayout(agcBox);
    agcLayout->setContentsMargins(0, 0, 0, 0);
    agcLayout->setSpacing(2);

    m_cSwAgc = new ButtonSwitch(agcBox);
    m_cSwAgc->setText(tr("S"));
    m_cSwAgc->setFixedSize(20, 20);
    m_cSwAgc->setChecked(m_settings.m_swAgc);
    m_cSwAgc->setToolTip(tr("SAGC on/off"));
    connect(m_cSwAgc, &ButtonSwitch::toggled, this, [this](bool on) {
        if (on) {
            m_settings.m_agc = false;
            if (m_cAgcExt) { const QSignalBlocker b(m_cAgcExt); m_cAgcExt->setChecked(false); }
            m_settingsKeys.append("agc");
        }
        m_settings.m_swAgc = on;
        m_settings.m_agcMode = on ? RTLSDRSettings::AGC_MODE_SOFTWARE_PIN : RTLSDRSettings::AGC_MODE_OFF;
        m_settings.m_vgaMode = true;
        if (!on) {
            const int driven = m_sampleSource ? m_sampleSource->getSwAgcDriven() : -99999;
            const int word = (driven >= kR82xxIfAgcRawMin)
                    ? driven
                    : (m_dVgaCode ? s_vgaWordFromPercent(m_dVgaCode->value())
                                  : pinWordFromSettings(m_settings.m_rtlAgc));
            m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, word);
            m_settingsKeys.append("rtlAgc");
        }
        m_regEditHold.restart();
        m_settingsKeys.append("vgaMode");
        m_settingsKeys.append("swAgc");
        m_settingsKeys.append("agcMode");
        sendSettings();
    });

    m_cAgcExt = new ButtonSwitch(agcBox);
    m_cAgcExt->setText(tr("D"));
    m_cAgcExt->setFixedSize(20, 20);
    m_cAgcExt->setChecked(m_settings.m_agc);
    m_cAgcExt->setToolTip(tr("Digital AGC (DAGC), RTL2832U page 0 0x19 bit 5 (rtlsdr_set_agc_mode).\n"
                             "Bench: closed-loop digital AGC that regulated steady FM to ~-11.7 dBFS across input levels, not a fixed +18 dB boost.\n"
                             "On pulsed ADS-B it boosts to maximum gain (dagc_val=255) and can clip peaks. Not recommended for pulsed signals."));
    connect(m_cAgcExt, &ButtonSwitch::toggled, this, [this](bool on) {
        m_settings.m_agc = on;
        if (on) {
            const bool swWasOn = m_settings.m_swAgc;
            m_settings.m_swAgc = false;
            m_settings.m_agcMode = RTLSDRSettings::AGC_MODE_OFF;
            if (swWasOn) {
                const int word = m_dVgaCode ? s_vgaWordFromPercent(m_dVgaCode->value())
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

    // Single 3-bar settings icon at the end of the Gain row; the stock replay row is untouched.
    m_advancedButton = new QToolButton(agcBox);
    m_advancedButton->setFixedSize(20, 20);
    m_advancedButton->setIcon(QIcon(QStringLiteral(":/listing.png")));
    m_advancedButton->setIconSize(QSize(16, 16));
    m_advancedButton->setAutoRaise(true);
    m_advancedButton->setToolTip(tr("RTL-SDR settings"));
    connect(m_advancedButton, &QToolButton::clicked, this, [this]() {
        if (!m_advancedDialog) return;
        m_advancedDialog->show();
        m_advancedDialog->raise();
        m_advancedDialog->activateWindow();
    });

    agcLayout->addWidget(m_cSwAgc);
    agcLayout->addWidget(m_cAgcExt);
    agcLayout->addWidget(m_advancedButton);
    if (ui->gridLayout_gain) ui->gridLayout_gain->addWidget(agcBox, 0, 3);

    // ---- Sample level meter in the main device panel (always visible while adjusting) ----
    {
        QWidget *levelRow = new QWidget(host);
        QHBoxLayout *levelLayout = new QHBoxLayout(levelRow);
        levelLayout->setContentsMargins(0, 0, 0, 0);
        QLabel *levelUnits = new QLabel(tr("dB"), levelRow);
        m_levelMeter = new LevelMeterSignalDB(levelRow);
        m_levelMeter->setColorTheme(LevelMeterSignalDB::ColorGreenAndBlue);
        m_levelMeter->setRange(-100, 0);
        m_levelMeter->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::MinimumExpanding);
        m_levelMeter->setMinimumSize(0, 24);
        m_levelMeter->setFont(QFont(QStringLiteral("Liberation Mono"), 8));
        m_levelMeter->setToolTip(QString());
        m_levelMeter->setCursor(Qt::PointingHandCursor);
        m_levelMeter->installEventFilter(this);
        levelLayout->addWidget(levelUnits);
        levelLayout->addWidget(m_levelMeter, 1);
        int levelsIndex = root->count();
        const int line3Index = root->indexOf(ui->line_3);
        if (line3Index >= 0) {
            levelsIndex = line3Index + 1; // directly above the Gain row
        } else {
            const int lineIndex = root->indexOf(ui->line);
            if (lineIndex >= 0) levelsIndex = lineIndex;
        }
        root->insertWidget(levelsIndex, levelRow);

        // Level table beneath the meter; clicking the meter toggles it.
        m_levelTable = new QWidget(host);
        m_levelTable->setObjectName(QStringLiteral("levelTable"));
        QGridLayout *tableLayout = new QGridLayout(m_levelTable);
        tableLayout->setContentsMargins(4, 2, 4, 2);
        tableLayout->setHorizontalSpacing(0);
        tableLayout->setVerticalSpacing(1);
        auto makeCell = [&](const QString& text, Qt::Alignment align, int width, bool bold) -> QLabel* {
            QLabel *lbl = new QLabel(text, m_levelTable);
            lbl->setAlignment(align);
            if (width > 0) {
                lbl->setFixedWidth(width);
            }
            if (bold) {
                QFont f = lbl->font();
                f.setBold(true);
                lbl->setFont(f);
            }
            return lbl;
        };
        tableLayout->addWidget(makeCell(tr("Period"), Qt::AlignHCenter | Qt::AlignVCenter, 48, true), 0, 0);
        tableLayout->addWidget(makeCell(QString(), Qt::AlignLeft, 12, false), 0, 1);
        tableLayout->addWidget(makeCell(tr("RMS"), Qt::AlignHCenter | Qt::AlignVCenter, 64, true), 0, 2);
        tableLayout->addWidget(makeCell(QString(), Qt::AlignLeft, 12, false), 0, 3);
        tableLayout->addWidget(makeCell(tr("Pk"), Qt::AlignHCenter | Qt::AlignVCenter, 64, true), 0, 4);
        tableLayout->addWidget(makeCell(QString(), Qt::AlignLeft, 12, false), 0, 5);
        tableLayout->addWidget(makeCell(tr("Clip"), Qt::AlignHCenter | Qt::AlignVCenter, 76, true), 0, 6);
        const QString rowLabels[2] = { QStringLiteral(".5s"), QStringLiteral("10s") };
        for (int row = 0; row < 2; ++row) {
            const int gridRow = row + 1;
            tableLayout->addWidget(makeCell(rowLabels[row], Qt::AlignHCenter | Qt::AlignVCenter, 48, false), gridRow, 0);
            int col = 2;
            for (int value = 0; value < 3; ++value) {
                m_levelTableValue[row][value] = makeCell(QStringLiteral("--"),
                        Qt::AlignRight | Qt::AlignVCenter, 0, false);
                tableLayout->addWidget(m_levelTableValue[row][value], gridRow, col,
                        Qt::AlignHCenter | Qt::AlignVCenter);
                col += 2;
            }
        }
        root->insertWidget(levelsIndex + 1, m_levelTable);
        m_levelTable->setVisible(false);
    }

    // IF filter bandwidth readback on the main panel, right of the RFBW value.
    m_rbIfBw = new QLabel(QStringLiteral("--"), host);
    m_rbIfBw->setObjectName(QStringLiteral("ifFilterBwReadback"));
    m_rbIfBw->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    m_rbIfBw->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    // Reserve the width of the widest value so the right-justified DS/RFBW row does not
    // shift when the readback changes between a bandwidth and "--" (direct sampling).
    m_rbIfBw->setFixedWidth(m_rbIfBw->fontMetrics().horizontalAdvance(tr("%1 MHz").arg(8.0, 0, 'f', 2)) + 2);
    m_rbIfBw->setToolTip(tr("IF filter bandwidth (R820T R0A/R0B readback)"));
    {
        int rfBWIndex = ui->horizontalLayout_direct->indexOf(ui->rfBW);
        if (rfBWIndex >= 0) {
            ui->horizontalLayout_direct->insertWidget(rfBWIndex + 1, m_rbIfBw);
        } else {
            ui->horizontalLayout_direct->addWidget(m_rbIfBw);
        }
    }

    setupAdvancedDialog();
    refreshDeviceCapabilities();
}

void RTLSDRGui::refreshDeviceCapabilities()
{
    if (!m_sampleSource) {
        return;
    }

    const bool rawAccess = m_sampleSource->hasRawRegisterAccess();
    const rtlsdr_tuner tunerType = m_sampleSource->getTunerType();
    const bool rawChanged = (rawAccess != m_rawAccess);
    m_rawAccess = rawAccess;
    m_agcGainLadder = m_rawAccess
            && ((tunerType == RTLSDR_TUNER_R820T) || (tunerType == RTLSDR_TUNER_R828D));
    m_gains = m_sampleSource->getGains();

    // The tuner is only known after a successful open. If the device was missing when
    // the source was constructed, the first successful Start/recovery must update the
    // panel instead of leaving it stuck on "Tuner: Unknown" with every raw control
    // disabled forever.
    ui->tunerType->setText("Tuner: " + m_sampleSource->getTunerName());
    const bool offsetTuningEnabled =
            (tunerType != RTLSDR_TUNER_R820T) && (tunerType != RTLSDR_TUNER_R828D);
    ui->offsetTuning->setEnabled(offsetTuningEnabled);

    const QList<QWidget*> rawWidgets = {
        m_cSwAgc, m_comboSwAgcProfile, m_swAgcProfileButton, m_swAgcEditButton,
        m_comboGainDistribution,
        m_dLnaGain, m_cLnaMode, m_dMixGain, m_cMixMode, m_dVgaCode,
        m_sLnaVthHigh, m_sLnaVthLow, m_sMixVthHigh, m_sMixVthLow,
        m_sPdet3Gain, m_sPdet1Gain, m_sPdet2Gain, m_sPdetClock,
        m_cPdet1, m_cPdet3, m_cFilterExt,
        m_firCombo, m_firEditButton, m_comboAgcClock, m_cRfFilt,
        m_sSwAgcTarget, m_sSwAgcTargetBox
    };
    for (QWidget *w : rawWidgets) {
        if (w) w->setEnabled(m_rawAccess);
    }
    // Clock enable is intentionally fixed on (PLL lock requires it); never enable it
    // through the capability refresh.
    if (m_cAgcClkEnb) {
        m_cAgcClkEnb->setEnabled(false);
    }
    if (m_rawNotice) {
        m_rawNotice->setVisible(!m_rawAccess);
    }
    if (m_dLnaGain) m_dLnaGain->setEnabled(m_rawAccess && !m_settings.m_swAgc);
    if (m_dMixGain) m_dMixGain->setEnabled(m_rawAccess && !m_settings.m_swAgc);
    if (m_dVgaCode) m_dVgaCode->setEnabled(m_rawAccess && !m_settings.m_swAgc);

    if (rawChanged) {
        displayGains();
        updateRegisterReadback();
    }
}

void RTLSDRGui::setupAdvancedDialog()
{
    QDialog *dialog = new QDialog(this);
    dialog->setWindowTitle(tr("RTL-SDR Settings"));
    dialog->setModal(false);
    QVBoxLayout *dialogLayout = new QVBoxLayout(dialog);
    dialogLayout->setContentsMargins(6, 4, 6, 6);
    dialogLayout->setSpacing(4);
    QScrollArea *scroll = new QScrollArea(dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    QWidget *page = new QWidget(scroll);
    QVBoxLayout *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(4, 4, 4, 4);
    pageLayout->setSpacing(3);
    scroll->setWidget(page);
    dialogLayout->addWidget(scroll, 1);
    auto compactForm = [](QFormLayout *form) {
        form->setContentsMargins(6, 3, 6, 4);
        form->setHorizontalSpacing(6);
        form->setVerticalSpacing(2);
    };

    m_rawNotice = new QLabel(
        tr("librtlsdr has no raw register access: raw controls are disabled; stock Gain and AGC use the standard API."),
        page);
    m_rawNotice->setWordWrap(true);
    m_rawNotice->setVisible(false);
    pageLayout->addWidget(m_rawNotice);

    // ---- Frequency error / manual IF NCO correction ----
    QGroupBox *freqBox = new QGroupBox(tr("Frequency"), page);
    QFormLayout *freqForm = new QFormLayout(freqBox);
    compactForm(freqForm);
    m_rbFreqError = new QLabel(QStringLiteral("--"), freqBox);
    m_rbFreqError->setFixedWidth(90);
    m_rbFreqError->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbFreqError->setToolTip(tr("Calculated LO/IF tuning error including +1/4 SDM step"));
    freqForm->addRow(tr("Tuning error"), m_rbFreqError);
    m_rbIfNcoWord = new QLabel(QStringLiteral("--"), freqBox);
    m_rbIfNcoWord->setFixedWidth(90);
    m_rbIfNcoWord->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbIfNcoWord->setToolTip(tr("Programmed RTL2832 IF NCO word (22-bit two's complement)"));
    freqForm->addRow(tr("IF NCO word"), m_rbIfNcoWord);
    QWidget *freqButtonRow = new QWidget(freqBox);
    QHBoxLayout *freqButtonLayout = new QHBoxLayout(freqButtonRow);
    freqButtonLayout->setContentsMargins(0, 0, 0, 0);
    freqButtonLayout->setSpacing(4);
    m_fixFreqButton = new QPushButton(tr("Fix frequency"), freqButtonRow);
    m_fixFreqButton->setToolTip(tr("Apply a one-shot DDC correction for the current tuning error (manual, not automatic). It is cleared automatically when frequency, RFBW, decimation, sample rate or PPM changes."));
    m_resetNcoButton = new QPushButton(tr("Reset NCO"), freqButtonRow);
    m_resetNcoButton->setToolTip(tr("Clear the manual IF NCO override and rewrite the driver base IF NCO at the current RF bandwidth"));
    freqButtonLayout->addWidget(m_fixFreqButton);
    freqButtonLayout->addWidget(m_resetNcoButton);
    freqButtonLayout->addStretch(1);
    freqForm->addRow(freqButtonRow);
    connect(m_fixFreqButton, &QPushButton::clicked, this, [this]() {
        if (!m_sampleSource) return;
        const int tenths = m_sampleSource->getFreqErrorTenthsHz();
        const int word = m_sampleSource->getIfFreqRegWord();
        const int rtlXtal = m_sampleSource->getRtlXtalHz();
        if (tenths == RTLSDRThread::kFreqErrorInvalid
                || word == RTLSDRThread::kIfFreqRegInvalid || rtlXtal <= 0) {
            return;
        }
        const double stepHz = (double) rtlXtal / 4194304.0;
        const double errorHz = tenths / 10.0;
        const long long delta = std::llround(-errorHz / stepHz);
        long long newWord = (long long) word + delta;
        if (newWord < -2097152LL) newWord = -2097152LL;
        if (newWord > 2097151LL) newWord = 2097151LL;
        if (newWord == (long long) word) return;
        const quint32 u = (quint32) newWord & 0x3fffffU;
        m_settings.m_rtlAgc = fieldStringSet(m_settings.m_rtlAgc, QStringLiteral("p1_19"), (int) ((u >> 16) & 0x3f));
        m_settings.m_rtlAgc = fieldStringSet(m_settings.m_rtlAgc, QStringLiteral("p1_1a"), (int) ((u >> 8) & 0xff));
        m_settings.m_rtlAgc = fieldStringSet(m_settings.m_rtlAgc, QStringLiteral("p1_1b"), (int) (u & 0xff));
        m_settingsKeys.append("rtlAgc");
        m_regEditHold.restart();
        sendSettings();
    });
    connect(m_resetNcoButton, &QPushButton::clicked, this, [this]() {
        m_settings.m_rtlAgc = fieldStringRemove(m_settings.m_rtlAgc, QStringLiteral("p1_19"));
        m_settings.m_rtlAgc = fieldStringRemove(m_settings.m_rtlAgc, QStringLiteral("p1_1a"));
        m_settings.m_rtlAgc = fieldStringRemove(m_settings.m_rtlAgc, QStringLiteral("p1_1b"));
        m_settingsKeys.append("rtlAgc");
        m_settingsKeys.append("rfBandwidth");
        m_regEditHold.restart();
        sendSettings();
    });
    // ---- SAGC ----
    QGroupBox *sagcBox = new QGroupBox(tr("SAGC"), page);
    QFormLayout *sagcForm = new QFormLayout(sagcBox);
    compactForm(sagcForm);

    QWidget *profileRow = new QWidget(sagcBox);
    QHBoxLayout *profileLayout = new QHBoxLayout(profileRow);
    profileLayout->setContentsMargins(0, 0, 0, 0);
    profileLayout->setSpacing(4);
    if (m_settings.m_swAgcProfiles.trimmed().isEmpty()) {
        const QString fileStore = RtlSdrSwAgcProfileStore::loadFile();
        if (!fileStore.isEmpty()) m_settings.m_swAgcProfiles = fileStore;
    }
    m_comboSwAgcProfile = new QComboBox(profileRow);
    m_comboSwAgcProfile->setToolTip(tr("SAGC profile"));
    rtlSdrFillProfileCombo(m_comboSwAgcProfile, m_settings);
    const auto syncActiveTarget = [this]() {
        const RtlSdrSwAgcCustomProfile p = RtlSdrSwAgcProfileStore::resolve(
                m_settings.m_swAgcProfile, rtlSdrEffectiveProfileStore(m_settings), m_settings.m_swAgcCustom);
        const int tenths = qBound(-600, (int) std::lround(p.rmsTargetDb * 10.0), 0);
        m_settings.m_swAgcTargetTenths = tenths;
        m_settings.m_swAgcTargetDb = (tenths >= 0) ? 0 : (tenths - 5) / 10;
    };
    connect(m_comboSwAgcProfile, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int comboIdx) {
        if (comboIdx < 0 || !m_comboSwAgcProfile) return;
        setSwAgcProfileIndex(m_comboSwAgcProfile->itemData(comboIdx).toInt());
    });
    const auto deleteProfile = [this](int id) {
        QString store = rtlSdrEffectiveProfileStore(m_settings);
        store = RtlSdrSwAgcProfileStore::remove(store, id);
        m_settings.m_swAgcProfiles = store;
        const auto remaining = RtlSdrSwAgcProfileStore::entries(store);
        if (!remaining.isEmpty()) {
            m_settings.m_swAgcProfile = remaining.first().id;
        } else {
            m_settings.m_swAgcProfile = 0;
        }
        RtlSdrSwAgcProfileStore::saveFile(store);
        rtlSdrFillProfileCombo(m_comboSwAgcProfile, m_settings);
        m_settingsKeys.append("swAgcProfiles");
        m_settingsKeys.append("swAgcProfile");
        const RtlSdrSwAgcCustomProfile p = RtlSdrSwAgcProfileStore::resolve(
                m_settings.m_swAgcProfile, rtlSdrEffectiveProfileStore(m_settings), m_settings.m_swAgcCustom);
        const int tenths = qBound(-600, (int) std::lround(p.rmsTargetDb * 10.0), 0);
        m_settings.m_swAgcTargetTenths = tenths;
        m_settings.m_swAgcTargetDb = (tenths >= 0) ? 0 : (tenths - 5) / 10;
        m_settingsKeys.append("swAgcTarget");
        sendSettings();
    };
    m_swAgcEditButton = new QPushButton(tr("Edit..."), profileRow);
    m_swAgcEditButton->setToolTip(tr("Edit the selected SAGC profile (sensor, loop filter, sliders, Bode plot)"));
    connect(m_swAgcEditButton, &QPushButton::clicked, this, [this, deleteProfile, syncActiveTarget]() {
        const int id = m_settings.m_swAgcProfile;
        const QString store = rtlSdrEffectiveProfileStore(m_settings);
        const RtlSdrSwAgcCustomProfile initial = RtlSdrSwAgcProfileStore::resolve(id, store, m_settings.m_swAgcCustom);
        const QString name = RtlSdrSwAgcProfileStore::nameFor(id, store);
        const bool adsbProfile = id == RTLSDRSettings::SWAGC_PROFILE_ADSB
                || name.contains(QStringLiteral("ADS-B"), Qt::CaseInsensitive)
                || initial.mode == RtlSdrSwAgcCustomProfile::SENSOR_PEAK;
        const RtlSdrSwAgcCustomProfile factory =
                (id >= 0 && id < 7)
                ? RtlSdrSwAgcCustomProfile::defaultsForProfile(id)
                : (adsbProfile
                   ? RtlSdrSwAgcCustomProfile::defaultsForProfile(RTLSDRSettings::SWAGC_PROFILE_ADSB)
                   : RtlSdrSwAgcCustomProfile::defaultsForProfile(6));
        SwAgcProfileEditorDialog dialog(
            id, name, initial, factory,
            [this, id, syncActiveTarget](const RtlSdrSwAgcCustomProfile &p) {
                QString store = rtlSdrEffectiveProfileStore(m_settings);
                store = RtlSdrSwAgcProfileStore::update(store, id, p);
                m_settings.m_swAgcProfiles = store;
                RtlSdrSwAgcProfileStore::saveFile(store);
                if (id == m_settings.m_swAgcProfile) syncActiveTarget();
                m_settingsKeys.append("swAgcProfiles");
                if (id == m_settings.m_swAgcProfile) m_settingsKeys.append("swAgcTarget");
                sendSettings();
            },
            [this, id](const QString &newName) {
                QString store = rtlSdrEffectiveProfileStore(m_settings);
                store = RtlSdrSwAgcProfileStore::rename(store, id, newName);
                m_settings.m_swAgcProfiles = store;
                RtlSdrSwAgcProfileStore::saveFile(store);
                rtlSdrFillProfileCombo(m_comboSwAgcProfile, m_settings);
                m_settingsKeys.append("swAgcProfiles");
                sendSettings();
            },
            [this, id, factory, syncActiveTarget]() {
                QString store = rtlSdrEffectiveProfileStore(m_settings);
                store = RtlSdrSwAgcProfileStore::update(store, id, factory);
                m_settings.m_swAgcProfiles = store;
                RtlSdrSwAgcProfileStore::saveFile(store);
                if (id == m_settings.m_swAgcProfile) syncActiveTarget();
                m_settingsKeys.append("swAgcProfiles");
                if (id == m_settings.m_swAgcProfile) m_settingsKeys.append("swAgcTarget");
                sendSettings();
            },
            [deleteProfile, id]() { deleteProfile(id); },
            [this]() {
                RtlSdrSwAgcProfileStore::saveFile(rtlSdrEffectiveProfileStore(m_settings));
                sendSettings();
            },
            this);
        dialog.exec();
    });
    QPushButton *newButton = new QPushButton(tr("New..."), profileRow);
    newButton->setToolTip(tr("Create a new named SAGC profile from the current profile settings"));
    connect(newButton, &QPushButton::clicked, this, [this, syncActiveTarget]() {
        bool ok = false;
        const QString defaultName = tr("Profile %1").arg(RtlSdrSwAgcProfileStore::entries(
                rtlSdrEffectiveProfileStore(m_settings)).size() + 1);
        const QString name = QInputDialog::getText(this, tr("New SAGC Profile"), tr("Profile name:"),
                QLineEdit::Normal, defaultName, &ok);
        if (!ok || name.trimmed().isEmpty()) return;
        const QString storeIn = rtlSdrEffectiveProfileStore(m_settings);
        const RtlSdrSwAgcCustomProfile base = RtlSdrSwAgcProfileStore::resolve(
                m_settings.m_swAgcProfile, storeIn, m_settings.m_swAgcCustom);
        int newId = 0;
        QString store = RtlSdrSwAgcProfileStore::add(storeIn, name, base, &newId);
        m_settings.m_swAgcProfiles = store;
        m_settings.m_swAgcProfile = newId;
        RtlSdrSwAgcProfileStore::saveFile(store);
        rtlSdrFillProfileCombo(m_comboSwAgcProfile, m_settings);
        syncActiveTarget();
        m_settingsKeys.append("swAgcProfiles");
        m_settingsKeys.append("swAgcProfile");
        m_settingsKeys.append("swAgcTarget");
        sendSettings();
    });
    profileLayout->addWidget(m_comboSwAgcProfile, 1);
    profileLayout->addWidget(m_swAgcEditButton);
    profileLayout->addWidget(newButton);
    sagcForm->addRow(tr("Profile"), profileRow);

    // SAGC target is per-profile and lives in the profile editor's first section.

    m_rbSwAgc = new QLabel(QStringLiteral("--"), sagcBox);
    m_rbSwAgc->setFixedWidth(80);
    m_rbSwAgc->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbSwAgc->setToolTip(tr("SAGC gain request"));
    sagcForm->addRow(tr("SAGC output"), m_rbSwAgc);

    // ---- Gain controls: distribution, stage gains, detector take-off gains, total ----
    QGroupBox *stagesBox = new QGroupBox(tr("Gain controls"), page);
    QVBoxLayout *stagesLayout = new QVBoxLayout(stagesBox);
    stagesLayout->setContentsMargins(6, 3, 6, 4);
    stagesLayout->setSpacing(3);

    QFormLayout *distForm = new QFormLayout();
    compactForm(distForm);
    m_comboGainDistribution = new QComboBox(stagesBox);
    m_comboGainDistribution->addItem(tr("Auto (ADS-B LNA-first; else equal %)"));
    m_comboGainDistribution->addItem(tr("Equal percentage"));
    m_comboGainDistribution->addItem(tr("Equal dB share"));
    m_comboGainDistribution->addItem(tr("Equal step index"));
    m_comboGainDistribution->addItem(tr("Front-end cap 75%"));
    m_comboGainDistribution->addItem(tr("Front-end cap 50%"));
    m_comboGainDistribution->addItem(tr("Front-end cap 25%"));
    m_comboGainDistribution->addItem(tr("LNA > MIX > VGA (max sensitivity)"));
    m_comboGainDistribution->addItem(tr("LNA > VGA > MIX"));
    m_comboGainDistribution->addItem(tr("MIX > LNA > VGA"));
    m_comboGainDistribution->addItem(tr("MIX > VGA > LNA"));
    m_comboGainDistribution->addItem(tr("VGA > LNA > MIX"));
    m_comboGainDistribution->addItem(tr("VGA > MIX > LNA (max headroom)"));
    m_comboGainDistribution->setCurrentIndex(qBound((int) RTL_SDR_GAIN_DIST_AUTO,
            m_settings.m_gainDistribution, (int) RTL_SDR_GAIN_DIST_COUNT - 1));
    m_comboGainDistribution->setToolTip(tr("LNA/MIX/VGA gain split"));
    connect(m_comboGainDistribution, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_settings.m_gainDistribution = idx;
        m_settingsKeys.append("gainDistribution");
        sendSettings();
    });
    distForm->addRow(tr("Gain distribution"), m_comboGainDistribution);
    stagesLayout->addLayout(distForm);

    QGridLayout *stageGrid = new QGridLayout();
    stageGrid->setContentsMargins(0, 0, 0, 0);
    stageGrid->setHorizontalSpacing(4);
    stageGrid->setVerticalSpacing(1);
    auto makeCell = [&](QWidget *parent) {
        QLabel *cell = new QLabel(QStringLiteral("--"), parent);
        QFont mono(QStringLiteral("Liberation Mono"));
        mono.setPointSize(8);
        cell->setFont(mono);
        cell->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        return cell;
    };
    auto stageRow = [&](int r, const QString &name, QDial **dial, int value,
                        ButtonSwitch **agc, bool agcChecked, const QString &agcTip,
                        QLabel **val, QLabel **db, QLabel **pct, const QString &tip) {
        QLabel *lbl = new QLabel(name, stagesBox);
        lbl->setFixedWidth(34);
        lbl->setToolTip(tip);
        stageGrid->addWidget(lbl, r, 0);
        *dial = new QDial(stagesBox);
        (*dial)->setRange(0, 100);
        (*dial)->setValue(value);
        (*dial)->setSingleStep(1);
        (*dial)->setPageStep(1);
        (*dial)->setFixedSize(24, 24);
        (*dial)->setToolTip(tip);
        stageGrid->addWidget(*dial, r, 1);
        if (agc) {
            *agc = new ButtonSwitch(stagesBox);
            (*agc)->setText(tr("AGC"));
            (*agc)->setFixedHeight(21);
            (*agc)->setChecked(agcChecked);
            (*agc)->setToolTip(agcTip);
            stageGrid->addWidget(*agc, r, 2);
        }
        *val = makeCell(stagesBox);
        (*val)->setFixedWidth(56);
        (*val)->setToolTip(tip);
        stageGrid->addWidget(*val, r, 3);
        *db = makeCell(stagesBox);
        (*db)->setFixedWidth(68);
        (*db)->setToolTip(tip);
        stageGrid->addWidget(*db, r, 4);
        *pct = makeCell(stagesBox);
        (*pct)->setFixedWidth(44);
        (*pct)->setToolTip(tip);
        stageGrid->addWidget(*pct, r, 5);
    };
    stageGrid->setColumnStretch(6, 1);
    stageRow(0, tr("LNA"), &m_dLnaGain, s_lnaPercent(m_settings.m_lnaGain),
             &m_cLnaMode, !m_settings.m_lnaGainMode, tr("LNA AGC"),
             &m_rbLnaVal, &m_rbLnaDb, &m_rbLnaPct, tr("LNA gain"));
    stageRow(1, tr("MIX"), &m_dMixGain, s_mixPercent(m_settings.m_mixGain),
             &m_cMixMode, m_settings.m_mixGainMode, tr("MIX AGC"),
             &m_rbMixVal, &m_rbMixDb, &m_rbMixPct, tr("MIX gain"));
    stageRow(2, tr("VGA"), &m_dVgaCode, s_vgaPercent(pinWordFromSettings(m_settings.m_rtlAgc)),
             nullptr, false, QString(), &m_rbVgaVal, &m_rbVgaDb, &m_rbVgaPct,
             tr("VGA gain"));
    connect(m_dLnaGain, &QDial::valueChanged, this, [this](int v) {
        m_settings.m_lnaGain = s_lnaIndexFromPercent(v); m_regEditHold.restart(); m_settingsKeys.append("lnaGain"); sendSettings(200);
    });
    connect(m_cLnaMode, &ButtonSwitch::toggled, this, [this](bool checked) {
        m_settings.m_lnaGainMode = !checked;
        { const QSignalBlocker b(ui->agc); ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode); }
        m_regEditHold.restart(); m_settingsKeys.append("lnaGainMode"); sendSettings();
    });
    connect(m_dMixGain, &QDial::valueChanged, this, [this](int v) {
        m_settings.m_mixGain = s_mixIndexFromPercent(v); m_regEditHold.restart(); m_settingsKeys.append("mixGain"); sendSettings(200);
    });
    connect(m_cMixMode, &ButtonSwitch::toggled, this, [this](bool checked) {
        m_settings.m_mixGainMode = checked;
        { const QSignalBlocker b(ui->agc); ui->agc->setChecked((!m_settings.m_lnaGainMode) && m_settings.m_mixGainMode); }
        m_regEditHold.restart(); m_settingsKeys.append("mixGainMode"); sendSettings();
    });
    connect(m_dVgaCode, &QDial::valueChanged, this, [this](int v) {
        m_settings.m_vgaMode = true;
        m_settings.m_rtlAgc = pinWordString(m_settings.m_rtlAgc, s_vgaWordFromPercent(v));
        m_regEditHold.restart();
        m_settingsKeys.append("vgaMode");
        m_settingsKeys.append("rtlAgc");
        sendSettings(200);
    });
    stagesLayout->addLayout(stageGrid);

    QLabel *totalLbl = new QLabel(tr("Total"), stagesBox);
    totalLbl->setFixedWidth(34);
    totalLbl->setToolTip(tr("Estimated LNA+MIX+VGA gain"));
    stageGrid->addWidget(totalLbl, 3, 0);
    m_rbTotal = makeCell(stagesBox);
    m_rbTotal->setFixedWidth(68);
    m_rbTotal->setToolTip(tr("Estimated LNA+MIX+VGA gain"));
    stageGrid->addWidget(m_rbTotal, 3, 4);
    m_rbTotalPct = makeCell(stagesBox);
    m_rbTotalPct->setFixedWidth(44);
    m_rbTotalPct->setToolTip(tr("Percent of 99.6 dB range"));
    stageGrid->addWidget(m_rbTotalPct, 3, 5);

    // Detector take-off gain sliders with their enable right beside them.
    QGroupBox *pdetBox = new QGroupBox(tr("Power detectors (PDET)"), page);
    QFormLayout *pdetGainForm = new QFormLayout(pdetBox);
    compactForm(pdetGainForm);
    auto pdetSliderRow = [&](QSlider **sl, int maxVal, int val, QLabel **rb, QWidget *parent) {
        QWidget *w = new QWidget(parent);
        QHBoxLayout *hl = new QHBoxLayout(w);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(4);
        *sl = new QSlider(Qt::Horizontal, w);
        (*sl)->setRange(0, maxVal);
        (*sl)->setValue(val);
        (*sl)->setMinimumWidth(80);
        (*sl)->setSingleStep(1);
        (*sl)->setPageStep(1);
        hl->addWidget(*sl, 1);
        *rb = new QLabel(QString::number(val), w);
        (*rb)->setFixedWidth(22);
        (*rb)->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        hl->addWidget(*rb);
        return w;
    };
    QWidget *pdet1GainRow = pdetSliderRow(
            &m_sPdet1Gain, 7, 7 - qBound(0, m_settings.m_pdet1Gain, 7), &m_rbPdet1Gain, pdetBox);
    QWidget *pdet2GainRow = pdetSliderRow(
            &m_sPdet2Gain, 7, qBound(0, m_settings.m_pdet2Gain, 7), &m_rbPdet2Gain, pdetBox);
    QWidget *pdet3GainRow = pdetSliderRow(
            &m_sPdet3Gain, 15, qBound(0, m_settings.m_pdet3Gain, 15), &m_rbPdet3Gain, pdetBox);

    m_cPdet1 = new ButtonSwitch(pdetBox);
    m_cPdet1->setText(tr("On"));
    m_cPdet1->setFixedHeight(21);
    m_cPdet1->setChecked(m_settings.m_pdet1Enable);
    m_cPdet1->setToolTip(tr("PDET1 enable (LNA)"));
    connect(m_cPdet1, &ButtonSwitch::toggled, this, [this](bool on) {
        m_settings.m_pdet1Enable = on;
        m_regEditHold.restart();
        m_settingsKeys.append("pdet1Enable");
        sendSettings();
    });

    m_cPdet3 = new ButtonSwitch(pdetBox);
    m_cPdet3->setText(tr("On"));
    m_cPdet3->setFixedHeight(21);
    m_cPdet3->setChecked(m_settings.m_pdet3Enable);
    m_cPdet3->setToolTip(tr("PDET3 enable (mixer)"));
    connect(m_cPdet3, &ButtonSwitch::toggled, this, [this](bool on) {
        m_settings.m_pdet3Enable = on;
        m_regEditHold.restart();
        m_settingsKeys.append("pdet3Enable");
        sendSettings();
    });

    QWidget *pdet1Row = new QWidget(pdetBox);
    QHBoxLayout *pdet1RowLayout = new QHBoxLayout(pdet1Row);
    pdet1RowLayout->setContentsMargins(0, 0, 0, 0);
    pdet1RowLayout->setSpacing(4);
    pdet1RowLayout->addWidget(m_cPdet1);
    pdet1RowLayout->addWidget(pdet1GainRow, 1);
    QWidget *pdet3Row = new QWidget(pdetBox);
    QHBoxLayout *pdet3RowLayout = new QHBoxLayout(pdet3Row);
    pdet3RowLayout->setContentsMargins(0, 0, 0, 0);
    pdet3RowLayout->setSpacing(4);
    pdet3RowLayout->addWidget(m_cPdet3);
    pdet3RowLayout->addWidget(pdet3GainRow, 1);

    pdetGainForm->addRow(tr("PDET1 backoff (raw)"), pdet1Row);
    pdetGainForm->addRow(tr("PDET2 trim (raw)"), pdet2GainRow);
    pdetGainForm->addRow(tr("PDET3 backoff (raw)"), pdet3Row);

    // ---- IF filter / FIR ----
    QGroupBox *filterBox = new QGroupBox(tr("Filters / IF"), page);
    QFormLayout *filterForm = new QFormLayout(filterBox);
    compactForm(filterForm);

    QWidget *firRow = new QWidget(filterBox);
    QHBoxLayout *firLayout = new QHBoxLayout(firRow);
    firLayout->setContentsMargins(0, 0, 0, 0);
    firLayout->setSpacing(4);
    m_firCombo = new QComboBox(firRow);
    m_firCombo->addItem(tr("Default DAB/FM"));
    m_firCombo->addItem(tr("Wide flat 2.4 MS/s"));
    m_firCombo->addItem(tr("Custom"));
    m_firCombo->setCurrentIndex(qBound(0, m_settings.m_firProfile, 2));
    m_firCombo->setToolTip(tr("IF FIR profile"));
    m_firEditButton = new QPushButton(tr("Edit..."), firRow);
    m_firEditButton->setToolTip(tr("Edit FIR taps"));
    m_rbFir = new QLabel(QStringLiteral("--"), firRow);
    m_rbFir->setFixedWidth(64);
    m_rbFir->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_rbFir->setToolTip(tr("Half-tap sum"));
    firLayout->addWidget(m_firCombo, 1);
    firLayout->addWidget(m_firEditButton);
    firLayout->addWidget(m_rbFir);
    filterForm->addRow(tr("IF FIR"), firRow);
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

    // ---- AGC thresholds ----
    QGroupBox *thresholdsBox = new QGroupBox(tr("AGC thresholds"), page);
    QFormLayout *thresholdsForm = new QFormLayout(thresholdsBox);
    compactForm(thresholdsForm);
    // ---- AGC clock ----
    QGroupBox *clockBox = new QGroupBox(tr("Clocks"), page);
    QFormLayout *clockForm = new QFormLayout(clockBox);
    compactForm(clockForm);

    auto thresholdRow = [&](QSlider **hiSlider, int hiVal, QLabel **hiRb,
                            QSlider **loSlider, int loVal, QLabel **loRb, QWidget *parent) {
        QWidget *rowWidget = new QWidget(parent);
        QHBoxLayout *hl = new QHBoxLayout(rowWidget);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(4);
        auto makeSlider = [&](QSlider **sl, int val) {
            *sl = new QSlider(Qt::Horizontal, rowWidget);
            (*sl)->setRange(0, 15);
            (*sl)->setValue(val);
            (*sl)->setMinimumWidth(80);
            (*sl)->setSingleStep(1);
            (*sl)->setPageStep(1);
            return *sl;
        };
        auto makeRb = [&](QLabel **rb, int val) {
            *rb = new QLabel(QString::number(val), rowWidget);
            (*rb)->setFixedWidth(18);
            (*rb)->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            return *rb;
        };
        hl->addWidget(new QLabel(tr("lo"), rowWidget));
        hl->addWidget(makeSlider(loSlider, loVal), 1);
        hl->addWidget(makeRb(loRb, loVal));
        hl->addSpacing(6);
        hl->addWidget(new QLabel(tr("hi"), rowWidget));
        hl->addWidget(makeSlider(hiSlider, hiVal), 1);
        hl->addWidget(makeRb(hiRb, hiVal));
        return rowWidget;
    };
    QWidget *lnaThresholdRow = thresholdRow(
            &m_sLnaVthHigh, m_settings.m_lnaVthHigh, &m_rbLnaVth,
            &m_sLnaVthLow, m_settings.m_lnaVthLow, &m_rbLnaVthLow, thresholdsBox);
    QWidget *mixThresholdRow = thresholdRow(
            &m_sMixVthHigh, m_settings.m_mixVthHigh, &m_rbMixVth,
            &m_sMixVthLow, m_settings.m_mixVthLow, &m_rbMixVthLow, thresholdsBox);
    thresholdsForm->addRow(tr("LNA"), lnaThresholdRow);
    thresholdsForm->addRow(tr("MIX"), mixThresholdRow);

    connect(m_sLnaVthHigh, &QSlider::valueChanged, this, [this](int v) {
        int hi = v;
        int lo = m_settings.m_lnaVthLow;
        if (hi <= lo) { if (hi > 0) lo = hi - 1; else { hi = 1; lo = 0; } }
        m_settings.m_lnaVthHigh = hi; m_settings.m_lnaVthLow = lo;
        { const QSignalBlocker b(m_sLnaVthHigh); m_sLnaVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sLnaVthLow); m_sLnaVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("lnaVthHigh"); m_settingsKeys.append("lnaVthLow");
        sendSettings(200);
    });
    connect(m_sLnaVthLow, &QSlider::valueChanged, this, [this](int v) {
        int lo = v;
        int hi = m_settings.m_lnaVthHigh;
        if (lo >= hi) { if (lo < 15) hi = lo + 1; else { hi = 15; lo = 14; } }
        m_settings.m_lnaVthHigh = hi; m_settings.m_lnaVthLow = lo;
        { const QSignalBlocker b(m_sLnaVthHigh); m_sLnaVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sLnaVthLow); m_sLnaVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("lnaVthHigh"); m_settingsKeys.append("lnaVthLow");
        sendSettings(200);
    });
    connect(m_sMixVthHigh, &QSlider::valueChanged, this, [this](int v) {
        int hi = v;
        int lo = m_settings.m_mixVthLow;
        if (hi <= lo) { if (hi > 0) lo = hi - 1; else { hi = 1; lo = 0; } }
        m_settings.m_mixVthHigh = hi; m_settings.m_mixVthLow = lo;
        { const QSignalBlocker b(m_sMixVthHigh); m_sMixVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sMixVthLow); m_sMixVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("mixVthHigh"); m_settingsKeys.append("mixVthLow");
        sendSettings(200);
    });
    connect(m_sMixVthLow, &QSlider::valueChanged, this, [this](int v) {
        int lo = v;
        int hi = m_settings.m_mixVthHigh;
        if (lo >= hi) { if (lo < 15) hi = lo + 1; else { hi = 15; lo = 14; } }
        m_settings.m_mixVthHigh = hi; m_settings.m_mixVthLow = lo;
        { const QSignalBlocker b(m_sMixVthHigh); m_sMixVthHigh->setValue(hi); }
        { const QSignalBlocker b(m_sMixVthLow); m_sMixVthLow->setValue(lo); }
        m_regEditHold.restart();
        m_settingsKeys.append("mixVthHigh"); m_settingsKeys.append("mixVthLow");
        sendSettings(200);
    });
    m_sLnaVthHigh->setToolTip(tr("LNA threshold high"));
    m_sLnaVthLow->setToolTip(tr("LNA threshold low"));
    m_sMixVthHigh->setToolTip(tr("Mixer threshold high"));
    m_sMixVthLow->setToolTip(tr("Mixer threshold low"));

    auto makeEnableButton = [&](ButtonSwitch **btn, bool on, const QString &text, const QString &tip) {
        *btn = new ButtonSwitch(page);
        (*btn)->setText(text);
        (*btn)->setFixedHeight(21);
        (*btn)->setChecked(on);
        (*btn)->setToolTip(tip);
        return *btn;
    };
    m_sPdet3Gain->setToolTip(tr("PDET3 mixer backoff (higher = earlier backoff)"));
    m_sPdet1Gain->setToolTip(tr("PDET1 LNA backoff: slider right = earlier backoff; number is the actual raw PDET1_GAIN (0..7)"));
    m_sPdet2Gain->setToolTip(tr("PDET2 narrowband trim (raw take-off, not monotonic)"));
    auto connectPdetSlider = [this](QSlider *sl, int RTLSDRSettings::*member, const char *key) {
        connect(sl, &QSlider::valueChanged, this, [this, member, key](int v) {
            m_settings.*member = v;
            m_regEditHold.restart();
            m_settingsKeys.append(key);
            sendSettings(200);
        });
    };
    connectPdetSlider(m_sPdet3Gain, &RTLSDRSettings::m_pdet3Gain, "pdet3Gain");
    // PDET1_GAIN is an inverted take-off field: lower raw value = earlier LNA backoff.
    // The slider is normalised so moving right always increases backoff.
    connect(m_sPdet1Gain, &QSlider::valueChanged, this, [this](int v) {
        m_settings.m_pdet1Gain = qBound(0, 7 - v, 7);
        m_regEditHold.restart();
        m_settingsKeys.append("pdet1Gain");
        sendSettings(200);
    });
    connectPdetSlider(m_sPdet2Gain, &RTLSDRSettings::m_pdet2Gain, "pdet2Gain");

    // ---- Shared AGC clock and detector timing ----
    QWidget *clockRow = new QWidget(clockBox);
    QHBoxLayout *clockLayout = new QHBoxLayout(clockRow);
    clockLayout->setContentsMargins(0, 0, 0, 0);
    clockLayout->setSpacing(6);
    m_comboAgcClock = new QComboBox(clockRow);
    m_comboAgcClock->addItem(tr("1 kHz"));
    m_comboAgcClock->addItem(tr("250 Hz"));
    m_comboAgcClock->addItem(tr("60 Hz (default)"));
    m_comboAgcClock->setCurrentIndex(qBound(0, m_settings.m_agcClock, (int) RTLSDRSettings::AGC_CLOCK_COUNT - 1));
    m_comboAgcClock->setToolTip(tr("AGC clock rate"));
    clockLayout->addWidget(m_comboAgcClock);
    m_rbAgcClock = new QLabel(QStringLiteral("--"), clockRow);
    m_rbAgcClock->setFixedWidth(48);
    m_rbAgcClock->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_rbAgcClock->setToolTip(tr("AGC clock"));
    clockLayout->addWidget(m_rbAgcClock);
    clockLayout->addStretch(1);
    clockForm->addRow(tr("Rate"), clockRow);
    connect(m_comboAgcClock, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_settings.m_agcClock = qBound(0, idx, (int) RTLSDRSettings::AGC_CLOCK_COUNT - 1);
        m_settingsKeys.append("agcClock");
        sendSettings();
    });
    ButtonSwitch *agcClkBtn = makeEnableButton(
            &m_cAgcClkEnb, true, tr("On"),
            tr("Always on (required for PLL lock)"));
    m_cAgcClkEnb->setEnabled(false);
    clockForm->addRow(tr("Clock enable"), agcClkBtn);
    QWidget *pdetClockRow = pdetSliderRow(
            &m_sPdetClock, 63, qBound(0, m_settings.m_pdetClock, 63), &m_rbPdetClock, clockBox);
    clockForm->addRow(tr("PDET clock"), pdetClockRow);
    connectPdetSlider(m_sPdetClock, &RTLSDRSettings::m_pdetClock, "pdetClock");
    m_sPdetClock->setToolTip(tr("Power detector timing"));
    ButtonSwitch *filterExtBtn = makeEnableButton(
            &m_cFilterExt, m_settings.m_filterExt, tr("On"),
            tr("IF filter extension"));
    connect(m_cFilterExt, &ButtonSwitch::toggled, this, [this](bool on) {
        m_settings.m_filterExt = on;
        m_regEditHold.restart();
        m_settingsKeys.append("filterExtEnable");
        sendSettings();
    });
    filterForm->addRow(tr("IF filter extension"), filterExtBtn);

    m_cRfFilt = new ButtonSwitch(filterBox);
    m_cRfFilt->setText(tr("Bypass"));
    m_cRfFilt->setFixedHeight(21);
    m_cRfFilt->setChecked(m_settings.m_rfFiltBypass);
    m_cRfFilt->setToolTip(tr("Bypass RF tracking filter"));
    connect(m_cRfFilt, &ButtonSwitch::toggled, this, [this](bool checked) {
        m_settings.m_rfFiltBypass = checked;
        m_settingsKeys.append("rfFiltBypass");
        sendSettings();
    });
    filterForm->addRow(tr("RF filter bypass"), m_cRfFilt);

    // ---- Page order: SAGC first, then gain controls, thresholds, PDET, clocks, filters ----
    pageLayout->addWidget(sagcBox);
    pageLayout->addWidget(stagesBox);
    pageLayout->addWidget(thresholdsBox);
    pageLayout->addWidget(pdetBox);
    pageLayout->addWidget(clockBox);
    pageLayout->addWidget(filterBox);
    pageLayout->addWidget(freqBox);
    pageLayout->addStretch(1);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::hide);
    dialogLayout->addWidget(buttons);
    dialog->resize(540, 680);
    m_advancedDialog = dialog;
}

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

    lay->activate();
    const int h = qMax(lay->sizeHint().height(), lay->minimumSize().height());
    host->setMinimumHeight(h);
    host->setMaximumHeight(h);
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


// Actual total gain of the three stages as currently applied on the chip: live hardware-AGC
// indices from R03 for stages in Auto, register indices for manual stages, and the VGA pin word
// or code actually in effect. Single source for the Gain total readout.
float RTLSDRGui::currentTotalGainDb(bool *approx) const
{
    if (!m_sampleSource) {
        if (approx) *approx = true;
        return 0.0f;
    }
    const int r05 = m_sampleSource->getReg05();
    const int r07 = m_sampleSource->getReg07();
    const int r0c = m_sampleSource->getReg0c();
    const int r3 = m_sampleSource->getReg03();
    const bool lnaAgc = (r05 >= 0) && ((r05 & 0x10) == 0);
    const bool mixAgc = (r07 >= 0) && ((r07 & 0x10) != 0);
    const int lnaIdx = r05 >= 0 ? (r05 & 0x0f) : (m_settings.m_lnaGain & 0x0f);
    const int mixIdx = r07 >= 0 ? (r07 & 0x0f) : (m_settings.m_mixGain & 0x0f);
    float lnaDb = s_lnaGainDb(qBound(0, lnaIdx, 15));
    float mixDb = s_mixGainDb(qBound(0, mixIdx, 15));
    bool approximate = false;
    const int r3Lna = m_sampleSource->getAgcR3LnaIndex();
    const int r3Mix = m_sampleSource->getAgcR3MixIndex();
    const int r3LnaTenths = m_sampleSource->getAgcR3LnaDbTenths();
    const int r3MixTenths = m_sampleSource->getAgcR3MixDbTenths();
    if (lnaAgc) {
        if (r3 >= 0 && r3Lna >= 0 && r3LnaTenths > -90000) lnaDb = r3LnaTenths / 10.0f;
        else approximate = true;
    }
    if (mixAgc) {
        if (r3 >= 0 && r3Mix >= 0 && r3MixTenths > -90000) mixDb = r3MixTenths / 10.0f;
        else approximate = true;
    }
    const bool vgaPin = (r0c >= 0) && ((r0c & 0x10) != 0);
    float vgaDb = 0.0f;
    if (!vgaPin) {
        const int vgaCodeIdx = qBound(0, r0c >= 0 ? (r0c & 0x0f) : (m_settings.m_vgaCode & 0x0f), 15);
        vgaDb = s_vgaGainDb[vgaCodeIdx];
    } else {
        int word = pinWordFromSettings(m_settings.m_rtlAgc);
        const int hiIdx = rtlAgcFieldIndex("if_agc_man_hi");
        const int loIdx = rtlAgcFieldIndex("if_agc_man_lo");
        if (hiIdx >= 0 && loIdx >= 0) {
            const int hi = m_sampleSource->getRtlAgcField(hiIdx);
            const int lo = m_sampleSource->getRtlAgcField(loIdx);
            if (hi >= 0 && lo >= 0) {
                word = ((hi & 0x3f) << 8) | (lo & 0xff);
                if (word & 0x2000) word -= 0x4000;
            }
        }
        if (m_settings.m_swAgc) {
            const int driven = m_sampleSource->getSwAgcDriven();
            if (driven >= kR82xxIfAgcRawMin) word = driven;
        }
        vgaDb = r82xxIfAgcRawToGainDb(word);
    }
    if (approx) *approx = approximate;
    return lnaDb + mixDb + vgaDb;
}

// SAGC: the device thread measures sample RMS and clipping and produces a floating-point
// reference gain output in dB. While active it follows the stage-ordered ladder (LNA first,
// then MIX, then VGA), so normal AGC/backoff moves above 49.6 dB reference act in the
// continuous VGA pin word with the front end at maximum. When off, the last applied stages
// are frozen as the manual setting. This slot only displays the output and verified word;
// it does not run the control loop.
void RTLSDRGui::updateSwAgcReadback()
{
    if (!m_rbSwAgc) return;
    if (!m_rawAccess) {
        // Stock librtlsdr has no register access: the software AGC is unavailable.
        m_rbSwAgc->setText(QStringLiteral("--"));
        return;
    }
    // "SAGC output" is the loop's floating-point gain request on the 0-100% ladder
    // (100% = 99.6 dB). This is the loop's intent, not the delivered stage total (that is the
    // "Gain total" row); a mismatch between the two is the
    // diagnostic that SAGC's intent is not being delivered (e.g. hardware AGC owns a stage).
    {
        const float outputDb = m_sampleSource->getSwAgcOutputDb();
        m_rbSwAgc->setText(outputDb >= 0.0f
            ? tr("%1 dB").arg(outputDb, 0, 'f', 2)
            : tr("--"));
    }
    const bool pinAgc = m_settings.m_swAgc;
    if (pinAgc) {
        const int driven = m_sampleSource->getSwAgcDriven();
        if (driven >= kR82xxIfAgcRawMin) {
            const float gainDb = r82xxIfAgcRawToGainDb(driven);
            if (m_rbVgaVal) m_rbVgaVal->setText(QString::number(driven));
            if (m_rbVgaDb) m_rbVgaDb->setText(QString::number(gainDb, 'f', 2) + QStringLiteral(" dB"));
            if (m_rbVgaPct) m_rbVgaPct->setText(QString::number(s_vgaPercent(driven)) + QStringLiteral("%"));
            if (m_dVgaCode) {
                const QSignalBlocker b(m_dVgaCode);
                m_dVgaCode->setRange(0, 100);
                m_dVgaCode->setValue(s_vgaPercent(driven));
            }
        }
    }
    m_softAgcClock.invalidate();
    m_softAgcStepClock.invalidate();
    m_softAgcFilterInit = false;
}

void RTLSDRGui::positionFreqError()
{
    if (!ui || !ui->freqError || !ui->freqUnits || !getContents()) {
        return;
    }

    QWidget *host = getContents();
    const int rightMargin = 2; // original verticalLayout right margin
    const int x = host->width() - ui->freqError->width() - rightMargin;
    const int y = ui->freqUnits->y() + (ui->freqUnits->height() - ui->freqError->height()) / 2;

    if (ui->freqError->pos() != QPoint(x, y)) {
        ui->freqError->move(x, y);
    }
}

bool RTLSDRGui::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == getContents()
            && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        QTimer::singleShot(0, this, [this]() { positionFreqError(); });
    }
    if (obj == m_levelMeter && event->type() == QEvent::MouseButtonRelease) {
        const QMouseEvent *mouseEvent = static_cast<const QMouseEvent*>(event);
        if ((mouseEvent->button() == Qt::LeftButton) && m_levelTable) {
            m_levelTable->setVisible(!m_levelTable->isVisible());
            m_levelTableClock.invalidate();
            fitWindowHeight();
            return true;
        }
    }

    return DeviceGUI::eventFilter(obj, event);
}

void RTLSDRGui::updateFreqErrorReadback()
{
    const int tenths = m_sampleSource
            ? m_sampleSource->getFreqErrorTenthsHz() : RTLSDRThread::kFreqErrorInvalid;
    QString errorText = QStringLiteral("--");
    if (tenths != RTLSDRThread::kFreqErrorInvalid) {
        const double hz = tenths / 10.0;
        errorText = QStringLiteral("%1%2 Hz")
                .arg(hz < 0.0 ? QStringLiteral("-") : QStringLiteral("+"))
                .arg(std::fabs(hz), 0, 'f', 1);
    }
    if (ui->freqError) {
        ui->freqError->setText(errorText);
    }
    if (m_rbFreqError) {
        m_rbFreqError->setText(errorText);
    }

    const int word = m_sampleSource
            ? m_sampleSource->getIfFreqRegWord() : RTLSDRThread::kIfFreqRegInvalid;
    const int rtlXtal = m_sampleSource ? m_sampleSource->getRtlXtalHz() : 0;
    if (m_rbIfNcoWord) {
        if (word == RTLSDRThread::kIfFreqRegInvalid) {
            m_rbIfNcoWord->setText(QStringLiteral("--"));
        } else {
            const quint32 u = (quint32) word & 0x3fffffU;
            m_rbIfNcoWord->setText(QStringLiteral("0x")
                    + QString::number(u, 16).toUpper().rightJustified(6, QLatin1Char('0')));
        }
    }
    if (m_fixFreqButton) {
        m_fixFreqButton->setEnabled(m_rawAccess
                && tenths != RTLSDRThread::kFreqErrorInvalid
                && word != RTLSDRThread::kIfFreqRegInvalid
                && rtlXtal > 0);
    }
    if (m_resetNcoButton) {
        m_resetNcoButton->setEnabled(m_rawAccess && word != RTLSDRThread::kIfFreqRegInvalid);
    }
}

void RTLSDRGui::updateRegisterReadback()
{
    updateFreqErrorReadback();
    const int r05 = m_sampleSource->getReg05();
    const int r06 = m_sampleSource->getReg06();
    const int r07 = m_sampleSource->getReg07();
    const int r0c = m_sampleSource->getReg0c();
    const int r0d = m_sampleSource->getReg0d();
    const int r0e = m_sampleSource->getReg0e();
    const int r0f = m_sampleSource->getReg0f();
    // Live hardware AGC gain decoded from R3 (RF_INDICATOR) by librtlsdr's
    // rtlsdr_r82xx_decode_gain(): R3[3:0] = LNA step index, R3[7:4] = mixer step index,
    // dB from the measured step tables. Preferred over the old probe estimate.
    const int r3 = m_sampleSource->getReg03();
    const int r3LnaIdx = m_sampleSource->getAgcR3LnaIndex();
    const int r3MixIdx = m_sampleSource->getAgcR3MixIndex();
    const int r3LnaTenths = m_sampleSource->getAgcR3LnaDbTenths();
    const int r3MixTenths = m_sampleSource->getAgcR3MixDbTenths();
    const bool r3LnaValid = (r3 >= 0) && (r3LnaIdx >= 0) && (r3LnaTenths > -90000);
    const bool r3MixValid = (r3 >= 0) && (r3MixIdx >= 0) && (r3MixTenths > -90000);

    // While the user is moving a control, and briefly after, the readback must not adopt chip
    // values into the controls: the chip can still hold an intermediate value from a message
    // sent a moment ago, and following it would drag sliders back or flip an AGC checkbox.
    // After the hold the chip is expected to match the controls; a mismatch then is a real
    // external change (API edit, preset, search) and is adopted as before.
    // While the auto-gain sweep is stepping through candidate gains, the chip registers hold
    // intermediate test values. Do not let those transient registers drive the controls.
    const bool deSweeping = m_deRequested || m_sampleSource->isDeRunning();
    const bool followChip = !deSweeping && (!m_regEditHold.isValid() || (m_regEditHold.elapsed() >= 600));
    // While SAGC owns the stages (or the tuner is in direct-sampling standby), the chip's
    // R05/R07/R0C values are loop/standby state, not the user's manual settings. Display them,
    // but do not adopt them into m_settings: the next unrelated GUI edit would send them back
    // as manual stage values and overwrite the user's settings / the SAGC target.
    const bool adoptChipStages = followChip && !m_settings.m_noModMode
            && !(m_settings.m_swAgc && !m_settings.m_agc);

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
        if (followChip && r05 != m_lastR05)
        {
            const bool knobDiff = m_dLnaGain && s_lnaPercent(idx) != m_dLnaGain->value();
            if (knobDiff || agc != m_cLnaMode->isChecked())
            {
                const QSignalBlocker b1(m_dLnaGain); const QSignalBlocker b2(m_cLnaMode);
                if (m_dLnaGain) m_dLnaGain->setValue(s_lnaPercent(idx));
                m_cLnaMode->setChecked(agc);
                frontEndChanged = true;
            }
            if (adoptChipStages) {
                m_settings.m_lnaGain = idx;
                m_settings.m_lnaGainMode = !agc;
            }
        }
        if (followChip) m_lastR05 = r05;
    }
    if (r07 >= 0)
    {
        const int idx = r07 & 0x0f;
        const bool agc = (r07 & 0x10) != 0;
        if (followChip && r07 != m_lastR07)
        {
            const bool knobDiff = m_dMixGain && s_mixPercent(idx) != m_dMixGain->value();
            if (knobDiff || agc != m_cMixMode->isChecked())
            {
                const QSignalBlocker b1(m_dMixGain); const QSignalBlocker b2(m_cMixMode);
                if (m_dMixGain) m_dMixGain->setValue(s_mixPercent(idx));
                m_cMixMode->setChecked(agc);
                frontEndChanged = true;
            }
            if (adoptChipStages) {
                m_settings.m_mixGain = idx;
                m_settings.m_mixGainMode = agc;
            }
        }
        if (followChip) m_lastR07 = r07;
    }
    if (r0c >= 0)
    {
        if (followChip && r0c != m_lastR0c && adoptChipStages)
        {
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
    if (m_dLnaGain) m_dLnaGain->setEnabled(m_rawAccess && !m_settings.m_swAgc);
    if (m_dMixGain) m_dMixGain->setEnabled(m_rawAccess && !m_settings.m_swAgc);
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
    // R06[7:6] PDET1/PDET3 enable and R0F/R15[1] CLK_AGC_ENB are readable in R00..R0F:
    // adopt the live chip bits when they change on their own, and show them in the readback.
    if (r06 >= 0)
    {
        const bool pdet1On = (r06 & 0x80) == 0;
        const bool pdet3On = (r06 & 0x40) != 0;
        if (followChip && r06 != m_lastR06)
        {
            if (m_cPdet1) { const QSignalBlocker b(m_cPdet1); m_cPdet1->setChecked(pdet1On); }
            if (m_cPdet3) { const QSignalBlocker b(m_cPdet3); m_cPdet3->setChecked(pdet3On); }
            m_settings.m_pdet1Enable = pdet1On;
            m_settings.m_pdet3Enable = pdet3On;
        }
        if (followChip) m_lastR06 = r06;
    }
    if (r0f >= 0)
    {
        const bool clkOn = (r0f & 0x02) == 0;
        if (followChip && r0f != m_lastR0f)
        {
            if (m_cAgcClkEnb) { const QSignalBlocker b(m_cAgcClkEnb); m_cAgcClkEnb->setChecked(clkOn); }
            m_settings.m_agcClockEnable = clkOn;
        }
        if (followChip) m_lastR0f = r0f;
    }
    // R1C..R1E are write-only above the readable block: the controls show the settings last
    // written (also when changed through the Web API).
    if (m_sPdet3Gain) { const QSignalBlocker b(m_sPdet3Gain); m_sPdet3Gain->setValue(qBound(0, m_settings.m_pdet3Gain, 15)); }
    if (m_sPdet1Gain) { const QSignalBlocker b(m_sPdet1Gain); m_sPdet1Gain->setValue(7 - qBound(0, m_settings.m_pdet1Gain, 7)); }
    if (m_sPdet2Gain) { const QSignalBlocker b(m_sPdet2Gain); m_sPdet2Gain->setValue(qBound(0, m_settings.m_pdet2Gain, 7)); }
    if (m_sPdetClock) { const QSignalBlocker b(m_sPdetClock); m_sPdetClock->setValue(qBound(0, m_settings.m_pdetClock, 63)); }
    if (m_cFilterExt) { const QSignalBlocker b(m_cFilterExt); m_cFilterExt->setChecked(m_settings.m_filterExt); }
    if (m_rbPdet3Gain) m_rbPdet3Gain->setText(QString::number(qBound(0, m_settings.m_pdet3Gain, 15)));
    if (m_rbPdet1Gain) m_rbPdet1Gain->setText(QString::number(qBound(0, m_settings.m_pdet1Gain, 7)));
    if (m_rbPdet2Gain) m_rbPdet2Gain->setText(QString::number(qBound(0, m_settings.m_pdet2Gain, 7)));
    if (m_rbPdetClock) m_rbPdetClock->setText(QString::number(qBound(0, m_settings.m_pdetClock, 63)));
    if (m_rbPdetBits)
    {
        if (r06 < 0 || r0f < 0)
        {
            m_rbPdetBits->setText(tr("PDET readback: unavailable"));
        }
        else
        {
            const bool pdet1On = (r06 & 0x80) == 0;
            const bool pdet3On = (r06 & 0x40) != 0;
            const bool clkOn = (r0f & 0x02) == 0;
            m_rbPdetBits->setText(tr("PDET readback: PDET1 %1 - PDET3 %2 - AGC clock %3")
                    .arg(pdet1On ? tr("on") : tr("off"),
                         pdet3On ? tr("on") : tr("off"),
                         clkOn ? tr("running") : tr("stopped")));
            m_rbPdetBits->setToolTip(tr("PDET and AGC clock state"));
        }
    }
    if (m_rbAgcReadback)
    {
        const bool lnaAuto = (r05 >= 0) && ((r05 & 0x10) == 0);
        const bool mixAuto = (r07 >= 0) && ((r07 & 0x10) != 0);
        QString lnaText;
        QString mixText;
        if (!lnaAuto) lnaText = tr("LNA manual");
        else if (r3LnaValid) lnaText = tr("LNA %1 = %2 dB").arg(r3LnaIdx).arg(r3LnaTenths / 10.0f, 0, 'f', 1);
        else lnaText = tr("LNA --");
        if (!mixAuto) mixText = tr("MIX manual");
        else if (r3MixValid) mixText = tr("MIX %1 = %2 dB").arg(r3MixIdx).arg(r3MixTenths / 10.0f, 0, 'f', 1);
        else mixText = tr("MIX --");
        m_rbAgcReadback->setText(tr("AGC readback: %1 - %2").arg(lnaText, mixText));
        if (r3 >= 0 && r3LnaValid && r3MixValid)
        {
            m_rbAgcReadback->setToolTip(tr("R03 AGC gain readback"));
        }
        else
        {
            m_rbAgcReadback->setToolTip(tr("R03 readback unavailable"));
        }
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
            if (m_rbTotalPct) m_rbTotalPct->setText(QStringLiteral("--"));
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
            const QSignalBlocker b1(m_dLnaGain);  const QSignalBlocker b2(m_dMixGain);
            const QSignalBlocker b3(m_dVgaCode);  const QSignalBlocker b4(m_cLnaMode);
            const QSignalBlocker b5(m_cMixMode);

            m_settings.m_lnaGain = resLna;
            m_settings.m_lnaGainMode = true;
            m_settings.m_mixGain = resMix;
            m_settings.m_mixGainMode = false;

            if (m_dLnaGain) m_dLnaGain->setValue(s_lnaPercent(resLna));
            if (m_dMixGain) m_dMixGain->setValue(s_mixPercent(resMix));
            m_cLnaMode->setChecked(false);
            m_cMixMode->setChecked(false);

            m_settingsKeys.append("lnaGain");
            m_settingsKeys.append("lnaGainMode");
            m_settingsKeys.append("mixGain");
            m_settingsKeys.append("mixGainMode");

            m_settings.m_vgaCode = resVga;
            if (m_dVgaCode) m_dVgaCode->setValue(s_vgaPercent(resVga));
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
    const int probeLnaTenths = m_sampleSource ? m_sampleSource->getAgcProbeLnaDbTenths() : -99999;
    const int probeMixTenths = m_sampleSource ? m_sampleSource->getAgcProbeMixDbTenths() : -99999;
    const bool probeLnaValid = probeLnaTenths > -90000;
    const bool probeMixValid = probeMixTenths > -90000;
    auto setStageReadback = [](QLabel *val, QLabel *db, QLabel *pct,
                               const QString &v, const QString &d, const QString &p) {
        if (val) val->setText(v);
        if (db) db->setText(d);
        if (pct) pct->setText(p);
    };

    if (r05 >= 0) {
        const int idx = r05 & 0x0f;
        const int pct = s_lnaPercent(idx);
        if (lnaAgc) {
            if (r3LnaValid) {
                const int r3Idx = qBound(0, r3LnaIdx, 15);
                if (followChip && m_dLnaGain) {
                    const QSignalBlocker b(m_dLnaGain);
                    m_dLnaGain->setValue(s_lnaPercent(r3Idx));
                }
                setStageReadback(m_rbLnaVal, m_rbLnaDb, m_rbLnaPct,
                    QStringLiteral("AGC %1").arg(r3Idx),
                    QString::number(r3LnaTenths / 10.0f, 'f', 1) + QStringLiteral(" dB"),
                    QString::number(s_lnaPercent(r3Idx)) + QStringLiteral("%"));
            } else if (probeLnaValid) {
                const float db = probeLnaTenths / 10.0f;
                int bestIdx = 0;
                float bestDist = 1e9f;
                for (int i = 0; i <= 15; i++) {
                    const float d = std::fabs(s_lnaGainDb(i) - db);
                    if (d < bestDist) { bestDist = d; bestIdx = i; }
                }
                const int agcPct = s_lnaPercent(bestIdx);
                setStageReadback(m_rbLnaVal, m_rbLnaDb, m_rbLnaPct,
                    QStringLiteral("AGC"),
                    QString::number(db, 'f', 1) + QStringLiteral(" dB"),
                    QString::number(agcPct) + QStringLiteral("%"));
            } else {
                setStageReadback(m_rbLnaVal, m_rbLnaDb, m_rbLnaPct,
                    QString::number(idx), QStringLiteral("AGC"), QStringLiteral("--"));
            }
        } else {
            setStageReadback(m_rbLnaVal, m_rbLnaDb, m_rbLnaPct,
                QString::number(idx),
                QString::number(s_lnaGainDb(idx), 'f', 1) + QStringLiteral(" dB"),
                QString::number(pct) + QStringLiteral("%"));
        }
    }
    if (r07 >= 0) {
        const int idx = r07 & 0x0f;
        const int pct = s_mixPercent(idx);
        if (mixAgc) {
            if (r3MixValid) {
                const int r3Idx = qBound(0, r3MixIdx, 15);
                if (followChip && m_dMixGain) {
                    const QSignalBlocker b(m_dMixGain);
                    m_dMixGain->setValue(s_mixPercent(r3Idx));
                }
                setStageReadback(m_rbMixVal, m_rbMixDb, m_rbMixPct,
                    QStringLiteral("AGC %1").arg(r3Idx),
                    QString::number(r3MixTenths / 10.0f, 'f', 1) + QStringLiteral(" dB"),
                    QString::number(s_mixPercent(r3Idx)) + QStringLiteral("%"));
            } else if (probeMixValid) {
                const float db = probeMixTenths / 10.0f;
                int bestIdx = 0;
                float bestDist = 1e9f;
                for (int i = 0; i <= 14; i++) {
                    const float d = std::fabs(s_mixGainDb(i) - db);
                    if (d < bestDist) { bestDist = d; bestIdx = i; }
                }
                const int agcPct = s_mixPercent(bestIdx);
                setStageReadback(m_rbMixVal, m_rbMixDb, m_rbMixPct,
                    QStringLiteral("AGC"),
                    QString::number(db, 'f', 1) + QStringLiteral(" dB"),
                    QString::number(agcPct) + QStringLiteral("%"));
            } else {
                setStageReadback(m_rbMixVal, m_rbMixDb, m_rbMixPct,
                    QString::number(idx), QStringLiteral("AGC"), QStringLiteral("--"));
            }
        } else {
            setStageReadback(m_rbMixVal, m_rbMixDb, m_rbMixPct,
                QString::number(idx),
                QString::number(s_mixGainDb(idx), 'f', 1) + QStringLiteral(" dB"),
                QString::number(pct) + QStringLiteral("%"));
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
        if (followChip && m_dVgaCode) {
            const QSignalBlocker b(m_dVgaCode);
            m_dVgaCode->setRange(0, 100);
            m_dVgaCode->setValue(s_vgaPercent(word));
        }
        setStageReadback(m_rbVgaVal, m_rbVgaDb, m_rbVgaPct,
            QString::number(word),
            QString::number(r82xxIfAgcRawToGainDb(word), 'f', 2) + QStringLiteral(" dB"),
            QString::number(s_vgaPercent(word)) + QStringLiteral("%"));
        if (m_dVgaCode) m_dVgaCode->setEnabled(m_rawAccess && !m_settings.m_swAgc);
    }

    if (m_rbTotal && !deRunning) {
        if (!m_rawAccess) {
            m_rbTotal->setText(tr("%1 dB (stock)").arg(m_settings.m_gain / 10.0f, 0, 'f', 1));
            if (m_rbTotalPct) m_rbTotalPct->setText(QStringLiteral("--"));
        } else {
            bool approximate = false;
            const float totalDb = currentTotalGainDb(&approximate);
            m_rbTotal->setText(tr("%1%2 dB").arg(approximate ? QStringLiteral("~") : QString())
                                           .arg(totalDb, 0, 'f', 2));
            if (m_rbTotalPct) {
                const int pct = qBound(0, (int) std::lround(qMax(0.0f, totalDb) * 100.0f / 99.6f), 100);
                m_rbTotalPct->setText(QString::number(pct) + QStringLiteral("%"));
            }
        }
    }
    if (r0d >= 0) {
        m_rbLnaVth->setText(QString::number((r0d >> 4) & 0x0f));
        m_rbLnaVthLow->setText(QString::number(r0d & 0x0f));
    }
    if (r0e >= 0) {
        m_rbMixVth->setText(QString::number((r0e >> 4) & 0x0f));
        m_rbMixVthLow->setText(QString::number(r0e & 0x0f));
    }
    if (m_comboAgcClock) {
        const int agcClock = qBound(0, m_settings.m_agcClock, (int) RTLSDRSettings::AGC_CLOCK_COUNT - 1);
        const QSignalBlocker b(m_comboAgcClock);
        m_comboAgcClock->setCurrentIndex(agcClock);
        m_comboAgcClock->setEnabled(m_rawAccess);
        if (m_rbAgcClock) {
            if (agcClock == RTLSDRSettings::AGC_CLOCK_1KHZ) m_rbAgcClock->setText(tr("1 kHz"));
            else if (agcClock == RTLSDRSettings::AGC_CLOCK_250HZ) m_rbAgcClock->setText(tr("250 Hz"));
            else m_rbAgcClock->setText(tr("60 Hz"));
        }
    }
    if (m_rbIfBw) {
        const int bw = m_sampleSource->getIfBandwidthHz();
        const QString text = bw > 0
                ? (bw >= 1000000 ? tr("%1 MHz").arg(bw / 1e6, 0, 'f', 2)
                                 : tr("%1 kHz").arg(bw / 1000))
                : QStringLiteral("--");
        if (m_rbIfBw->text() != text) {
            m_rbIfBw->setText(text);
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
        m_cSwAgc->setChecked(m_rawAccess && m_settings.m_swAgc);
        m_cSwAgc->setEnabled(m_rawAccess);
    }
    if (m_sSwAgcTarget) {
        const int tenths = qBound(-600, m_settings.m_swAgcTargetTenths, 0);
        const QSignalBlocker b(m_sSwAgcTarget);
        m_sSwAgcTarget->setValue(tenths);
        m_sSwAgcTarget->setEnabled(m_rawAccess);
        if (m_sSwAgcTargetBox) {
            const QSignalBlocker bb(m_sSwAgcTargetBox);
            m_sSwAgcTargetBox->setValue(tenths / 10.0);
            m_sSwAgcTargetBox->setEnabled(m_rawAccess);
        }
    }
    if (m_comboSwAgcProfile) {
        rtlSdrFillProfileCombo(m_comboSwAgcProfile, m_settings);
        m_comboSwAgcProfile->setEnabled(m_rawAccess);
        if (m_swAgcEditButton) m_swAgcEditButton->setEnabled(m_rawAccess);
    }
    if (m_comboGainDistribution) {
        const QSignalBlocker b(m_comboGainDistribution);
        m_comboGainDistribution->setCurrentIndex(qBound((int) RTL_SDR_GAIN_DIST_AUTO,
                m_settings.m_gainDistribution, (int) RTL_SDR_GAIN_DIST_COUNT - 1));
        m_comboGainDistribution->setEnabled(m_rawAccess);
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
