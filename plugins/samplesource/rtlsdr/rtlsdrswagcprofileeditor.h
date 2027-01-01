#ifndef RTLSDRSWAGCPROFILEEDITOR_H
#define RTLSDRSWAGCPROFILEEDITOR_H

#include <QWidget>
#include <QDialog>
#include <QComboBox>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QCheckBox>
#include <QPushButton>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QFileDialog>
#include <QFile>
#include <QTextStream>
#include <QPainter>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QFrame>
#include <algorithm>
#include <cmath>
#include <functional>

#include "rtlsdrswagcprofile.h"

// One labelled parameter row: label + horizontal slider + editable numeric box.
// Slider and spin box both drive the same value; typing in the box works normally
// (keyboard tracking is off so a partially typed number is not applied until Enter/focus out).
class SwAgcSliderRow : public QWidget
{
public:
    enum Scale
    {
        LinearScale,
        LogScale
    };

    // The spin box keeps the full backend-safe range (min..max); the slider can cover a
    // tighter operational range (sliderMin..sliderMax) and optionally map it logarithmically.
    // A zero spin value occupies slider position 0 when min <= 0 in LogScale mode.
    SwAgcSliderRow(const QString &label, double min, double max, int decimals,
                   double step, const QString &suffix, const QString &tip,
                   std::function<void()> onChange, QWidget *parent = nullptr,
                   Scale scale = LinearScale,
                   double sliderMin = 0.0, double sliderMax = 0.0)
        : QWidget(parent),
          m_min(min),
          m_max(max),
          m_scale(scale),
          m_sliderMin(sliderMax > sliderMin ? sliderMin : min),
          m_sliderMax(sliderMax > sliderMin ? sliderMax : max),
          m_onChange(std::move(onChange))
    {
        QHBoxLayout *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 1, 0, 1);
        layout->setSpacing(6);

        m_label = new QLabel(label, this);
        m_label->setMinimumWidth(340);
        m_label->setToolTip(tip);
        layout->addWidget(m_label);

        m_slider = new QSlider(Qt::Horizontal, this);
        m_slider->setRange(0, 1000);
        m_slider->setSingleStep(1);
        m_slider->setPageStep(50);
        m_slider->setToolTip(tip);
        layout->addWidget(m_slider, 1);

        m_spin = new QDoubleSpinBox(this);
        m_spin->setRange(min, max);
        m_spin->setDecimals(decimals);
        m_spin->setSingleStep(step);
        m_spin->setSuffix(suffix);
        m_spin->setToolTip(tip);
        m_spin->setKeyboardTracking(false);
        m_spin->setReadOnly(false);
        m_spin->setFocusPolicy(Qt::StrongFocus);
        m_spin->setMinimumWidth(112);
        m_spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        layout->addWidget(m_spin);

        connect(m_slider, &QSlider::valueChanged, this, [this](int pos) {
            if (m_updating) return;
            m_updating = true;
            const double v = sliderValue(pos);
            const QSignalBlocker b(m_spin);
            m_spin->setValue(v);
            m_updating = false;
            if (m_onChange) m_onChange();
        });
        connect(m_spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updating) return;
            m_updating = true;
            const QSignalBlocker b(m_slider);
            m_slider->setValue(sliderPos(v));
            m_updating = false;
            if (m_onChange) m_onChange();
        });
    }

    double value() const { return m_spin->value(); }
    void setValue(double v)
    {
        m_updating = true;
        const QSignalBlocker bs(m_spin);
        const QSignalBlocker bl(m_slider);
        m_spin->setValue(v);
        m_slider->setValue(sliderPos(v));
        m_updating = false;
    }
    void setRowEnabled(bool on) { setEnabled(on); }
    void setLabelAndTip(const QString &label, const QString &tip)
    {
        if (m_label) {
            m_label->setText(label);
            m_label->setToolTip(tip);
        }
        if (m_slider) m_slider->setToolTip(tip);
        if (m_spin) m_spin->setToolTip(tip);
    }

private:
    bool hasZeroSlot() const
    {
        return (m_scale == LogScale) && (m_min <= 0.0) && (m_sliderMin > 0.0);
    }

    int sliderPos(double v) const
    {
        if (m_sliderMax <= m_sliderMin) return 0;

        if (m_scale == LogScale)
        {
            const int base = hasZeroSlot() ? 1 : 0;

            if ((base == 1) && (v <= 0.0)) {
                return 0;
            }
            if (v <= m_sliderMin) {
                return base;
            }
            if (v >= m_sliderMax) {
                return 1000;
            }

            const double t = std::log(v / m_sliderMin) / std::log(m_sliderMax / m_sliderMin);
            return qBound(0, base + (int) std::lround(t * (1000 - base)), 1000);
        }

        const double t = (v - m_sliderMin) / (m_sliderMax - m_sliderMin);
        return qBound(0, (int) std::lround(t * 1000.0), 1000);
    }

    double sliderValue(int pos) const
    {
        if (m_sliderMax <= m_sliderMin) return m_sliderMin;

        if (m_scale == LogScale)
        {
            const int base = hasZeroSlot() ? 1 : 0;

            if ((base == 1) && (pos <= 0)) {
                return 0.0;
            }

            const double t = (double) (qBound(base, pos, 1000) - base) / (double) (1000 - base);
            return m_sliderMin * std::pow(m_sliderMax / m_sliderMin, t);
        }

        const double t = (double) qBound(0, pos, 1000) / 1000.0;
        return m_sliderMin + (m_sliderMax - m_sliderMin) * t;
    }

    double m_min = 0.0;
    double m_max = 1.0;
    Scale m_scale = LinearScale;
    double m_sliderMin = 0.0;
    double m_sliderMax = 1.0;
    bool m_updating = false;
    QLabel *m_label = nullptr;
    QSlider *m_slider = nullptr;
    QDoubleSpinBox *m_spin = nullptr;
    std::function<void()> m_onChange;
};

// Profile behavior diagram: shows the sensor thresholds and the gain response the profile produces.
// Peak mode: threshold zones (rise/hold/cut), rise step vs gap below lowest acceptable peak, and
// immediate proportional cut vs peak above highest acceptable peak.
// RMS mode: target/deadband zones, rise/fall step vs RMS error, and clip-event cut.
class SwAgcProfileDiagram : public QWidget
{
public:
    explicit SwAgcProfileDiagram(std::function<RtlSdrSwAgcCustomProfile()> getProfile,
                                 QWidget *parent = nullptr)
        : QWidget(parent), m_getProfile(std::move(getProfile))
    {
        setMinimumHeight(450);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void refresh() { update(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter g(this);
        g.setRenderHint(QPainter::Antialiasing, true);
        const int w = width();
        const int h = height();
        const QColor bg(24, 26, 30);
        const QColor panel(31, 34, 40);
        const QColor grid(62, 68, 78);
        const QColor text(225, 229, 235);
        const QColor dim(165, 172, 183);
        const QColor riseCol(115, 220, 135);
        const QColor cutCol(255, 110, 100);
        const QColor markCol(255, 208, 95);
        g.fillRect(QRect(0, 0, w, h), bg);
        const RtlSdrSwAgcCustomProfile p = m_getProfile ? m_getProfile() : RtlSdrSwAgcCustomProfile();
        const bool peak = p.mode == RtlSdrSwAgcCustomProfile::SENSOR_PEAK;
        const bool adsb = p.mode == RtlSdrSwAgcCustomProfile::SENSOR_ADSB;

        const int ml = 62;
        const int mr = 18;
        const int barTop = 38;
        const int barH = 30;
        const QRectF bar(ml, barTop, w - ml - mr, barH);
        auto xDb = [&](double db) {
            const double t = qBound(-60.0, db, 0.0) + 60.0;
            return bar.left() + t / 60.0 * bar.width();
        };
        g.setFont(QFont(QStringLiteral("Sans"), 10, QFont::Bold));
        g.setPen(text);
        g.drawText(QRectF(ml, 4, bar.width(), 22), Qt::AlignLeft | Qt::AlignVCenter,
                   peak ? QStringLiteral("Peak sensor behavior - thresholds and gain response")
                        : (adsb ? QStringLiteral("ADS-B pulse RSSI behavior - target, deadband and gain response")
                                : QStringLiteral("RMS sensor behavior - target, deadband and gain response")));

        const double low = peak ? qBound(-60.0, p.targetPeakDb, 0.0)
                                : qBound(-60.0, p.rmsTargetDb - p.deadbandDb, 0.0);
        const double high = peak ? qBound(-60.0, p.peakGuardDb, 0.0)
                                 : qBound(-60.0, p.rmsTargetDb + p.deadbandDb, 0.0);

        // Threshold bar.
        g.fillRect(bar, QColor(45, 49, 57));
        const double xl = xDb(low);
        const double xh = xDb(high);
        if (xl > bar.left()) g.fillRect(QRectF(bar.left(), bar.top(), xl - bar.left(), bar.height()), QColor(38, 92, 55));
        if (xh > xl) g.fillRect(QRectF(xl, bar.top(), xh - xl, bar.height()), QColor(105, 86, 32));
        if (bar.right() > xh) g.fillRect(QRectF(xh, bar.top(), bar.right() - xh, bar.height()), QColor(122, 45, 45));
        g.setPen(QPen(QColor(145, 152, 164), 1));
        g.drawRect(bar);

        g.setFont(QFont(QStringLiteral("Sans"), 9, QFont::Bold));
        auto zoneText = [&](double a, double b, const QString &s) {
            if (b - a < 84) return;
            g.setPen(text);
            g.drawText(QRectF(a, bar.top(), b - a, bar.height()), Qt::AlignCenter, s);
        };
        zoneText(bar.left(), xl, QStringLiteral("GAIN RISES"));
        zoneText(xl, xh, peak ? QStringLiteral("GAIN HOLDS") : QStringLiteral("DEADBAND"));
        zoneText(xh, bar.right(), peak ? QStringLiteral("GAIN CUT") : QStringLiteral("GAIN FALLS"));

        const double mid = bar.left() + bar.width() * 0.5;
        const double halfW = bar.width() * 0.5 - 10.0;
        const double labelY = barTop + barH + 4.0;
        g.setFont(QFont(QStringLiteral("Sans"), 9));
        if (peak) {
            const double post = qBound(-60.0, p.peakGuardDb - p.clipBackoffDb, 0.0);
            const double xp = xDb(post);
            g.setPen(QPen(markCol, 1, Qt::DashLine));
            g.drawLine(QPointF(xp, bar.top() - 3), QPointF(xp, bar.bottom() + 3));
            g.setPen(riseCol);
            g.drawText(QRectF(bar.left(), labelY, halfW, 18), Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("Lowest acceptable: %1 dBFS").arg(p.targetPeakDb, 0, 'f', 2));
            g.setPen(cutCol);
            g.drawText(QRectF(mid + 10.0, labelY, halfW, 18), Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("Highest acceptable: %1 dBFS").arg(p.peakGuardDb, 0, 'f', 2));
            g.setPen(dim);
            g.drawText(QRectF(ml, labelY + 22.0, bar.width(), 20), Qt::AlignCenter,
                QStringLiteral("Cut trigger: any clip or peak >= %1 dBFS  |  margin %2 dB -> post-cut %3 dBFS")
                    .arg(p.peakGuardDb, 0, 'f', 2).arg(p.clipBackoffDb, 0, 'f', 2).arg(post, 0, 'f', 2));
        } else if (adsb) {
            g.setPen(riseCol);
            g.drawText(QRectF(bar.left(), labelY, halfW, 18), Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("Lowest acceptable RSSI: %1 dB").arg(p.rmsTargetDb - p.deadbandDb, 0, 'f', 2));
            g.setPen(cutCol);
            g.drawText(QRectF(mid + 10.0, labelY, halfW, 18), Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("Highest acceptable RSSI: %1 dB").arg(p.rmsTargetDb + p.deadbandDb, 0, 'f', 2));
            g.setPen(dim);
            g.drawText(QRectF(ml, labelY + 22.0, bar.width(), 20), Qt::AlignCenter,
                QStringLiteral("ADS-B pulse RSSI target %1 dB, deadband +/-%2 dB  |  clip > %3% cuts %4 dB per event")
                    .arg(p.rmsTargetDb, 0, 'f', 2).arg(p.deadbandDb, 0, 'f', 2)
                    .arg(p.clipThresholdPct, 0, 'f', 2).arg(p.clipBackoffDb, 0, 'f', 2));
        } else {
            g.setPen(riseCol);
            g.drawText(QRectF(bar.left(), labelY, halfW, 18), Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("Lowest acceptable RMS: %1 dBFS").arg(p.rmsTargetDb - p.deadbandDb, 0, 'f', 2));
            g.setPen(cutCol);
            g.drawText(QRectF(mid + 10.0, labelY, halfW, 18), Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("Highest acceptable RMS: %1 dBFS").arg(p.rmsTargetDb + p.deadbandDb, 0, 'f', 2));
            g.setPen(dim);
            g.drawText(QRectF(ml, labelY + 22.0, bar.width(), 20), Qt::AlignCenter,
                QStringLiteral("RMS target %1 dBFS, deadband +/-%2 dB  |  clip > %3% cuts %4 dB/s")
                    .arg(p.rmsTargetDb, 0, 'f', 2).arg(p.deadbandDb, 0, 'f', 2)
                    .arg(p.clipThresholdPct, 0, 'f', 2).arg(p.clipBackoffDb * 50.0, 0, 'f', 2));
        }

        // Two response panels.
        const int panelTop = 126;
        const int panelBottom = h - 50;
        const int gap = 20;
        const int panelW = (w - ml - mr - gap) / 2;
        const QRectF leftPanel(ml, panelTop, panelW, panelBottom - panelTop);
        const QRectF rightPanel(ml + panelW + gap, panelTop, panelW, panelBottom - panelTop);
        auto drawPanelFrame = [&](const QRectF &r, const QString &title) {
            g.setPen(QPen(grid, 1));
            g.setBrush(panel);
            g.drawRoundedRect(r, 3, 3);
            g.setBrush(Qt::NoBrush);
            g.setPen(text);
            g.setFont(QFont(QStringLiteral("Sans"), 9, QFont::Bold));
            g.drawText(QRectF(r.left() + 10, r.top() + 5, r.width() - 20, 20),
                       Qt::AlignLeft | Qt::AlignVCenter, title);
        };
        auto fmtTick = [](double v, double range) {
            const int dec = range < 0.2 ? 3 : (range < 2.0 ? 2 : 1);
            return QString::number(v, 'f', dec);
        };
        auto drawTicksAndAxes = [&](const QRectF &gr, double xMax, double yMax,
                                    const QString &xTitle, const QString &foot) {
            const int xDiv = 4;
            const int yDiv = 4;
            g.setFont(QFont(QStringLiteral("Sans"), 8));
            for (int i = 0; i <= xDiv; ++i) {
                const double v = xMax * i / (double) xDiv;
                const double x = gr.left() + gr.width() * i / (double) xDiv;
                g.setPen(QPen(grid, 1, Qt::DotLine));
                g.drawLine(QPointF(x, gr.top()), QPointF(x, gr.bottom()));
                g.setPen(dim);
                g.drawText(QRectF(x - 22, gr.bottom() + 4, 44, 15), Qt::AlignCenter,
                           QString::number(v, 'f', xMax < 1.0 ? 2 : (xMax < 10.0 ? 1 : 0)));
            }
            for (int i = 0; i <= yDiv; ++i) {
                const double v = yMax * i / (double) yDiv;
                const double y = gr.bottom() - gr.height() * i / (double) yDiv;
                g.setPen(QPen(grid, 1, Qt::DotLine));
                g.drawLine(QPointF(gr.left(), y), QPointF(gr.right(), y));
                g.setPen(dim);
                g.drawText(QRectF(gr.left() - 46, y - 8, 40, 16), Qt::AlignRight | Qt::AlignVCenter,
                           fmtTick(v, yMax));
            }
            g.setPen(QPen(QColor(145, 152, 164), 1));
            g.drawLine(gr.bottomLeft(), gr.bottomRight());
            g.drawLine(gr.bottomLeft(), gr.topLeft());
            g.setPen(dim);
            g.setFont(QFont(QStringLiteral("Sans"), 8));
            g.drawText(QRectF(gr.left(), gr.bottom() + 20, gr.width(), 15), Qt::AlignCenter, xTitle);
            g.setPen(text);
            g.setFont(QFont(QStringLiteral("Sans"), 9));
            g.drawText(QRectF(gr.left() - 46, gr.bottom() + 38, gr.width() + 46, 17),
                       Qt::AlignCenter, foot);
        };

        // Left panel: rise response vs gap below low.
        drawPanelFrame(leftPanel, peak ? QStringLiteral("Gain rise per second below lowest acceptable")
                                       : (adsb ? QStringLiteral("Gain rise per second below RSSI target")
                                               : QStringLiteral("Gain rise per second below RMS target")));
        const QRectF lg(leftPanel.left() + 54, leftPanel.top() + 32,
                        leftPanel.width() - 68, leftPanel.height() - 32 - 58);
        const double xMaxRise = 20.0;
        const double coeffRise = peak ? p.riseGain : (1.0 - std::exp(-20.0 / std::max(1.0, p.releaseTauMs)));
        const double capRise = (peak ? p.maxRiseStepDb : p.maxStepDb) * 50.0;
        const double yMaxRise = std::max(0.1, std::max(capRise, xMaxRise * coeffRise * 50.0) * 1.1);
        auto lx = [&](double v) { return lg.left() + v / xMaxRise * lg.width(); };
        auto ly = [&](double v) { return lg.bottom() - v / yMaxRise * lg.height(); };
        const QString leftFoot = peak
            ? QStringLiteral("gap time constant %1; max %2 dB/s")
                  .arg(p.riseGain > 1.0e-9 ? QStringLiteral("%1 ms").arg(20.0 / p.riseGain, 0, 'f', 1)
                                           : QStringLiteral("never"))
                  .arg(p.maxRiseStepDb * 50.0, 0, 'f', 2)
            : QStringLiteral("release %1 ms, max %2 dB/s")
                  .arg(p.releaseTauMs, 0, 'f', 1).arg(p.maxStepDb * 50.0, 0, 'f', 2);
        drawTicksAndAxes(lg, xMaxRise, yMaxRise,
            peak ? QStringLiteral("dB below lowest acceptable peak")
                 : (adsb ? QStringLiteral("dB below RSSI target") : QStringLiteral("dB below RMS target")),
            leftFoot);
        QPointF prev;
        bool hasPrev = false;
        for (int i = 0; i <= 160; ++i) {
            const double gapDb = xMaxRise * i / 160.0;
            double rise = 0.0;
            if (gapDb > 0.0) {
                if (peak) rise = std::min(p.maxRiseStepDb * 50.0, gapDb * p.riseGain * 50.0);
                else if (gapDb > p.deadbandDb) rise = std::min(p.maxStepDb * 50.0, gapDb * coeffRise * 50.0);
            }
            const QPointF pt(lx(gapDb), ly(rise));
            if (hasPrev) { g.setPen(QPen(riseCol, 2)); g.drawLine(prev, pt); }
            prev = pt; hasPrev = true;
        }
        if (capRise > 0.0) {
            const int yCap = (int)ly(std::min(capRise, yMaxRise));
            g.setPen(QPen(markCol, 1, Qt::DashLine));
            g.drawLine(QPointF(lg.left(), yCap), QPointF(lg.right(), yCap));
        }

        // Right panel: cut response vs level above high.
        drawPanelFrame(rightPanel, peak ? QStringLiteral("Immediate gain cut above highest acceptable")
                                        : (adsb ? QStringLiteral("Gain fall per second above RSSI target")
                                                : QStringLiteral("Gain fall per second above RMS target")));
        const QRectF rg(rightPanel.left() + 54, rightPanel.top() + 32,
                        rightPanel.width() - 68, rightPanel.height() - 32 - 58);
        const double clipExcess = peak ? std::max(0.0, 0.0 - high) : 0.0;
        const double xMaxCut = peak ? std::max(0.1, clipExcess) : 20.0;
        const double capCut = peak ? (p.clipBackoffDb + clipExcess) : p.maxStepDb * 50.0;
        const double coeffCut = peak ? 1.0 : (1.0 - std::exp(-20.0 / std::max(1.0, p.attackTauMs)));
        const double yMaxCut = std::max(0.1, std::max(capCut, peak ? 0.0 : xMaxCut * coeffCut * 50.0) * 1.1);
        auto rx = [&](double v) { return rg.left() + v / xMaxCut * rg.width(); };
        auto ry = [&](double v) { return rg.bottom() - v / yMaxCut * rg.height(); };
        const QString rightFoot = peak
            ? QStringLiteral("cut = margin %1 dB + overload; clip 0 dBFS -> %2 dB")
                  .arg(p.clipBackoffDb, 0, 'f', 2)
                  .arg(p.clipBackoffDb + clipExcess, 0, 'f', 2)
            : (adsb ? QStringLiteral("attack %1 ms, max %2 dB/s; clip > %3%: -%4 dB per event")
                  .arg(p.attackTauMs, 0, 'f', 1).arg(p.maxStepDb * 50.0, 0, 'f', 2)
                  .arg(p.clipThresholdPct, 0, 'f', 2).arg(p.clipBackoffDb, 0, 'f', 2)
                    : QStringLiteral("attack %1 ms, max %2 dB/s; clip > %3%: -%4 dB/s")
                  .arg(p.attackTauMs, 0, 'f', 1).arg(p.maxStepDb * 50.0, 0, 'f', 2)
                  .arg(p.clipThresholdPct, 0, 'f', 2).arg(p.clipBackoffDb * 50.0, 0, 'f', 2));
        drawTicksAndAxes(rg, xMaxCut, yMaxCut,
            peak ? QStringLiteral("dB above highest acceptable (right edge = 0 dBFS clip)")
                 : (adsb ? QStringLiteral("dB above RSSI target") : QStringLiteral("dB above RMS target")),
            rightFoot);
        hasPrev = false;
        for (int i = 0; i <= 160; ++i) {
            const double above = xMaxCut * i / 160.0;
            double cut = 0.0;
            if (peak) cut = p.clipBackoffDb + above;
            else if (above > p.deadbandDb) cut = std::min(p.maxStepDb * 50.0, coeffCut * above * 50.0);
            const QPointF pt(rx(above), ry(cut));
            if (hasPrev) { g.setPen(QPen(cutCol, 2)); g.drawLine(prev, pt); }
            prev = pt; hasPrev = true;
        }
        if (peak && p.clipBackoffDb > 0.0) {
            const int yM = (int)ry(std::min(p.clipBackoffDb, yMaxCut));
            g.setPen(QPen(markCol, 1, Qt::DashLine));
            g.drawLine(QPointF(rg.left(), yM), QPointF(rg.right(), yM));
        }

        // Bottom timing lines, kept separate so they cannot overlap the panels or each other.
        g.setPen(dim);
        g.setFont(QFont(QStringLiteral("Sans"), 9));
        if (peak) {
            g.drawText(QRectF(ml, h - 42, w - ml - mr, 17), Qt::AlignCenter,
                QStringLiteral("Peak reading decays %1 dB/s when no higher peak arrives")
                    .arg(p.peakDecayPerStepDb * 50.0, 0, 'f', 2));
            g.drawText(QRectF(ml, h - 23, w - ml - mr, 17), Qt::AlignCenter,
                QStringLiteral("After a gain cut, gain is held for %1 ms before judging the level again")
                    .arg(p.holdoffSteps * 20));
        } else if (adsb) {
            g.drawText(QRectF(ml, h - 42, w - ml - mr, 17), Qt::AlignCenter,
                QStringLiteral("Attack %1 ms (gain down)  |  release %2 ms (gain up)  |  deadband +/-%3 dB")
                    .arg(p.attackTauMs, 0, 'f', 1).arg(p.releaseTauMs, 0, 'f', 1)
                    .arg(p.deadbandDb, 0, 'f', 2));
            g.drawText(QRectF(ml, h - 23, w - ml - mr, 17), Qt::AlignCenter,
                QStringLiteral("Maximum gain change %1 dB/s  |  any clip cuts %2 dB, then holds off %3 ms")
                    .arg(p.maxStepDb * 50.0, 0, 'f', 2).arg(p.clipBackoffDb, 0, 'f', 2)
                    .arg(p.holdoffSteps * 20));
        } else {
            g.drawText(QRectF(ml, h - 42, w - ml - mr, 17), Qt::AlignCenter,
                QStringLiteral("RMS average %1 ms  |  attack %2 ms (gain down)  |  release %3 ms (gain up)")
                    .arg(p.rmsTauMs, 0, 'f', 1).arg(p.attackTauMs, 0, 'f', 1)
                    .arg(p.releaseTauMs, 0, 'f', 1));
            g.drawText(QRectF(ml, h - 23, w - ml - mr, 17), Qt::AlignCenter,
                QStringLiteral("Maximum gain change %1 dB/s  |  clip above %2% cuts %3 dB/s")
                    .arg(p.maxStepDb * 50.0, 0, 'f', 2).arg(p.clipThresholdPct, 0, 'f', 2)
                    .arg(p.clipBackoffDb * 50.0, 0, 'f', 2));
        }
    }

private:
    std::function<RtlSdrSwAgcCustomProfile()> m_getProfile;
};

class SwAgcProfileEditorDialog : public QDialog
{
public:
    SwAgcProfileEditorDialog(int profileIndex,
                             const QString &profileName,
                             const RtlSdrSwAgcCustomProfile &initial,
                             const RtlSdrSwAgcCustomProfile &factoryDefaults,
                             std::function<void(const RtlSdrSwAgcCustomProfile &)> saveFn,
                             std::function<void(const QString &)> renameFn,
                             std::function<void()> resetFn,
                             std::function<void()> deleteFn,
                             std::function<void()> closeSaveFn,
                             QWidget *parent = nullptr)
        : QDialog(parent),
          m_profileIndex(profileIndex),
          m_profileName(profileName),
          m_factory(factoryDefaults),
          m_save(std::move(saveFn)),
          m_rename(std::move(renameFn)),
          m_reset(std::move(resetFn)),
          m_delete(std::move(deleteFn)),
          m_closeSave(std::move(closeSaveFn))
    {
        setWindowTitle(tr("RTL-SDR SAGC Profile Editor — %1").arg(profileName));
        setModal(true);
        resize(1080, 860);

        QVBoxLayout *root = new QVBoxLayout(this);
        QScrollArea *scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        QWidget *content = new QWidget(scroll);
        QVBoxLayout *body = new QVBoxLayout(content);
        body->setContentsMargins(6, 6, 6, 6);
        body->setSpacing(6);

        // Editable profile name.
        QHBoxLayout *nameLayout = new QHBoxLayout();
        nameLayout->setContentsMargins(0, 0, 0, 0);
        nameLayout->setSpacing(6);
        QLabel *nameLabel = new QLabel(tr("Profile name"), content);
        nameLabel->setMinimumWidth(90);
        m_nameEdit = new QLineEdit(profileName, content);
        m_nameEdit->setToolTip(tr("Profile name."));
        m_nameEdit->setMaxLength(80);
        m_renameButton = new QPushButton(tr("Rename"), content);
        m_renameButton->setToolTip(tr("Apply name."));
        nameLayout->addWidget(nameLabel);
        nameLayout->addWidget(m_nameEdit, 1);
        nameLayout->addWidget(m_renameButton);
        body->addLayout(nameLayout);

        auto applyName = [this](const QString &text) {
            const QString trimmed = text.trimmed();
            if (trimmed.isEmpty()) {
                const QSignalBlocker b(m_nameEdit);
                m_nameEdit->setText(m_profileName);
                return;
            }
            {
                const QSignalBlocker b(m_nameEdit);
                m_nameEdit->setText(trimmed);
            }
            if (trimmed == m_profileName) return;
            m_profileName = trimmed;
            setWindowTitle(tr("RTL-SDR SAGC Profile Editor — %1").arg(m_profileName));
            if (m_rename) m_rename(m_profileName);
            setStatus(tr("Renamed to %1.").arg(m_profileName));
        };
        auto renameRequested = [this, applyName]() {
            const QString trimmed = m_nameEdit->text().trimmed();
            if (trimmed.isEmpty()) {
                setStatus(tr("Profile name cannot be empty."));
                return;
            }
            applyName(trimmed);
        };
        connect(m_renameButton, &QPushButton::clicked, this, renameRequested);
        connect(m_nameEdit, &QLineEdit::returnPressed, this, renameRequested);

        // Sensor / control law.
        QGroupBox *sensorBox = new QGroupBox(tr("Loop sensor"), content);
        QHBoxLayout *sensorLayout = new QHBoxLayout(sensorBox);
        m_sensor = new QComboBox(sensorBox);
        m_sensor->addItem(tr("RMS dBFS"));
        m_sensor->addItem(tr("Pk dBFS"));
        m_sensor->addItem(tr("ADS-B RSSI"));
        m_sensor->setToolTip(tr("Feedback sensor: RMS, peak, or device-local ADS-B pulse RSSI."));
        QLabel *sensorNote = new QLabel(
            tr("One loop; the selected sensor feeds the error calculation. "
               "RMS uses averaging + attack/release; Pk uses peak hold + gain guard; "
               "ADS-B uses the device-local ADS-B pulse RSSI measurement."),
            sensorBox);
        sensorNote->setWordWrap(true);
        sensorLayout->addWidget(new QLabel(tr("Sensor"), sensorBox));
        sensorLayout->addWidget(m_sensor);
        sensorLayout->addWidget(sensorNote, 1);
        body->addWidget(sensorBox);

        auto changed = [this]() {
            if (m_loading) return;
            updateEnabled();
            updateSummary();
            if (m_diagram) m_diagram->refresh();
            if (m_save) m_save(readProfile());
            setStatus(tr("Live: %1 updated on the device.").arg(m_profileName));
        };

        // RMS sensor group.
        m_rmsBox = new QGroupBox(tr("RMS dBFS sensor and loop filter"), content);
        m_rmsGrid = new QGridLayout(m_rmsBox);
        m_rmsGrid->setContentsMargins(8, 6, 8, 6);
        m_rmsGrid->setVerticalSpacing(2);
        auto addRmsRow = [&](int row, const QString &label, double mn, double mx, int dec,
                             double step, const QString &suffix, const QString &tip,
                             std::function<void()> cb) {
            SwAgcSliderRow *r = new SwAgcSliderRow(label, mn, mx, dec, step, suffix, tip,
                                                   std::move(cb), m_rmsBox);
            m_rmsGrid->addWidget(r, row, 0);
            return r;
        };
        m_rmsTarget = addRmsRow(0, tr("Target level"), -60.0, 0.0, 2, 0.1, tr(" dBFS"),
            tr("Target RMS level in dBFS."), changed);
        m_rmsTau = addRmsRow(1, tr("RMS average τ"), 1.0, 5000.0, 1, 10.0, tr(" ms"),
            tr("RMS detector averaging time."), changed);
        m_attack = addRmsRow(2, tr("Attack τ (gain down)"), 1.0, 5000.0, 1, 10.0, tr(" ms"),
            tr("Gain-reduction time constant above target."), changed);
        m_release = addRmsRow(3, tr("Release τ (gain up)"), 1.0, 5000.0, 1, 10.0, tr(" ms"),
            tr("Gain-increase time constant below target."), changed);
        m_deadband = addRmsRow(4, tr("Deadband"), 0.0, 20.0, 3, 0.01, tr(" dB"),
            tr("No gain change inside this error band."), changed);
        m_maxStep = addRmsRow(5, tr("Maximum gain change per second"), 0.5, 1000.0, 2, 1.0, tr(" dB/s"),
            tr("Gain-change speed limit, in dB/s."), changed);
        m_clipThreshold = new SwAgcSliderRow(tr("Clip threshold"), 0.0, 100.0, 3, 0.01, tr(" %"),
            tr("Clip percentage that triggers backoff."), changed, m_rmsBox,
            SwAgcSliderRow::LogScale, 0.001, 5.0);
        m_rmsGrid->addWidget(m_clipThreshold, 6, 0);
        body->addWidget(m_rmsBox);

        // Peak clip guard: all loop controls visible, no hidden dynamics.
        m_peakBox = new QGroupBox(tr("Peak clip guard"), content);
        m_peakGrid = new QGridLayout(m_peakBox);
        m_peakGrid->setContentsMargins(8, 6, 8, 6);
        m_peakGrid->setVerticalSpacing(2);
        auto addPeakRow = [&](QGridLayout *grid, QWidget *parentBox, int row,
                              const QString &label, double mn, double mx, int dec,
                              double step, const QString &suffix, const QString &tip,
                              SwAgcSliderRow::Scale scale, double sliderMin, double sliderMax,
                              std::function<void()> cb) {
            SwAgcSliderRow *r = new SwAgcSliderRow(label, mn, mx, dec, step, suffix, tip,
                                                   std::move(cb), parentBox,
                                                   scale, sliderMin, sliderMax);
            grid->addWidget(r, row, 0);
            return r;
        };
        m_peakGuard = addPeakRow(m_peakGrid, m_peakBox, 0, tr("Peak limit"),
            -60.0, 0.0, 2, 0.1, tr(" dBFS"),
            tr("Cut gain when a peak reaches this level."),
            SwAgcSliderRow::LinearScale, -6.0, 0.0, changed);
        m_targetPeak = addPeakRow(m_peakGrid, m_peakBox, 1, tr("Target peak"),
            -60.0, 0.0, 2, 0.1, tr(" dBFS"),
            tr("Gain rises while peaks stay below this level."),
            SwAgcSliderRow::LinearScale, -10.0, 0.0, changed);
        m_peakDecay = addPeakRow(m_peakGrid, m_peakBox, 2, tr("Peak memory"),
            0.0, 50.0, 2, 0.05, tr(" dB/s"),
            tr("How fast the remembered peak fades when no higher peak arrives."),
            SwAgcSliderRow::LogScale, 0.05, 10.0, changed);
        m_maxRise = addPeakRow(m_peakGrid, m_peakBox, 3, tr("Recovery rate"),
            0.0, 50.0, 2, 0.01, tr(" dB/s"),
            tr("Fastest the gain can rise."),
            SwAgcSliderRow::LogScale, 0.01, 3.0, changed);
        m_riseGain = addPeakRow(m_peakGrid, m_peakBox, 4, tr("Settle time"),
            0.0, 2000.0, 1, 1.0, tr(" ms"),
            tr("Smoothing time as the peak approaches the target; 0 disables it."),
            SwAgcSliderRow::LogScale, 1.0, 300.0, changed);
        m_holdoff = addPeakRow(m_peakGrid, m_peakBox, 5, tr("Wait after cut"),
            0.0, 20000.0, 0, 20.0, tr(" ms"),
            tr("Wait after a cut before gain can rise again."),
            SwAgcSliderRow::LinearScale, 0.0, 6000.0, changed);
        body->addWidget(m_peakBox);

        // Shared clip/overload response.
        m_clipBox = new QGroupBox(tr("Clip / overload response"), content);
        m_clipGrid = new QGridLayout(m_clipBox);
        m_clipGrid->setContentsMargins(8, 6, 8, 6);
        m_clipGrid->setVerticalSpacing(2);
        m_clipBackoff = new SwAgcSliderRow(tr("Margin below highest acceptable peak"), 0.0, 40.0, 2, 0.1, tr(" dB"),
            tr("Post-cut peak target below the highest acceptable peak."), changed, m_clipBox,
            SwAgcSliderRow::LogScale, 0.2, 10.0);
        m_clipGrid->addWidget(m_clipBackoff, 0, 0);
        body->addWidget(m_clipBox);

        m_summary = new QLabel(content);
        m_summary->setWordWrap(true);
        m_summary->setStyleSheet(QStringLiteral("color: rgb(200, 205, 212);"));
        body->addWidget(m_summary);

        // Profile behavior diagram.
        QGroupBox *diagramBox = new QGroupBox(tr("Profile behavior"), content);
        QVBoxLayout *diagramLayout = new QVBoxLayout(diagramBox);
        diagramLayout->setContentsMargins(6, 6, 6, 6);
        m_diagram = new SwAgcProfileDiagram([this]() { return readProfile(); }, diagramBox);
        diagramLayout->addWidget(m_diagram);
        body->addWidget(diagramBox);

        scroll->setWidget(content);
        root->addWidget(scroll, 1);

        m_status = new QLabel(QStringLiteral(" "), this);
        m_status->setWordWrap(true);
        root->addWidget(m_status);

        QLabel *liveNote = new QLabel(tr("Changes apply immediately to the current profile on the device."), this);
        liveNote->setStyleSheet(QStringLiteral("color: rgb(150, 200, 150);"));
        root->addWidget(liveNote);

        QHBoxLayout *buttons = new QHBoxLayout();
        QPushButton *resetButton = new QPushButton(tr("Reset to Defaults"), this);
        QPushButton *deleteButton = new QPushButton(tr("Delete Profile"), this);
        QPushButton *closeButton = new QPushButton(tr("Close"), this);
        closeButton->setDefault(true);
        buttons->addWidget(resetButton);
        buttons->addWidget(deleteButton);
        buttons->addStretch(1);
        buttons->addWidget(closeButton);
        root->addLayout(buttons);
        connect(deleteButton, &QPushButton::clicked, this, [this]() {
            if (m_delete) m_delete();
            accept();
        });

        connect(m_sensor, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) {
                    if (m_loading) return;
                    updateEnabled();
                    updateSummary();
                    if (m_diagram) m_diagram->refresh();
                    if (m_save) m_save(readProfile());
                    setStatus(tr("Live: sensor changed to %1.").arg(
                        m_sensor->currentIndex() == 1 ? tr("Pk dBFS")
                        : (m_sensor->currentIndex() == 2 ? tr("ADS-B RSSI") : tr("RMS dBFS"))));
                });
        connect(resetButton, &QPushButton::clicked, this, [this]() {
            setProfile(m_factory);
            if (m_reset) m_reset();
            setStatus(tr("Reset profile to factory defaults and applied live."));
        });
        connect(closeButton, &QPushButton::clicked, this, [this, applyName]() {
            const QString trimmed = m_nameEdit->text().trimmed();
            if (!trimmed.isEmpty() && trimmed != m_profileName) {
                applyName(trimmed);
            }
            if (m_closeSave) m_closeSave();
            accept();
        });

        setProfile(initial);
    }

private:
    void setProfile(const RtlSdrSwAgcCustomProfile &p)
    {
        m_loading = true;
        RtlSdrSwAgcCustomProfile v = p;
        v.clamp();
        m_sensor->blockSignals(true);
        m_sensor->setCurrentIndex(
            v.mode == RtlSdrSwAgcCustomProfile::SENSOR_PEAK ? 1
            : (v.mode == RtlSdrSwAgcCustomProfile::SENSOR_ADSB ? 2 : 0));
        m_sensor->blockSignals(false);
        m_rmsTau->setValue(v.rmsTauMs);
        m_attack->setValue(v.attackTauMs);
        m_release->setValue(v.releaseTauMs);
        m_deadband->setValue(v.deadbandDb);
        m_maxStep->setValue(v.maxStepDb * 50.0);
        m_rmsTarget->setValue(v.rmsTargetDb);
        m_clipThreshold->setValue(v.clipThresholdPct);
        m_targetPeak->setValue(v.targetPeakDb);
        m_peakGuard->setValue(v.peakGuardDb);
        m_peakDecay->setValue(v.peakDecayPerStepDb * 50.0);
        m_maxRise->setValue(v.maxRiseStepDb * 50.0);
        m_riseGain->setValue(v.riseGain > 1.0e-9 ? 20.0 / v.riseGain : 0.0);
        m_holdoff->setValue(v.holdoffSteps * 20.0);
        m_clipBackoff->setValue(v.clipBackoffDb);
        updateEnabled();
        updateSummary();
        if (m_diagram) m_diagram->refresh();
        m_loading = false;
    }

    RtlSdrSwAgcCustomProfile readProfile() const
    {
        RtlSdrSwAgcCustomProfile p;
        const int sensorIndex = m_sensor->currentIndex();
        p.mode = sensorIndex == 1 ? RtlSdrSwAgcCustomProfile::SENSOR_PEAK
                 : (sensorIndex == 2 ? RtlSdrSwAgcCustomProfile::SENSOR_ADSB
                                     : RtlSdrSwAgcCustomProfile::SENSOR_RMS);
        p.rmsTauMs = m_rmsTau->value();
        p.attackTauMs = m_attack->value();
        p.releaseTauMs = m_release->value();
        p.deadbandDb = m_deadband->value();
        p.rmsTargetDb = m_rmsTarget->value();
        p.clipThresholdPct = m_clipThreshold->value();
        p.targetPeakDb = m_targetPeak->value();
        p.peakGuardDb = m_peakGuard->value();
        p.peakDecayPerStepDb = m_peakDecay->value() / 50.0;
        p.maxRiseStepDb = m_maxRise->value() / 50.0;
        {
            const double tauMs = m_riseGain->value();
            p.riseGain = tauMs > 0.0 ? qBound(0.0, 20.0 / tauMs, 1.0) : 0.0;
        }
        p.holdoffSteps = (int) std::lround(m_holdoff->value() / 20.0);
        p.maxStepDb = m_maxStep->value() / 50.0;
        p.clipBackoffDb = m_clipBackoff->value();
        p.clamp();
        return p;
    }

    void updateEnabled()
    {
        const int sensorIndex = m_sensor->currentIndex();
        const bool rms = sensorIndex == 0;
        const bool adsb = sensorIndex == 2;
        // Show only the active sensor type's controls; hide the other type completely rather
        // than showing disabled controls the user cannot adjust.
        m_rmsBox->setVisible(rms || adsb);
        m_peakBox->setVisible(!rms && !adsb);
        m_rmsBox->setEnabled(rms || adsb);
        m_peakBox->setEnabled(!rms && !adsb);
        if (m_rmsTau) {
            m_rmsTau->setVisible(rms); // RMS averaging time is not used by the ADS-B pulse RSSI loop
        }
        m_rmsBox->setTitle(adsb ? tr("ADS-B device RSSI loop")
                                : tr("RMS dBFS sensor and loop filter"));
        if (m_rmsTarget) {
            m_rmsTarget->setLabelAndTip(
                adsb ? tr("Target RSSI") : tr("Target level"),
                adsb ? tr("Target ADS-B pulse RSSI in dB.")
                     : tr("Target RMS level in dBFS."));
        }
        if (m_clipBackoff) {
            if (rms || adsb) {
                m_clipBackoff->setLabelAndTip(
                    tr("Gain reduction per clip event"),
                    tr("Gain cut per clip event."));
            } else {
                m_clipBackoff->setLabelAndTip(
                    tr("Cut depth"),
                    tr("How far below the peak limit gain is cut."));
            }
        }
    }

    void updateSummary()
    {
        const RtlSdrSwAgcCustomProfile p = readProfile();
        if (p.mode == RtlSdrSwAgcCustomProfile::SENSOR_ADSB) {
            m_summary->setText(tr("ADS-B device pulse RSSI: target %1 dB · attack %2 ms · release %3 ms · deadband %4 dB · max gain change %5 dB/s · clip > %6% cuts %7 dB per event")
                .arg(p.rmsTargetDb, 0, 'f', 2)
                .arg(p.attackTauMs, 0, 'f', 1).arg(p.releaseTauMs, 0, 'f', 1)
                .arg(p.deadbandDb, 0, 'f', 3)
                .arg(p.maxStepDb * 50.0, 0, 'f', 2)
                .arg(p.clipThresholdPct, 0, 'f', 3).arg(p.clipBackoffDb, 0, 'f', 2));
        } else if (p.mode == RtlSdrSwAgcCustomProfile::SENSOR_RMS) {
            m_summary->setText(tr("RMS dBFS sensor: target %1 dBFS · average %2 ms · attack %3 ms · release %4 ms · deadband %5 dB · max gain change %6 dB/s · clip %7 dB above %8%")
                .arg(p.rmsTargetDb, 0, 'f', 2)
                .arg(p.rmsTauMs, 0, 'f', 1).arg(p.attackTauMs, 0, 'f', 1)
                .arg(p.releaseTauMs, 0, 'f', 1).arg(p.deadbandDb, 0, 'f', 3)
                .arg(p.maxStepDb * 50.0, 0, 'f', 2).arg(p.clipBackoffDb, 0, 'f', 2)
                .arg(p.clipThresholdPct, 0, 'f', 3));
        } else {
            m_summary->setText(tr("Cut gain when peaks reach %1 dBFS (by %2 dB, wait %3 ms). Peak memory fades at %4 dB/s. Gain recovers while peaks stay below %5 dBFS at up to %6 dB/s, settling in %7 ms.")
                .arg(p.peakGuardDb, 0, 'f', 2).arg(p.clipBackoffDb, 0, 'f', 2)
                .arg(p.holdoffSteps * 20).arg(p.peakDecayPerStepDb * 50.0, 0, 'f', 2)
                .arg(p.targetPeakDb, 0, 'f', 2).arg(p.maxRiseStepDb * 50.0, 0, 'f', 2)
                .arg(p.riseGain > 1.0e-9 ? 20.0 / p.riseGain : 0.0, 0, 'f', 1));
        }
    }

    void setStatus(const QString &text) { m_status->setText(text); }

    int m_profileIndex = 0;
    QString m_profileName;
    bool m_loading = false;
    RtlSdrSwAgcCustomProfile m_factory;
    std::function<void(const RtlSdrSwAgcCustomProfile &)> m_save;
    std::function<void(const QString &)> m_rename;
    std::function<void()> m_reset;
    std::function<void()> m_delete;
    std::function<void()> m_closeSave;
    QLineEdit *m_nameEdit = nullptr;
    QPushButton *m_renameButton = nullptr;
    QComboBox *m_sensor = nullptr;
    SwAgcSliderRow *m_rmsTarget = nullptr;
    SwAgcSliderRow *m_rmsTau = nullptr;
    SwAgcSliderRow *m_attack = nullptr;
    SwAgcSliderRow *m_release = nullptr;
    SwAgcSliderRow *m_deadband = nullptr;
    SwAgcSliderRow *m_maxStep = nullptr;
    SwAgcSliderRow *m_clipThreshold = nullptr;
    SwAgcSliderRow *m_targetPeak = nullptr;
    SwAgcSliderRow *m_peakGuard = nullptr;
    SwAgcSliderRow *m_peakDecay = nullptr;
    SwAgcSliderRow *m_maxRise = nullptr;
    SwAgcSliderRow *m_riseGain = nullptr;
    SwAgcSliderRow *m_holdoff = nullptr;
    SwAgcSliderRow *m_clipBackoff = nullptr;
    QGroupBox *m_rmsBox = nullptr;
    QGridLayout *m_rmsGrid = nullptr;
    QGroupBox *m_peakBox = nullptr;
    QGridLayout *m_peakGrid = nullptr;
    QGroupBox *m_clipBox = nullptr;
    QGridLayout *m_clipGrid = nullptr;
    QLabel *m_summary = nullptr;
    QLabel *m_status = nullptr;
    SwAgcProfileDiagram *m_diagram = nullptr;
};

#endif // RTLSDRSWAGCPROFILEEDITOR_H
