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

#ifndef INCLUDE_CELLULARRXBASEBAND_H
#define INCLUDE_CELLULARRXBASEBAND_H

#include <complex>
#include <memory>
#include <vector>

#include <QMutex>
#include <QObject>

#include "dsp/samplesinkfifo.h"
#include "dsp/scopevis.h"

#include "carrierradio.h"

class ChannelAPI;

// The receiver of all carriers of the stream, in its own thread: the samples of the device go
// through a FIFO, the carriers are demodulated, and every block of 10 ms goes as one batch to the
// consumers of the "cellular" pipe of the channel (the controller).
class CellularRxBaseband : public QObject
{
    Q_OBJECT
public:
    struct Status
    {
        double sampleRate = 0.0;
        bool supported = false;
        uint64_t samples = 0;           // audio samples per carrier handed out
        uint64_t batches = 0;
        std::vector<modemcellular::CarrierTuning> carriers;
        std::vector<float> levels;      // dB of full scale, last block
    };

    explicit CellularRxBaseband(ChannelAPI *channel);
    ~CellularRxBaseband() override;

    void reset();
    void startWork();
    void stopWork();
    bool isRunning() const { return m_running; }
    void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end);

    // from the thread of the channel
    void setSampleRate(int sampleRate);
    void setCarriers(const std::vector<modemcellular::CarrierTuning>& carriers);
    Status status() const;

    // The scope: the signals of one carrier to its two channels, at the carrier rate (48 kHz).
    // carrier -1: off (the receiver taps nothing).
    enum ScopeSignal
    {
        ScopeI,             // the carrier's samples after its channel filter, full scale 1
        ScopeQ,
        ScopeMagSq,
        ScopeFm,            // the discriminator: 1 = 10 kHz deviation
        ScopeSignalCount
    };
    static QString scopeSignalName(int signal);
    void setScope(int carrier, int signal1, int signal2);
    ScopeVis *getScopeSink() { return &m_scopeSink; }

private Q_SLOTS:
    void handleData();

private:
    void sendBatch(const modemcellular::CarrierBatch& batch);
    void makeReceiver();
    void applyScope();          // under the lock: the tap of the receiver as the scope is set
    static float scopeValue(int signal, const std::complex<float>& base, float hz);
    void publishStatus();
    void applyPending();        // under the lock: the carriers and the scope set meanwhile
    void setCarriersLocked(const std::vector<modemcellular::CarrierTuning>& carriers);
    void setScopeLocked(int carrier, int signal1, int signal2);

    ChannelAPI *m_channel;
    SampleSinkFifo m_sampleFifo;
    std::unique_ptr<modemcellular::CarrierReceiver> m_receiver;
    std::vector<modemcellular::CarrierTuning> m_carriers;
    std::vector<std::complex<float>> m_buffer;
    std::vector<float> m_levels;
    int m_sampleRate;
    uint64_t m_batches;
    bool m_running;
    mutable QMutex m_mutex;
    // what status() returns: published under the lock above, read under its own lock, so that
    // the GUI does not wait for the demodulation of a whole FIFO
    Status m_status;
    mutable QMutex m_statusMutex;
    ScopeVis m_scopeSink;
    int m_scopeCarrier = -1;
    int m_scopeSignal1 = ScopeI;
    int m_scopeSignal2 = ScopeQ;
    ComplexVector m_scopeBuffer;
    // Carriers and scope given while the demodulation holds the lock: kept here and taken before
    // its next piece, so that the caller (the thread of the channel, the GUI) never waits for it.
    // A receiver slower than the samples would otherwise hold the lock for good.
    QMutex m_pendingMutex;
    bool m_carriersPending = false;
    std::vector<modemcellular::CarrierTuning> m_pendingCarriers;
    bool m_scopePending = false;
    int m_pendingScope[3] = {-1, ScopeI, ScopeQ};
};

#endif // INCLUDE_CELLULARRXBASEBAND_H
