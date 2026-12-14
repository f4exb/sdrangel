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

#ifndef MODEMCELLULAR_SPEECHPAINT_H_
#define MODEMCELLULAR_SPEECHPAINT_H_

// The drawing of a call meter, for the GUIs of the Cellular feature and its radio channels (Qt
// Gui; the module itself does not use it). Header only, so the plugins share it without a library.

#include <algorithm>
#include <cmath>

#include <QColor>
#include <QFontMetrics>
#include <QPainter>
#include <QRect>
#include <QString>

#include "speechmeter.h"

// One direction of a call's speech: the level drawing (where the samples landed from -40 to +4 dB of the reference, the red line at the limit)
// and the spectrum drawing (six bands of the telephone band, -40..0 dB of the speech level), then
// the share at the limit.
namespace CellularSpeechPaint
{

namespace detail
{
    const int kBinWidth = 4;            // px per level bin, with its gap
    const int kBandWidth = 6;           // px per band, with its gap
    const int kGap = 5;
    const double kBandFloorDb = -40.0;

    // the limit of the meter that counted (NMT 4.7 kHz of 3 kHz, +3.9 dB; AMPS 12 kHz of 2.9 kHz,
    // +12.3 dB, above the scale); stats of no meter: NMT's
    inline double limitDb(const modemcellular::SpeechStats& s)
    {
        return 20.0 * std::log10(s.limit > 0.0 ? s.limit : 4.7 / 3.0);
    }

    // the reference as deviation, Hz (stats of no meter: NMT's 3 kHz); the peak and the limit in kHz
    inline double referenceHz(const modemcellular::SpeechStats& s) { return s.referenceHz > 0.0 ? s.referenceHz : 3000.0; }
    inline double peakKHz(const modemcellular::SpeechStats& s) { return s.peak * referenceHz(s) / 1000.0; }
    inline double limitKHz(const modemcellular::SpeechStats& s) { return (s.limit > 0.0 ? s.limit : 4.7 / 3.0) * referenceHz(s) / 1000.0; }

    // the limit on the scale (the top bin holds it); an AMPS limit is above the scale
    inline bool limitOnScale(const modemcellular::SpeechStats& s)
    {
        return limitDb(s) <= modemcellular::SpeechStats::kHighDb;
    }

    inline QColor binColour(int bin, const modemcellular::SpeechStats& s)
    {
        using modemcellular::SpeechStats;
        const double db = SpeechStats::kLowDb + (bin + 0.5) * (SpeechStats::kHighDb - SpeechStats::kLowDb) / SpeechStats::kBins;

        if (bin == SpeechStats::kBins - 1 && limitOnScale(s)) {
            return QColor(0xd2, 0x48, 0x3f);        // the bin of the limit
        }
        if (db > limitDb(s) - 3.0) {
            return QColor(0xd4, 0x9a, 0x2a);        // within 3 dB of the limit
        }
        if (db < -20.0) {
            return QColor(0x4f, 0x6f, 0x9f);        // quiet
        }
        return QColor(0x3f, 0x9f, 0x6a);
    }

    inline int levelWidth() { return modemcellular::SpeechStats::kBins * kBinWidth; }
    inline int spectrumWidth() { return modemcellular::SpeechStats::kBands * kBandWidth; }

    inline void paintLevel(QPainter& p, const QRect& r, const modemcellular::SpeechStats& s)
    {
        using modemcellular::SpeechStats;
        const int h = r.height();
        const uint64_t most = *std::max_element(s.bins.begin(), s.bins.end());
        const int x0 = r.left();
        for (int i = 0; i < SpeechStats::kBins; i++)
        {
            int bh = most ? static_cast<int>(std::ceil(static_cast<double>(s.bins[i]) / static_cast<double>(most) * h)) : 0;
            // samples at the limit always show, however few
            if (i == SpeechStats::kBins - 1 && s.atLimit > 0) {
                bh = std::max(bh, 3);
            }
            if (bh > 0) {
                p.fillRect(QRect(x0 + i * kBinWidth, r.bottom() - bh + 1, kBinWidth - 1, bh), binColour(i, s));
            }
        }
        p.setPen(QColor(0x3a, 0x40, 0x48));
        p.drawLine(x0, r.bottom(), x0 + SpeechStats::kBins * kBinWidth - 2, r.bottom());
        // the red line at the limit, where it is on the scale (not for AMPS: 12 kHz is far above)
        if (limitOnScale(s))
        {
            const double frac = (limitDb(s) - SpeechStats::kLowDb) / (SpeechStats::kHighDb - SpeechStats::kLowDb);
            const int lx = x0 + static_cast<int>(frac * SpeechStats::kBins * kBinWidth) - 1;
            QPen pen(QColor(0xd2, 0x48, 0x3f));
            pen.setStyle(Qt::DotLine);
            p.setPen(pen);
            p.drawLine(lx, r.top(), lx, r.bottom());
        }
        // the rms level: a small mark under the scale line, its tip on the line (clamped to the scale)
        if (!s.empty())
        {
            const double rmsDb = s.levelDb();
            const double frac = std::isfinite(rmsDb)
                ? std::max(0.0, std::min(1.0, (rmsDb - SpeechStats::kLowDb) / (SpeechStats::kHighDb - SpeechStats::kLowDb)))
                : 0.0;
            const int mx = x0 + static_cast<int>(std::lround(frac * (SpeechStats::kBins * kBinWidth - 2)));
            const QPoint tip[3] = { QPoint(mx, r.bottom()), QPoint(mx - 2, r.bottom() + 2), QPoint(mx + 2, r.bottom() + 2) };
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xe3, 0xe6, 0xea));
            p.drawPolygon(tip, 3);
            p.setBrush(Qt::NoBrush);
        }
    }

    inline void paintSpectrum(QPainter& p, const QRect& r, const modemcellular::SpeechStats& s)
    {
        using modemcellular::SpeechStats;
        const int h = r.height();
        const std::array<double, SpeechStats::kBands> db = s.bandsDb();

        for (int i = 0; i < SpeechStats::kBands && !s.empty(); i++)
        {
            const double v = std::max(0.0, std::min(1.0, (db[i] - kBandFloorDb) / -kBandFloorDb));
            const int bh = std::max(1, static_cast<int>(std::lround(v * h)));
            p.fillRect(QRect(r.left() + i * kBandWidth, r.bottom() - bh + 1, kBandWidth - 1, bh), QColor(0x6a, 0x8f, 0xb8));
        }
        p.setPen(QColor(0x3a, 0x40, 0x48));
        p.drawLine(r.left(), r.bottom(), r.left() + spectrumWidth() - 2, r.bottom());
    }

    inline QString limitText(const modemcellular::SpeechStats& s)
    {
        if (s.empty()) {
            return QString("-");
        }
        // a few samples at the limit are not 0.0 %
        if (s.atLimit > 0 && s.limitShare() < 0.0005) {
            return QString("<0.1%");
        }
        return QString("%1%").arg(100.0 * s.limitShare(), 0, 'f', 1);
    }
} // namespace detail

// the arrows of the two directions: from the phone, to the phone
inline QString up() { return QString(QChar(0x2191)); }
inline QString down() { return QString(QChar(0x2193)); }

// the height of one direction for a font
inline int lineHeight(const QFontMetrics& fm) { return fm.height() + 2; }

// the width it needs
inline int lineWidth(const QFontMetrics& fm)
{
    return fm.horizontalAdvance(down()) + 4 + detail::levelWidth() + detail::kGap + detail::spectrumWidth()
        + detail::kGap + fm.horizontalAdvance("00.0%");
}

// one direction in `rect`: arrow, level, spectrum, share at the limit; dim: a call that ended
inline void direction(QPainter& p, const QRect& rect, const QString& arrow, const modemcellular::SpeechStats& stats, bool dim)
{
    const QFontMetrics fm = p.fontMetrics();
    const QRect draw(rect.left(), rect.top() + 2, rect.width(), rect.height() - 4);

    p.save();
    if (dim) {
        p.setOpacity(0.55);
    }
    int x = rect.left();
    p.setPen(QColor(0x8a, 0x92, 0x9c));
    p.drawText(QRect(x, rect.top(), fm.horizontalAdvance(arrow) + 2, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, arrow);
    x += fm.horizontalAdvance(down()) + 4;
    detail::paintLevel(p, QRect(x, draw.top(), detail::levelWidth(), draw.height()), stats);
    x += detail::levelWidth() + detail::kGap;
    detail::paintSpectrum(p, QRect(x, draw.top(), detail::spectrumWidth(), draw.height()), stats);
    x += detail::spectrumWidth() + detail::kGap;
    p.setPen(stats.atLimit ? QColor(0xd2, 0x48, 0x3f) : QColor(0x8a, 0x92, 0x9c));
    p.drawText(QRect(x, rect.top(), rect.right() - x, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, detail::limitText(stats));
    p.restore();
}

} // namespace CellularSpeechPaint

#endif // MODEMCELLULAR_SPEECHPAINT_H_
