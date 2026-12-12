///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2019 Edouard Griffiths, F4EXB                                   //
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

#include <algorithm>

#include <QByteArray>
#include <QDebug>

#include "channel/channelapi.h"
#include "maincore.h"
#include "pipes/messagepipes.h"
#include "util/messagequeue.h"

#include "carrierwire.h"

#include "cellularrxbaseband.h"

CellularRxBaseband::CellularRxBaseband(ChannelAPI *channel) :
    m_channel(channel),
    m_sampleRate(0),
    m_batches(0),
    m_running(false)
{
    m_sampleFifo.setSize(SampleSinkFifo::getSizePolicy(960000));
    m_scopeSink.setNbStreams(1);
    m_scopeBuffer.reserve(4800);
}

QString CellularRxBaseband::scopeSignalName(int signal)
{
    static const char *const names[ScopeSignalCount] = {"I", "Q", "MagSq", "FM (1 = 10 kHz)"};
    return (signal >= 0 && signal < ScopeSignalCount) ? QString(names[signal]) : QString();
}

float CellularRxBaseband::scopeValue(int signal, const std::complex<float>& base, float hz)
{
    switch (signal)
    {
    case ScopeI: return base.real();
    case ScopeQ: return base.imag();
    case ScopeMagSq: return std::norm(base);
    case ScopeFm: return hz / 10000.0f;
    default: break;
    }
    return 0.0f;
}

void CellularRxBaseband::setScope(int carrier, int signal1, int signal2)
{
    // never waits for the demodulation: kept, and taken now if the lock is free, else before its
    // next piece (always through the kept value: a direct set could be overwritten by an older
    // one still kept)
    {
        QMutexLocker pendingLocker(&m_pendingMutex);
        m_pendingScope[0] = carrier;
        m_pendingScope[1] = signal1;
        m_pendingScope[2] = signal2;
        m_scopePending = true;
    }
    if (m_mutex.tryLock())
    {
        applyPending();
        m_mutex.unlock();
    }
}

// under the lock
void CellularRxBaseband::setScopeLocked(int carrier, int signal1, int signal2)
{
    m_scopeCarrier = carrier;
    m_scopeSignal1 = signal1;
    m_scopeSignal2 = signal2;
    applyScope();
}

// under the lock: what was set while the lock was held
void CellularRxBaseband::applyPending()
{
    std::vector<modemcellular::CarrierTuning> carriers;
    bool carriersPending;
    int scope[3];
    bool scopePending;
    {
        QMutexLocker pendingLocker(&m_pendingMutex);
        carriersPending = m_carriersPending;
        scopePending = m_scopePending;
        if (carriersPending) {
            carriers.swap(m_pendingCarriers);
        }
        std::copy(m_pendingScope, m_pendingScope + 3, scope);
        m_carriersPending = false;
        m_scopePending = false;
    }
    if (carriersPending) {
        setCarriersLocked(carriers);
    }
    if (scopePending) {
        setScopeLocked(scope[0], scope[1], scope[2]);
    }
}

// under the lock: the chosen carrier's samples, two signals as the I and Q of the scope, in blocks
// of 10 ms; the receiver taps nothing while the scope is off
void CellularRxBaseband::applyScope()
{
    if (!m_receiver) {
        return;
    }
    if (m_scopeCarrier < 0 || m_scopeCarrier >= static_cast<int>(m_carriers.size()))
    {
        m_receiver->setTap(-1, nullptr);
        return;
    }
    const int signal1 = m_scopeSignal1;
    const int signal2 = m_scopeSignal2;
    m_scopeBuffer.clear();
    m_receiver->setTap(m_scopeCarrier, [this, signal1, signal2](const std::complex<float>* base, const float* hz, size_t count) {
        for (size_t i = 0; i < count; i++)
        {
            m_scopeBuffer.push_back(Complex(scopeValue(signal1, base[i], hz[i]), scopeValue(signal2, base[i], hz[i])));
            if (m_scopeBuffer.size() == 480)
            {
                std::vector<ComplexVector::const_iterator> vbegin;
                vbegin.push_back(m_scopeBuffer.begin());
                m_scopeSink.feed(vbegin, static_cast<int>(m_scopeBuffer.size()));
                m_scopeBuffer.clear();
            }
        }
    });
}

CellularRxBaseband::~CellularRxBaseband()
{
}

void CellularRxBaseband::reset()
{
    QMutexLocker mutexLocker(&m_mutex);
    m_sampleFifo.reset();
}

void CellularRxBaseband::startWork()
{
    QMutexLocker mutexLocker(&m_mutex);
    QObject::connect(
        &m_sampleFifo,
        &SampleSinkFifo::dataReady,
        this,
        &CellularRxBaseband::handleData,
        Qt::QueuedConnection
    );
    m_running = true;
}

void CellularRxBaseband::stopWork()
{
    QMutexLocker mutexLocker(&m_mutex);
    QObject::disconnect(
        &m_sampleFifo,
        &SampleSinkFifo::dataReady,
        this,
        &CellularRxBaseband::handleData
    );
    m_running = false;
}

void CellularRxBaseband::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end)
{
    m_sampleFifo.write(begin, end);
}

void CellularRxBaseband::setSampleRate(int sampleRate)
{
    QMutexLocker mutexLocker(&m_mutex);

    if (sampleRate == m_sampleRate && m_receiver) {
        return;
    }
    m_sampleRate = sampleRate;
    if (sampleRate > 0) {
        m_sampleFifo.setSize(SampleSinkFifo::getSizePolicy(sampleRate));
    }
    makeReceiver();
}

void CellularRxBaseband::setCarriers(const std::vector<modemcellular::CarrierTuning>& carriers)
{
    // never waits for the demodulation: kept, and taken now if the lock is free, else before its
    // next piece (always through the kept value: a direct set could be overwritten by an older
    // one still kept)
    {
        QMutexLocker pendingLocker(&m_pendingMutex);
        m_pendingCarriers = carriers;
        m_carriersPending = true;
    }
    if (m_mutex.tryLock())
    {
        applyPending();
        m_mutex.unlock();
    }
}

// under the lock
void CellularRxBaseband::setCarriersLocked(const std::vector<modemcellular::CarrierTuning>& carriers)
{
    m_carriers = carriers;
    m_levels.assign(carriers.size(), -100.0f);
    if (m_receiver)
    {
        m_receiver->setCarriers(carriers);
        applyScope();               // the carrier may be gone
    }
    publishStatus();
}

// under the lock
void CellularRxBaseband::makeReceiver()
{
    m_receiver.reset();
    if (modemcellular::CarrierRadio::rateSupported(m_sampleRate))
    {
        m_receiver = std::make_unique<modemcellular::CarrierReceiver>(m_sampleRate);
        m_receiver->setCarriers(m_carriers);
        m_receiver->setBatchHandler([this](const modemcellular::CarrierBatch& batch) { sendBatch(batch); });
        applyScope();
    }
    publishStatus();
}

// under the lock
void CellularRxBaseband::publishStatus()
{
    QMutexLocker statusLocker(&m_statusMutex);

    m_status.sampleRate = m_sampleRate;
    m_status.supported = modemcellular::CarrierRadio::rateSupported(m_sampleRate);
    m_status.samples = m_receiver ? m_receiver->samples() : 0;
    m_status.batches = m_batches;
    m_status.carriers = m_carriers;
    m_status.levels = m_levels;
}

CellularRxBaseband::Status CellularRxBaseband::status() const
{
    QMutexLocker statusLocker(&m_statusMutex);

    return m_status;
}

// under the lock, in the thread of the baseband
void CellularRxBaseband::sendBatch(const modemcellular::CarrierBatch& batch)
{
    m_batches++;
    if (batch.levels.size() == m_levels.size()) {
        m_levels = batch.levels;
    }
    publishStatus();

    QList<ObjectPipe*> pipes;
    MainCore::instance()->getMessagePipes().getMessagePipes(m_channel, "cellular", pipes);
    if (pipes.isEmpty()) {
        return;
    }

    const std::vector<uint8_t> wire = modemcellular::encodeBatch(batch);
    const QByteArray packet(reinterpret_cast<const char*>(wire.data()), static_cast<int>(wire.size()));

    for (ObjectPipe *pipe : pipes)
    {
        MessageQueue *messageQueue = qobject_cast<MessageQueue*>(pipe->m_element);

        if (messageQueue) {
            messageQueue->push(MainCore::MsgPacket::create(m_channel, packet));
        }
    }
}

// The samples there now, in pieces of about 20 ms with the lock free between them: a receiver
// slower than the samples loses them at the FIFO (it overflows, and says so), it does not keep
// the lock for good. Samples that come meanwhile are the next call's (dataReady again).
void CellularRxBaseband::handleData()
{
    unsigned int left = m_sampleFifo.fill();

    while (left > 0)
    {
        QMutexLocker mutexLocker(&m_mutex);
        applyPending();

        SampleVector::iterator part1begin;
        SampleVector::iterator part1end;
        SampleVector::iterator part2begin;
        SampleVector::iterator part2end;

        const unsigned int piece = std::min(left, static_cast<unsigned int>(std::max(m_sampleRate / 50, 960)));
        const std::size_t count = m_sampleFifo.readBegin(piece, &part1begin, &part1end, &part2begin, &part2end);
        if (count == 0) {
            break;
        }

        for (int part = 0; part < 2; part++)
        {
            const SampleVector::iterator begin = part == 0 ? part1begin : part2begin;
            const SampleVector::iterator end = part == 0 ? part1end : part2end;

            if (begin == end || !m_receiver) {
                continue;
            }
            m_buffer.resize(static_cast<size_t>(end - begin));
            size_t i = 0;
            for (SampleVector::iterator it = begin; it != end; ++it, ++i)
            {
                m_buffer[i] = std::complex<float>(
                    static_cast<float>(it->m_real) / SDR_RX_SCALEF,
                    static_cast<float>(it->m_imag) / SDR_RX_SCALEF);
            }
            m_receiver->feed(m_buffer.data(), m_buffer.size());
        }

        m_sampleFifo.readCommit(static_cast<unsigned int>(count));
        left -= std::min(left, static_cast<unsigned int>(count));
    }
}
