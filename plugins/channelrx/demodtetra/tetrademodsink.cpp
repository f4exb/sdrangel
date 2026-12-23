///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026, Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QByteArray>
#include <QDebug>

#include "util/messagequeue.h"
#include "maincore.h"

#include "tetrademod.h"
#include "tetrademodsink.h"

namespace {

QString callStateName(enum tetra_call_what what)
{
    switch (what)
    {
    case TETRA_CALL_SETUP:        return QStringLiteral("SETUP");
    case TETRA_CALL_CONNECT:      return QStringLiteral("CONNECT");
    case TETRA_CALL_TX_GRANTED:   return QStringLiteral("TX-GRANTED");
    case TETRA_CALL_TX_CEASED:    return QStringLiteral("TX-CEASED");
    case TETRA_CALL_LATE_ENTRY:   return QStringLiteral("LATE-ENTRY");
    case TETRA_CALL_INFO:         return QStringLiteral("INFO");
    case TETRA_CALL_RELEASE:      return QStringLiteral("RELEASE");
    case TETRA_CALL_ALERT:        return QStringLiteral("ALERT");
    case TETRA_CALL_PROCEEDING:   return QStringLiteral("PROCEEDING");
    case TETRA_CALL_TX_WAIT:      return QStringLiteral("TX-WAIT");
    case TETRA_CALL_TX_INTERRUPT: return QStringLiteral("TX-INTERRUPT");
    case TETRA_CALL_TX_CONTINUE:  return QStringLiteral("TX-CONTINUE");
    case TETRA_CALL_RESTORE:      return QStringLiteral("RESTORE");
    case TETRA_CALL_TX_DEMAND:    return QStringLiteral("TX-DEMAND");
    default:                      return QStringLiteral("UNKNOWN");
    }
}

QString timeString(const struct tetra_event *ev)
{
    return QString("%1/%2/%3")
        .arg((int) ev->time.mn, 2, 10, QChar('0'))
        .arg((int) ev->time.fn, 2, 10, QChar('0'))
        .arg((int) ev->time.tn);
}

QString sdsHex(const uint8_t *data, uint16_t nbits)
{
    if ((data == nullptr) || (nbits == 0)) {
        return QString();
    }

    const int nbytes = (nbits + 7) / 8;
    return QString::fromLatin1(
        QByteArray(reinterpret_cast<const char *>(data), nbytes).toHex(' ')
    );
}

// Text SDS with a valid protocol id and coding scheme can still carry binary
// or encrypted application data. Control characters (apart from common
// whitespace) and the UTF-8 replacement character mark such a payload; show
// the raw hex instead of Latin-1 mojibake and invisible control codes.
bool isPrintableSdsText(const QString& text)
{
    for (int i = 0; i < text.size(); i++)
    {
        const ushort c = text[i].unicode();

        if ((c == '\n') || (c == '\r') || (c == '\t') || (c == '\f')) {
            continue;
        }

        if ((c < 0x20) || ((c >= 0x7f) && (c <= 0x9f)) || (c == 0xfffd)) {
            return false;
        }
    }

    return true;
}

QString sdsUddText(int index, const uint8_t *data, uint16_t nbits)
{
    const QString hex = sdsHex(data, nbits);

    if (hex.isEmpty()) {
        return QString("UDD%1 %2 bits").arg(index).arg(nbits);
    }

    return QString("UDD%1 %2 bits: %3").arg(index).arg(nbits).arg(hex);
}

} // namespace

TetraDemodSink::TetraDemodSink() :
    m_channelSampleRate(72000),
    m_channelFrequencyOffset(0),
    m_channel(nullptr),
    m_audioSampleRate(48000),
    m_interpolatorDistance(1.0f),
    m_interpolatorDistanceRemain(0.0f),
    m_modem(),
    m_locked(false),
    m_crcOk(0),
    m_framesDecoded(0),
    m_framesBad(0),
    m_audioWriter(&m_audioFifo, 1.0),
    m_demodInputMessageQueue(nullptr),
    m_magsq(0.0),
    m_magsqSum(0.0),
    m_magsqPeak(0.0),
    m_magsqCount(0)
{
    std::memset(&m_rx, 0, sizeof(m_rx));
    std::memset(&m_speechWs, 0, sizeof(m_speechWs));
    oa_dec_init(&m_acelpDec, &oa_tables_tetra);

    m_modem.setSoftBitSink([this](const int8_t *soft, size_t count) {
        processSoftBits(soft, count);
    });

    applySettings(m_settings, QList<QString>(), true);
    applyChannelSettings(m_channelSampleRate, m_channelFrequencyOffset, true);
}

TetraDemodSink::~TetraDemodSink()
{
}

void TetraDemodSink::initTetra()
{
    struct tetra_rx_config cfg;

    std::memset(&cfg, 0, sizeof(cfg));
    cfg.cb = &TetraDemodSink::eventCallback;
    cfg.user = this;
    cfg.promiscuous = true;
    tetra_tmo_init(&m_rx, &cfg);
    m_locked = false;
    m_crcOk = 0;
}

void TetraDemodSink::applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force)
{
    qDebug() << "TetraDemodSink::applyChannelSettings:"
             << " channelSampleRate:" << channelSampleRate
             << " inputFrequencyOffset:" << channelFrequencyOffset;

    if ((channelFrequencyOffset != m_channelFrequencyOffset) ||
        (channelSampleRate != m_channelSampleRate) || force)
    {
        m_nco.setFreq(-channelFrequencyOffset, channelSampleRate);
    }

    if ((channelSampleRate != m_channelSampleRate) || force)
    {
        double cutoff = std::min((double) m_settings.m_rfBandwidth / 2.2, (double) channelSampleRate * 0.45);

        if (cutoff > 0.0)
        {
            m_interpolator.create(16, channelSampleRate, cutoff);
            m_interpolatorDistanceRemain = 0;
            m_interpolatorDistance = 1.0f;
        }

        m_modem.setSampleRate((double) channelSampleRate);
        initTetra();
        std::memset(&m_speechWs, 0, sizeof(m_speechWs));
        oa_dec_init(&m_acelpDec, &oa_tables_tetra);
        m_framesDecoded = 0;
        m_framesBad = 0;
        qDebug() << "TetraDemodSink::applyChannelSettings: channel rate:" << channelSampleRate
                 << "samples/symbol:" << (double) channelSampleRate / 18000.0;
    }

    m_channelSampleRate = channelSampleRate;
    m_channelFrequencyOffset = channelFrequencyOffset;
}

void TetraDemodSink::resetOnRetune()
{
    qDebug() << "TetraDemodSink::resetOnRetune";

    if (m_channelSampleRate <= 0) {
        return;
    }

    double cutoff = std::min((double) m_settings.m_rfBandwidth / 2.2, (double) m_channelSampleRate * 0.45);

    if (cutoff > 0.0)
    {
        m_interpolator.create(16, m_channelSampleRate, cutoff);
        m_interpolatorDistanceRemain = 0;
        m_interpolatorDistance = 1.0f;
    }

    // Clear the modem timing, rotation and power history: a weaker carrier
    // after a retune would otherwise sit below the frozen loop threshold and
    // never be acquired.
    m_modem.setSampleRate((double) m_channelSampleRate);
    // The application chose a new frequency: drop the lock and search again.
    tetra_tmo_resync(&m_rx);
    m_locked = false;
    std::memset(&m_speechWs, 0, sizeof(m_speechWs));
    oa_dec_init(&m_acelpDec, &oa_tables_tetra);
    m_framesDecoded = 0;
    m_framesBad = 0;
}

void TetraDemodSink::applySettings(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force)
{
    qDebug() << "TetraDemodSink::applySettings: " << settings.getDebugString(settingsKeys, force);

    if ((settingsKeys.contains("rfBandwidth") || force) && (m_channelSampleRate > 0))
    {
        double cutoff = std::min((double) settings.m_rfBandwidth / 2.2, (double) m_channelSampleRate * 0.45);

        if (cutoff > 0.0)
        {
            m_interpolator.create(16, m_channelSampleRate, cutoff);
            m_interpolatorDistanceRemain = 0;
            m_interpolatorDistance = 1.0f;
        }
    }

    if ((settingsKeys.contains("audioMute") || force) && settings.m_audioMute && !m_settings.m_audioMute) {
        m_audioWriter.flush(); // play what is held back before muting
    }

    if (force) {
        m_settings = settings;
    } else {
        m_settings.applySettings(settingsKeys, settings);
    }
}

void TetraDemodSink::applyAudioSampleRate(int sampleRate)
{
    if (sampleRate < 0)
    {
        qWarning("TetraDemodSink::applyAudioSampleRate: invalid sample rate: %d", sampleRate);
        return;
    }

    qDebug("TetraDemodSink::applyAudioSampleRate: audio rate: %d", sampleRate);
    m_audioRateConverter.setRates(8000, sampleRate, 4000.0);
    m_audioWriter.setSampleRate(sampleRate); // FIFO and 20 ms blocks: only when the rate changes
    m_audioSampleRate = sampleRate;

    if (m_channel)
    {
        QList<ObjectPipe*> pipes;
        MainCore::instance()->getMessagePipes().getMessagePipes(m_channel, "reportdemod", pipes);

        for (const auto& pipe : pipes)
        {
            MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);

            if (messageQueue)
            {
                MainCore::MsgChannelDemodReport *msg = MainCore::MsgChannelDemodReport::create(m_channel, sampleRate);
                messageQueue->push(msg);
            }
        }
    }
}

void TetraDemodSink::getMagSqLevels(double& avg, double& peak, int& nbSamples)
{
    if (m_magsqCount > 0)
    {
        m_magsq = m_magsqSum / m_magsqCount;
        m_magSqLevelStore.m_magsq = m_magsq;
        m_magSqLevelStore.m_magsqPeak = m_magsqPeak;
    }

    avg = m_magSqLevelStore.m_magsq;
    peak = m_magSqLevelStore.m_magsqPeak;
    nbSamples = m_magsqCount == 0 ? 1 : m_magsqCount;

    m_magsqSum = 0.0f;
    m_magsqPeak = 0.0f;
    m_magsqCount = 0;
}

void TetraDemodSink::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end)
{
    if ((m_channelSampleRate <= 0) || !m_modem.isUsable()) {
        return;
    }

    for (SampleVector::const_iterator it = begin; it != end; ++it)
    {
        Complex c(it->real(), it->imag());
        c *= m_nco.nextIQ();

        Real re = c.real() / SDR_RX_SCALED;
        Real im = c.imag() / SDR_RX_SCALED;
        Real magsq = re*re + im*im;

        m_magsqSum += magsq;

        if (magsq > m_magsqPeak) {
            m_magsqPeak = magsq;
        }

        m_magsqCount++;

        if (m_settings.m_rfBandwidth > 0.0f)
        {
            Complex cf;

            if (m_interpolator.decimate(&m_interpolatorDistanceRemain, c, &cf))
            {
                m_interpolatorDistanceRemain += m_interpolatorDistance;
                c = cf;
            }
            else
            {
                continue;
            }
        }

        m_modem.push(std::complex<float>((float) (c.real() / SDR_RX_SCALED), (float) (c.imag() / SDR_RX_SCALED)));
    }
}

void TetraDemodSink::processSoftBits(const int8_t *soft, size_t count)
{
    if (count > 0)
    {
        tetra_tmo_push_soft(&m_rx, soft, count);
        m_crcOk = tetra_tmo_crc_ok(&m_rx);
    }
}

void TetraDemodSink::eventCallback(void *user, const struct tetra_event *ev)
{
    static_cast<TetraDemodSink*>(user)->handleEvent(ev);
}

void TetraDemodSink::reportMessage(Message *msg)
{
    if (m_demodInputMessageQueue) {
        m_demodInputMessageQueue->push(msg);
    } else {
        delete msg;
    }
}

void TetraDemodSink::handleTraffic(const struct tetra_traffic *traffic)
{
    struct tetra_speech sp = {};

    tetra_speech_decode(&m_speechWs, traffic, &sp);

    for (int f = 0; f < 2; f++)
    {
        int16_t pcm[OA_FRAME_SAMPLES];

        oa_dec_frame(&m_acelpDec, sp.bits[f], sp.bfi[f] ? 1 : 0, pcm);

        if (sp.bfi[f]) {
            m_framesBad++;
        } else {
            m_framesDecoded++;
        }

        if (!m_settings.m_audioMute && (m_audioSampleRate > 0))
        {
            float volume = m_settings.m_volume;

            for (int i = 0; i < OA_FRAME_SAMPLES; i++)
            {
                long s = std::lround((double) pcm[i] * volume);

                if (s > 32767) {
                    s = 32767;
                } else if (s < -32768) {
                    s = -32768;
                }

                AudioSample audioSample;
                audioSample.l = (qint16) s;
                audioSample.r = audioSample.l;
                m_audioRateConverter.push(audioSample, m_audioWriter);
            }
        }
    }
}

void TetraDemodSink::handleEvent(const struct tetra_event *ev)
{
    switch (ev->type)
    {
    case TETRA_EV_SYNC:
    {
        bool locked = ev->u.sync.locked;

        if (locked != m_locked)
        {
            m_locked = locked;

            if (!locked) {
                m_audioWriter.flush(); // play the tail of the last audio block
            }

            reportMessage(TetraDemod::MsgReportInfo::create(
                locked ? QStringLiteral("SYNC acquired") : QStringLiteral("SYNC lost")
            ));
        }
        break;
    }
    case TETRA_EV_CELL:
    {
        const struct tetra_cell *c = ev->u.cell;

        reportMessage(TetraDemod::MsgReportCell::create(
            c->mcc,
            c->mnc,
            c->colour_code,
            c->have_sysinfo ? c->location_area : 0,
            c->have_sysinfo ? c->dl_freq_hz : 0,
            c->have_sysinfo ? c->ul_freq_hz : 0,
            c->have_sysinfo,
            c->air_encryption
        ));
        break;
    }
    case TETRA_EV_CALL:
    {
        const struct tetra_call *k = &ev->u.call;

        reportMessage(TetraDemod::MsgReportCall::create(
            timeString(ev),
            callStateName(k->what),
            (int) k->call_id,
            QString::number(k->src_ssi),
            QString::number(k->dst_ssi),
            k->group,
            k->encrypted,
            (unsigned int) k->timeslots,
            (int) k->cause
        ));
        break;
    }
    case TETRA_EV_SDS:
    {
        const struct tetra_sds *sds = &ev->u.sds;
        QString text;

        if (sds->type == TETRA_SDS_STATUS)
        {
            text = QString("status %1").arg(sds->status);
        }
        else if (sds->type == TETRA_SDS_UDD4)
        {
            struct tetra_sds_text t;
            char txt[512];
            bool haveText = false;

            if (tetra_sds_parse_text(sds, &t) == 0)
            {
                const int len = tetra_sds_text_utf8(&t, txt, sizeof(txt));

                if (len >= 0)
                {
                    const QString decoded = QString::fromUtf8(txt, len);

                    if (isPrintableSdsText(decoded))
                    {
                        text = decoded;
                        haveText = true;
                    }
                }
            }

            if (!haveText)
            {
                struct tetra_lip lip;
                struct tetra_sds_location l;

                if (tetra_sds_parse_lip(sds, &lip) == 0)
                {
                    if (lip.has_position)
                    {
                        text = QString("LIP lat %1 lon %2")
                            .arg((double) lip.lat_e7 / 1e7, 0, 'f', 7)
                            .arg((double) lip.lon_e7 / 1e7, 0, 'f', 7);
                    }
                    else
                    {
                        text = QStringLiteral("LIP report");
                    }
                }
                else if ((tetra_sds_parse_location(sds, &l) == 0) &&
                         (l.coding == TETRA_LCS_NMEA) &&
                         (tetra_sds_location_ascii(&l, txt, sizeof(txt)) >= 0))
                {
                    text = QString::fromLatin1(txt);
                }
                else
                {
                    text = sdsUddText(4, sds->data, sds->nbits);
                }
            }
        }
        else
        {
            text = sdsUddText((int) sds->type + 1, sds->data, sds->nbits);
        }

        if (!sds->complete) {
            text += QStringLiteral(" (incomplete)");
        }

        reportMessage(TetraDemod::MsgReportSDS::create(
            QString::number(sds->src_ssi),
            QString::number(sds->dst_ssi),
            text
        ));
        break;
    }
    case TETRA_EV_TRAFFIC:
        handleTraffic(&ev->u.traffic);
        break;
    case TETRA_EV_NETWORK:
    {
        const struct tetra_network *n = ev->u.network;

        reportMessage(TetraDemod::MsgReportInfo::create(
            QString("Network: %1 neighbour(s), load %2").arg(n->nneighbours).arg(n->load)
        ));
        break;
    }
    case TETRA_EV_MM:
    {
        const struct tetra_mm *mm = ev->u.mm;

        reportMessage(TetraDemod::MsgReportInfo::create(
            QString("MM: SSI %1 type %2").arg(mm->ssi).arg((int) mm->type)
        ));
        break;
    }
    case TETRA_EV_CHANNEL:
    {
        const struct tetra_channel *ch = &ev->u.channel;

        reportMessage(TetraDemod::MsgReportInfo::create(
            QString("DMO channel: state %1 master %2").arg((int) ch->state).arg(ch->master_ssi)
        ));
        break;
    }
    case TETRA_EV_PRESENCE:
    {
        const struct tetra_presence *p = &ev->u.presence;

        reportMessage(TetraDemod::MsgReportInfo::create(
            QString("DMO presence: relay %1 state %2").arg(p->relay_addr).arg((int) p->state)
        ));
        break;
    }
    case TETRA_EV_PDU:
    {
        const struct tetra_pdu *p = &ev->u.pdu;

        reportMessage(TetraDemod::MsgReportInfo::create(
            QString("PDU: proto %1 type %2 addr %3 %4 bits%5")
                .arg((int) p->proto)
                .arg((int) p->type)
                .arg(p->addr)
                .arg(p->nbits)
                .arg(p->encrypted ? QStringLiteral(" (encrypted)") : QString())
        ));
        break;
    }
    case TETRA_EV_SIGNAL:
        reportMessage(TetraDemod::MsgReportInfo::create(QStringLiteral("Signal detected")));
        break;
    default:
        break;
    }
}
