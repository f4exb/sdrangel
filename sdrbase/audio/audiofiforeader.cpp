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

#include <cmath>
#include <algorithm>
#include <limits>

#include "dsp/dsptypes.h"
#include "audiofifo.h"
#include "audiofiforeader.h"

namespace {

const double kFitSeconds = 60.0;            // clock rates: straight line fits weighted over the last minute
const double kFitMinSeconds = 10.0;
const double kSlewPerSecond = 20e-6;        // the ratio moves by 20 ppm per second (no audible wobble)
const double kSlewSeconds = 10.0;           // plus a tenth of a larger difference per second (a smooth glide)
const int64_t kSettledMs = 500;             // a FIFO that stopped growing for longer than any write interval
const int64_t kOutputStallMs = 500;         // the output did not read for that long: what it held meanwhile is late
const int64_t kBlockMs = 10000;             // reserve checked on its lowest value over 10 s
const double kBand = 0.5;                   // no correction while the reserve is within +-50 %
const double kCorrectionSeconds = 60.0;     // a reserve error is removed over a minute
const double kCorrectionLimit = 1e-4;       // +-100 ppm near the reserve: the output clock against the time stamps
const double kRatioLimit = 1e-2;            // +-1 %: a source paced by a timer can be that far off
const double kPi = 3.14159265358979323846;

double besselI0(double x)
{
    double sum = 1.0, term = 1.0;

    for (int k = 1; k < 50; k++)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;

        if (term < 1e-12 * sum) {
            break;
        }
    }

    return sum;
}

} // namespace

void AudioFifoReader::LineFit::clear()
{
    m_s0 = m_st = m_sy = m_stt = m_sty = 0.0;
    m_tRef = m_yRef = m_tFirst = 0.0;
    m_any = false;
}

void AudioFifoReader::LineFit::add(double t, double y, double memory)
{
    if (!m_any)
    {
        m_tRef = t;
        m_yRef = y;
        m_tFirst = t;
        m_s0 = 1.0;
        m_st = m_sy = m_stt = m_sty = 0.0;
        m_any = true;
        return;
    }

    // move the origin to the new point (keeps the sums small), then forget old points
    double dt = t - m_tRef;
    double dy = y - m_yRef;
    m_sty = m_sty - dt * m_sy - dy * m_st + dt * dy * m_s0;
    m_stt = m_stt - 2.0 * dt * m_st + dt * dt * m_s0;
    m_st -= dt * m_s0;
    m_sy -= dy * m_s0;
    m_tRef = t;
    m_yRef = y;
    double k = std::exp(-dt / memory);
    m_s0 = m_s0 * k + 1.0;
    m_st *= k;
    m_sy *= k;
    m_stt *= k;
    m_sty *= k;
}

bool AudioFifoReader::LineFit::slope(double& s) const
{
    double den = m_s0 * m_stt - m_st * m_st;

    if (!m_any || (den <= 0.0)) {
        return false;
    }

    s = (m_s0 * m_sty - m_st * m_sy) / den;
    return true;
}

const std::vector<float>& AudioFifoReader::coefficients()
{
    // Windowed sinc (Kaiser beta 9, cutoff 0.45 fs) per phase; m_phases + 1 rows for the interpolation
    static const std::vector<float> table = [] {
        const double fc = 0.45;
        const double beta = 9.0;
        const int half = m_taps / 2;
        std::vector<float> t((m_phases + 1) * m_taps);

        for (int p = 0; p <= m_phases; p++)
        {
            double frac = (double) p / m_phases;
            double sum = 0.0;
            std::vector<double> row(m_taps);

            for (int k = 0; k < m_taps; k++)
            {
                double x = (k - (half - 1)) - frac; // tap k is input frame floor(position) - (half - 1) + k
                double s = (x == 0.0) ? 2.0 * fc : std::sin(2.0 * kPi * fc * x) / (kPi * x);
                double r = x / half;
                double w = (std::fabs(r) < 1.0) ? besselI0(beta * std::sqrt(1.0 - r * r)) / besselI0(beta) : 0.0;
                row[k] = s * w;
                sum += row[k];
            }

            for (int k = 0; k < m_taps; k++) {
                t[p * m_taps + k] = (float) (row[k] / sum);
            }
        }

        return t;
    }();

    return table;
}

AudioFifoReader::AudioFifoReader(AudioFifo *fifo, unsigned int sampleRate) :
    m_fifo(fifo),
    m_sampleRate(0),
    m_sinkBufferFrames(0)
{
    m_stalls = 0;
    reset(sampleRate);
}

void AudioFifoReader::reset(unsigned int sampleRate)
{
    unsigned int newRate = sampleRate > 0 ? sampleRate : 48000;

    // the output starts again at another rate: what the FIFO holds was written for the old one. Its producer drops it
    // too once it is told the new rate, but a sink that pulls at once would start on it
    if ((m_sampleRate != 0) && (newRate != m_sampleRate)) {
        m_fifo->drain(m_fifo->fill());
    }

    m_sampleRate = newRate;
    m_reserve = (double) m_reserveMs * m_sampleRate / 1000.0;
    m_started = false;
    m_lastUpdateMs = -1;
    m_ratio = 1.0;
    m_drift = 0.0;
    m_correction = 0.0;
    m_inputTotal = 0.0;
    m_refusedBase = m_fifo->getRefused();
    m_lastRefused = m_refusedBase;
    m_inputFit.clear();
    m_startMs = 0;
    m_lastRatioMs = 0;
    m_lastFifoFill = 0;
    m_maxArrival = 0;
    m_lastArrivalMs = -1;
    m_blockStartMs = 0;
    m_blockMin = std::numeric_limits<double>::infinity();
    m_afterOutputStall = false;
    clearHistory();
    resetStatus();
}

void AudioFifoReader::resetStatus()
{
    m_statMin = std::numeric_limits<double>::infinity();
    m_statMax = 0.0;
}

void AudioFifoReader::clearHistory()
{
    const int half = m_taps / 2;
    m_history.assign(2 * (half - 1), 0.0f); // half - 1 silent frames ahead of the first audio frame
    m_historyFrames = half - 1;
    m_position = half - 1;
}

double AudioFifoReader::reserveFrames() const
{
    return (m_historyFrames - m_position) + m_fifo->fill();
}

void AudioFifoReader::update(int64_t nowMs)
{
    if (nowMs == m_lastUpdateMs) { // once per pull: the sink may read several times in the same pull
        return;
    }

    int64_t sinceLastMs = m_lastUpdateMs >= 0 ? nowMs - m_lastUpdateMs : 0;
    // the first look after a reset (an output start): what the FIFO holds came before it, not in one write. A sink that
    // pulls at once when started sees what its producer wrote for the old output, before the producer drops it
    bool firstLook = m_lastUpdateMs < 0;
    m_lastUpdateMs = nowMs;

    bool outputStalled = sinceLastMs >= kOutputStallMs;
    unsigned int fifoFill = m_fifo->fill();
    uint64_t refused = m_fifo->getRefused(); // offered while the FIFO was full: the producer made it all the same

    if (fifoFill > m_lastFifoFill) // audio arrived since the last look
    {
        if (!outputStalled && !firstLook) { // what piled up while the output stalled (or before it started) is not one write
            m_maxArrival = std::max(m_maxArrival, fifoFill - m_lastFifoFill);
        }

        m_lastArrivalMs = nowMs;
    }

    // input clock: total offered (taken, in the FIFO and refused), right after arrivals (no write pattern in it)
    if (m_started && ((fifoFill > m_lastFifoFill) || (refused > m_lastRefused))) {
        m_inputFit.add((nowMs - m_startMs) / 1000.0, m_inputTotal + fifoFill + (double) (refused - m_refusedBase), kFitSeconds);
    }

    m_lastFifoFill = fifoFill;
    m_lastRefused = refused;

    if (!m_started)
    {
        // start with enough to fill the sink's buffer, keep the reserve after it and bridge the largest write interval,
        // or with what a producer that writes only what is played (a file player) has put ahead once it stops adding
        bool full = fifoFill >= m_reserve + m_sinkBufferFrames + m_maxArrival;
        bool settled = (fifoFill >= m_reserve) && (m_lastArrivalMs >= 0) && (nowMs - m_lastArrivalMs >= kSettledMs);

        if ((full || settled) && !firstLook) // not on what came before the start alone
        {
            m_started = true;
            m_startMs = nowMs;
            m_lastRatioMs = nowMs;
            m_blockStartMs = nowMs;
            m_blockMin = std::numeric_limits<double>::infinity();
            m_inputFit.clear();
        }

        return;
    }

    if (outputStalled) // play fresh audio now, not what piled up meanwhile (the sink kept its own buffer)
    {
        double excess = reserveFrames() - (m_reserve + m_maxArrival); // the reserve and the largest write

        if (excess > 0.0)
        {
            uint32_t drained = m_fifo->drain((uint32_t) std::min(excess, (double) fifoFill));
            m_inputTotal += drained;
            m_lastFifoFill = m_fifo->fill();
        }

        m_blockStartMs = nowMs;
        m_blockMin = std::numeric_limits<double>::infinity();
        m_correction = 0.0;
        m_afterOutputStall = true; // the rest (up to one write, by where in the write cycle it came) at the block's end
    }

    double fill = reserveFrames();
    m_blockMin = std::min(m_blockMin, fill);
    m_statMin = std::min(m_statMin, fill);
    m_statMax = std::max(m_statMax, fill);

    // the producer's rate against the nominal output rate; the output's own clock error (against the clock of the
    // time stamps) is left to the reserve correction: a fit of what was played would follow the output's stalls
    double inRate;

    if (m_inputFit.slope(inRate) && (m_inputFit.span() >= kFitMinSeconds)) {
        m_drift = inRate / m_sampleRate - 1.0;
    }

    if (nowMs - m_blockStartMs >= kBlockMs) // reserve kept within its band
    {
        double e = m_blockMin - m_reserve;
        m_blockStartMs = nowMs;
        m_blockMin = std::numeric_limits<double>::infinity();
        bool afterOutputStall = m_afterOutputStall;
        m_afterOutputStall = false;

        // far too much (the output stalled), or more than the band left by an output stall: drop to the reserve once
        if ((e > std::max(4.0 * m_reserve, 0.5 * m_sampleRate)) || (afterOutputStall && (e > kBand * m_reserve)))
        {
            m_inputTotal += m_fifo->drain((uint32_t) e);
            m_correction = 0.0;
        }
        else if (std::fabs(e) > kBand * m_reserve)
        {
            // near: slowly, as much as an output clock error; beyond twice the reserve: that part removed in a minute,
            // on top (continuous: a little more reserve never jumps the correction)
            double a = std::fabs(e);
            double c = std::max(std::min(a / (m_sampleRate * kCorrectionSeconds), kCorrectionLimit),
                                (a - 2.0 * m_reserve) / (m_sampleRate * kCorrectionSeconds));
            m_correction = std::copysign(std::min(c, kRatioLimit), e);
        }
        else
        {
            m_correction = 0.0;
        }
    }

    double target = 1.0 + std::max(-kRatioLimit, std::min(kRatioLimit, m_drift + m_correction));
    double dt = std::max<int64_t>(nowMs - m_lastRatioMs, 0) / 1000.0;
    double step = (kSlewPerSecond + std::fabs(target - m_ratio) / kSlewSeconds) * dt;
    m_ratio = std::max(m_ratio - step, std::min(m_ratio + step, target));
    m_lastRatioMs = nowMs;
}

unsigned int AudioFifoReader::available() const
{
    if (!m_started) {
        return 0;
    }

    const int half = m_taps / 2;
    double inputFrames = (double) m_historyFrames + m_fifo->fill();
    double room = inputFrames - half - 1 - m_position; // last output position must have half taps after it

    if (room < 0.0) {
        return 0;
    }

    return (unsigned int) (room / m_ratio) + 1;
}

void AudioFifoReader::fetch(unsigned int nbFrames)
{
    if (nbFrames == 0) {
        return;
    }

    if (m_readBuffer.size() < 2 * nbFrames) {
        m_readBuffer.resize(2 * nbFrames);
    }

    unsigned int got = m_fifo->read((quint8*) m_readBuffer.data(), nbFrames);
    m_history.resize(2 * (m_historyFrames + got));

    for (unsigned int i = 0; i < 2 * got; i++) {
        m_history[2 * m_historyFrames + i] = m_readBuffer[i];
    }

    m_historyFrames += got;
    m_inputTotal += got;
}

void AudioFifoReader::mix(int32_t *mix, unsigned int nbFrames)
{
    if (nbFrames == 0) {
        return;
    }

    const int half = m_taps / 2;
    const std::vector<float>& coeffs = coefficients();
    double last = m_position + (nbFrames - 1) * m_ratio;
    unsigned int needed = (unsigned int) std::floor(last) + half + 1;

    if (needed > m_historyFrames) {
        fetch(needed - m_historyFrames);
    }

    for (unsigned int j = 0; j < nbFrames; j++)
    {
        unsigned int i = (unsigned int) m_position;

        if (i + half >= m_historyFrames) { // FIFO had less than available() said: no more output
            break;
        }

        double phase = (m_position - i) * m_phases;
        int p0 = (int) phase;
        float a = (float) (phase - p0);
        const float *c0 = &coeffs[p0 * m_taps];
        const float *c1 = c0 + m_taps;
        const float *x = &m_history[2 * (i - (half - 1))];
        float l = 0.0f, r = 0.0f;

        for (int k = 0; k < m_taps; k++)
        {
            float c = c0[k] + a * (c1[k] - c0[k]);
            l += c * x[2 * k];
            r += c * x[2 * k + 1];
        }

        mix[2 * j] += (int32_t) std::lrint(l);
        mix[2 * j + 1] += (int32_t) std::lrint(r);
        m_position += m_ratio;
    }

    m_lastFifoFill = m_fifo->fill();
    // keep half - 1 frames before the next position
    int drop = (int) m_position - (half - 1);

    if (drop > 0)
    {
        m_history.erase(m_history.begin(), m_history.begin() + 2 * drop);
        m_historyFrames -= drop;
        m_position -= drop;
    }
}

void AudioFifoReader::stall()
{
    m_started = false;
    m_lastArrivalMs = -1;
    m_stalls++;
    m_correction = 0.0; // the clock difference is kept for the next start
    m_inputTotal = 0.0;
    m_refusedBase = m_fifo->getRefused();
    m_lastRefused = m_refusedBase;
    m_inputFit.clear();
    m_afterOutputStall = false;
    clearHistory();
}

AudioFifoMixer::AudioFifoMixer() :
    m_sampleRate(48000),
    m_sinkBufferFrames(0),
    m_waitLimitMs(200),
    m_waitStartMs(-1),
    m_minBlock(960)
{}

AudioFifoMixer::~AudioFifoMixer()
{
    for (auto reader : m_readers) {
        delete reader;
    }
}

void AudioFifoMixer::setSampleRate(unsigned int sampleRate)
{
    m_sampleRate = sampleRate > 0 ? sampleRate : 48000;
    m_minBlock = m_sampleRate / 50; // 20 ms
    m_waitStartMs = -1;

    for (auto reader : m_readers) {
        reader->reset(m_sampleRate);
    }
}

void AudioFifoMixer::setSinkBuffer(unsigned int frames)
{
    m_sinkBufferFrames = frames;
    // a late FIFO is waited for while the sink still has audio: its buffer less two 20 ms periods
    m_waitLimitMs = std::max(20, (int) ((uint64_t) frames * 1000 / m_sampleRate) - 40);

    for (auto reader : m_readers) {
        reader->setSinkBufferFrames(frames);
    }
}

void AudioFifoMixer::addFifo(AudioFifo *fifo)
{
    if (std::any_of(m_readers.begin(), m_readers.end(), [fifo](const AudioFifoReader *r) { return r->getFifo() == fifo; })) {
        return;
    }

    AudioFifoReader *reader = new AudioFifoReader(fifo, m_sampleRate);
    reader->setSinkBufferFrames(m_sinkBufferFrames);
    m_readers.push_back(reader);
}

void AudioFifoMixer::removeFifo(const AudioFifo *fifo)
{
    auto it = std::find_if(m_readers.begin(), m_readers.end(), [fifo](const AudioFifoReader *r) { return r->getFifo() == fifo; });

    if (it != m_readers.end())
    {
        delete *it;
        m_readers.erase(it);
    }
}

unsigned int AudioFifoMixer::available(int64_t nowMs)
{
    unsigned int minAvailable = std::numeric_limits<unsigned int>::max();
    bool anyStarted = false;
    bool anyLate = false;

    for (auto reader : m_readers)
    {
        reader->update(nowMs);

        if (!reader->isStarted()) {
            continue;
        }

        anyStarted = true;
        unsigned int a = reader->available();
        minAvailable = std::min(minAvailable, a);
        anyLate = anyLate || (a < m_minBlock);
    }

    if (!anyStarted) {
        return 0;
    }

    if (!anyLate)
    {
        m_waitStartMs = -1;
        return minAvailable;
    }

    if (m_waitStartMs < 0) {
        m_waitStartMs = nowMs;
    }

    if (nowMs - m_waitStartMs < m_waitLimitMs) { // wait for the late one
        return 0;
    }

    // waited long enough: the late ones stop, the others go on
    m_waitStartMs = -1;
    minAvailable = std::numeric_limits<unsigned int>::max();
    anyStarted = false;

    for (auto reader : m_readers)
    {
        if (!reader->isStarted()) {
            continue;
        }

        unsigned int a = reader->available();

        if (a < m_minBlock)
        {
            reader->stall();
            continue;
        }

        anyStarted = true;
        minAvailable = std::min(minAvailable, a);
    }

    return anyStarted ? minAvailable : 0;
}

unsigned int AudioFifoMixer::mix(int32_t *out, unsigned int nbFrames)
{
    std::fill(out, out + 2 * nbFrames, 0);

    for (auto reader : m_readers)
    {
        if (reader->isStarted()) {
            reader->mix(out, nbFrames);
        }
    }

    return nbFrames;
}
