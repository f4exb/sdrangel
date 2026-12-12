///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Vasyl Samoilov <vasyl.samoilov@gmail.com>                  //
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

#ifndef MODEMCELLULAR_CARRIERTABLE_H_
#define MODEMCELLULAR_CARRIERTABLE_H_

// The carriers of a Cellular Rx or Cellular Tx channel as a table, one row per carrier: channel,
// type, frequency, what it does now, the receiver's level or the transmit queue, the speech of its
// call (Qt Widgets; the module itself does not use it). Header only, so the plugins share it
// without a library.

#include <algorithm>
#include <vector>

#include <QHeaderView>
#include <QPainter>
#include <QPixmap>
#include <QTableWidget>
#include <QWidget>

#include "carrierwire.h"
#include "speechpaint.h"

struct CellularCarrierView
{
    enum class State { Idle, Listening, Transmitted, Call };

    int id = 0;                     // network * 10000 + channel
    QString network;
    QString type;                   // "CC/PC", "VC" ...
    double frequency = 0.0;         // Hz
    State state = State::Idle;
    QString stateText;              // what the carrier does now, as the network names it
    bool warn = false;              // something abnormal: the measure is amber (the tooltip says what)
    bool hasLevel = false;          // the receiver's level, dB of full scale
    float levelDb = -100.0f;
    QString measure;                // the transmit queue ("150 ms"); a receiver shows its level
    bool hasSpeech = false;
    modemcellular::WireSpeech::Carrier speech;
    QString tooltip;
};

// the receiver's level: a bar from -100 to 0 dB of full scale with the number on it
class CellularLevelCell : public QWidget
{
public:
    explicit CellularLevelCell(QWidget *parent) : QWidget(parent) {}

    void set(bool has, float db)
    {
        if (has != m_has || db != m_db)
        {
            m_has = has;
            m_db = db;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (!m_has) {
            return;
        }
        QPainter p(this);
        const QRect bar = rect().adjusted(3, 3, -3, -3);
        const double f = std::max(0.0, std::min(1.0, (m_db + 100.0) / 100.0));
        p.fillRect(bar, QColor(0x2a, 0x30, 0x38));
        // where the noise is depends on the device and its gain: one colour, amber near full scale
        p.fillRect(QRect(bar.left(), bar.top(), static_cast<int>(f * bar.width()), bar.height()),
            m_db > -10.0f ? QColor(0xd4, 0x9a, 0x2a) : QColor(0x4f, 0x6f, 0x9f));
        p.setPen(palette().color(QPalette::WindowText));
        p.drawText(bar.adjusted(0, 0, -3, 0), Qt::AlignRight | Qt::AlignVCenter, QString("%1 dB").arg(m_db, 0, 'f', 0));
    }

private:
    bool m_has = false;
    float m_db = -100.0f;
};

// the level of the call's speech: the last 2 s during the call, the whole call dimmed after it
class CellularSpeechCell : public QWidget
{
public:
    explicit CellularSpeechCell(QWidget *parent) : QWidget(parent) {}

    void set(bool has, const modemcellular::WireSpeech::Carrier& speech)
    {
        m_has = has;
        m_speech = speech;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (!m_has) {
            return;
        }
        QPainter p(this);
        const int h = std::min(height() - 4, 14);
        const QRect meter(3, (height() - h) / 2, CellularSpeechPaint::detail::levelWidth(), h);
        p.setOpacity(m_speech.live ? 1.0 : 0.35);
        CellularSpeechPaint::detail::paintLevel(p, meter, m_speech.live ? m_speech.recent : m_speech.call);
    }

private:
    bool m_has = false;
    modemcellular::WireSpeech::Carrier m_speech;
};

class CellularCarrierTable : public QTableWidget
{
public:
    enum Column { Channel, Type, Frequency, Status, Measure, Speech, ColumnCount };

    // receiver: the measure is the received level, else the transmit queue
    CellularCarrierTable(QWidget *parent, bool receiver) :
        QTableWidget(0, ColumnCount, parent),
        m_receiver(receiver)
    {
        setHorizontalHeaderLabels({"Ch", "Type", "MHz", "Status", receiver ? "Level" : "Queue", "Speech"});
        horizontalHeaderItem(Channel)->setToolTip("The channel number: on red while its carrier is transmitted, on green while a call is on it");
        horizontalHeaderItem(Type)->setToolTip("The type of the channel");
        horizontalHeaderItem(Frequency)->setToolTip(receiver ? "The frequency the phones send on (uplink)" : "The frequency of the carrier (downlink)");
        horizontalHeaderItem(Status)->setToolTip(receiver ? "What the receiver does on the channel now, and the phone of its call"
            : "What the base station sends on the channel now, and the phone of its call");
        horizontalHeaderItem(Measure)->setToolTip(receiver ? "The received level, -100 to 0 dB of full scale: near -100 dB is noise, no phone transmits"
            : "The audio waiting in the transmit queue; amber while the queue runs empty (a gap on the air)");
        horizontalHeaderItem(Speech)->setToolTip(receiver ? "The speech of the call from the phone, -40 to +4 dB of the reference"
            : "The speech of the call to the phone, -40 to +4 dB of the reference");
        verticalHeader()->hide();
        verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 8);
        horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        horizontalHeader()->setSectionResizeMode(Status, QHeaderView::Stretch);
        // fixed: the name of a network above its rows starts in this column and must not widen it
        QFont bold = font();
        bold.setBold(true);
        horizontalHeader()->setSectionResizeMode(Channel, QHeaderView::Fixed);
        horizontalHeader()->resizeSection(Channel, QFontMetrics(bold).horizontalAdvance("8888") + 10);
        horizontalHeader()->setSectionResizeMode(Measure, QHeaderView::Fixed);
        horizontalHeader()->setSectionResizeMode(Speech, QHeaderView::Fixed);
        horizontalHeader()->resizeSection(Measure, fontMetrics().horizontalAdvance(receiver ? "-100 dB" : "100 ms, 9 late") + (receiver ? 30 : 10));
        horizontalHeader()->resizeSection(Speech, CellularSpeechPaint::detail::levelWidth() + 6);
        horizontalHeader()->setMinimumSectionSize(20);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setSelectionMode(QAbstractItemView::NoSelection);
        setFocusPolicy(Qt::NoFocus);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setShowGrid(false);
        setMinimumWidth(0);
        fit();
    }

    // A narrow window (below kCompactWidth): two lines per carrier, the status on the second over
    // the whole width, without the frequency and the speech (the tooltip of the row has the
    // numbers). The rows are laid out anew with the next views.
    static constexpr int kCompactWidth = 470;
    void setCompact(bool compact)
    {
        if (compact == m_compact) {
            return;
        }
        m_compact = compact;
        setColumnHidden(Frequency, compact);
        setColumnHidden(Speech, compact);
        setColumnHidden(Status, compact);
        horizontalHeader()->setSectionResizeMode(Type, compact ? QHeaderView::Stretch : QHeaderView::ResizeToContents);
        m_keys.clear();
        m_rows.clear();
        clearSpans();
        setRowCount(0);
        fit();
    }

    // The rows of these carriers, in the order of their ids (by network, then channel: they do not
    // move as carriers are keyed), with the name of each network above its carriers when there is
    // more than one. True when the rows were laid out anew: the window fits its height then.
    bool setViews(std::vector<CellularCarrierView> views)
    {
        std::sort(views.begin(), views.end(), [](const CellularCarrierView& a, const CellularCarrierView& b) { return a.id < b.id; });
        std::vector<QString> keys;
        for (const CellularCarrierView& v : views) {
            keys.push_back(QString("%1\n%2").arg(v.id).arg(v.network));
        }
        const bool rebuild = keys != m_keys;
        if (rebuild)
        {
            build(views);
            m_keys = keys;
        }
        for (size_t i = 0; i < views.size() && i < m_rows.size(); i++) {
            fill(m_rows[i], views[i]);
        }
        return rebuild;
    }

private:
    static QPixmap dot(const QColor& colour, int size)
    {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(colour);
        p.drawEllipse(1, 1, size - 2, size - 2);
        return pixmap;
    }

    void build(const std::vector<CellularCarrierView>& views)
    {
        clearContents();
        clearSpans();
        m_rows.clear();
        int networks = 0, last = -1;
        for (const CellularCarrierView& v : views)
        {
            if (v.id / 10000 != last) {
                networks++;
            }
            last = v.id / 10000;
        }
        setRowCount(static_cast<int>(views.size()) * (m_compact ? 2 : 1) + (networks > 1 ? networks : 0));
        int row = 0;
        last = -1;
        for (const CellularCarrierView& v : views)
        {
            if (networks > 1 && v.id / 10000 != last)
            {
                // the name of the network over its carriers, grey as an inactive label
                QTableWidgetItem *name = new QTableWidgetItem(v.network);
                name->setForeground(palette().color(QPalette::Disabled, QPalette::WindowText));
                setItem(row, 0, name);
                setSpan(row, 0, 1, ColumnCount);
                row++;
            }
            last = v.id / 10000;
            for (int column = 0; column < Measure; column++) {
                setItem(row, column, new QTableWidgetItem());
            }
            item(row, Channel)->setTextAlignment(Qt::AlignCenter);
            item(row, Frequency)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            QFont bold = font();
            bold.setBold(true);
            item(row, Channel)->setFont(bold);
            if (m_receiver) {
                setCellWidget(row, Measure, new CellularLevelCell(this));
            } else {
                setItem(row, Measure, new QTableWidgetItem());
                item(row, Measure)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            }
            setCellWidget(row, Speech, new CellularSpeechCell(this));
            m_rows.push_back(row);
            row++;
            if (m_compact)
            {
                // the status on a line of its own
                setItem(row, 0, new QTableWidgetItem());
                setSpan(row, 0, 1, ColumnCount);
                row++;
            }
        }
        fit();
    }

    void fill(int row, const CellularCarrierView& v)
    {
        using State = CellularCarrierView::State;
        const QColor text = palette().color(v.state == State::Idle ? QPalette::Disabled : QPalette::Active, QPalette::WindowText);
        // the stock red and green of SDRangel's indicators; a receiver that listens is blue
        const QColor colour = v.state == State::Transmitted ? QColor(Qt::red) : v.state == State::Call ? QColor(Qt::green).darker(160)
            : v.state == State::Listening ? QColor(0x4f, 0x8f, 0xd0) : QColor(0x60, 0x60, 0x60);

        item(row, Channel)->setText(QString::number(v.id % 10000));
        item(row, Channel)->setBackground(v.state == State::Transmitted || v.state == State::Call ? QBrush(colour) : QBrush());
        item(row, Channel)->setForeground(v.state == State::Idle ? text : palette().color(QPalette::WindowText));
        item(row, Type)->setText(v.type);
        item(row, Frequency)->setText(QString::number(v.frequency / 1e6, 'f', 4));
        QTableWidgetItem *status = m_compact ? item(row + 1, 0) : item(row, Status);
        status->setText(v.stateText);
        status->setIcon(QIcon(dot(colour, fontMetrics().ascent())));
        status->setForeground(text);
        status->setToolTip(v.tooltip);
        item(row, Type)->setForeground(text);
        item(row, Frequency)->setForeground(text);
        if (m_receiver)
        {
            static_cast<CellularLevelCell*>(cellWidget(row, Measure))->set(v.hasLevel, v.levelDb);
            cellWidget(row, Measure)->setToolTip(v.tooltip);
        }
        else
        {
            item(row, Measure)->setText(v.measure);
            item(row, Measure)->setForeground(v.warn ? QColor(0xf0, 0xa0, 0x20) : text);
        }
        static_cast<CellularSpeechCell*>(cellWidget(row, Speech))->set(v.hasSpeech, v.speech);
        cellWidget(row, Speech)->setToolTip(v.tooltip);
        for (int column = 0; column < ColumnCount; column++)
        {
            if (item(row, column)) {
                item(row, column)->setToolTip(v.tooltip);
            }
        }
    }

    // all rows show: the table is as high as they are (the window scrolls, not the table)
    void fit()
    {
        setFixedHeight(horizontalHeader()->sizeHint().height() + rowCount() * verticalHeader()->defaultSectionSize() + 2 * frameWidth());
    }

    bool m_receiver;
    bool m_compact = false;
    std::vector<int> m_rows;           // the row of each view
    std::vector<QString> m_keys;
};

// the numbers of a call's speech in one direction, for a tooltip
inline QString cellularSpeechText(const modemcellular::WireSpeech::Carrier& speech, const QString& direction)
{
    const modemcellular::SpeechStats& s = speech.live ? speech.recent : speech.call;

    if (s.empty()) {
        return QString("%1: no signal%2").arg(direction).arg(speech.live ? "" : " (the last call)");
    }
    return QString("%1%2: %3 dB rms, 99 % below %4 dB, %5 at the limit")
        .arg(direction)
        .arg(speech.live ? " (2 s)" : " (the last call)")
        .arg(s.levelDb(), 0, 'f', 1)
        .arg(s.p99Db(), 0, 'f', 1)
        .arg(CellularSpeechPaint::detail::limitText(s));
}

#endif // MODEMCELLULAR_CARRIERTABLE_H_
