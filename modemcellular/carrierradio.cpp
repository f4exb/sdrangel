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

#include "carrierradio.h"

#include <algorithm>
#include <numeric>
#include <cmath>

#include "dsp/interpolator.h"
#include "dsp/phasediscri.h"

namespace modemcellular
{

namespace
{

const double kPi = 3.14159265358979323846;
const double kMidRate = 2.0 * CarrierRadio::kAudioRate;     // between the two filter stages

// The edges of the filters of a carrier: keep the passband, reject from where the next carrier
// of the plan begins.
double stopEdge(const CarrierTuning& t)
{
    const double stop = t.spacing - t.passband;

    return stop > t.passband ? stop : 1.5 * t.passband;
}

// The filter of the stage at the stream rate: what aliases onto the passband at the rate after
// the stage (the middle rate, or the input of the resampler) has to go.
std::vector<float> streamTaps(const CarrierTuning& t, double rate, int factor, double stageRate)
{
    if (factor <= 1) {
        return {1.0f};
    }
    const double stop = stageRate - stopEdge(t);

    return designLowpass((t.passband + stop) / 2.0, rate, lowpassTaps(stop - t.passband, rate));
}

// Phases of the fractional resampler: the nearest phase is taken, a delay error of at most
// 1/512 of a sample at 96 kHz (20 ns).
const int kResamplerPhases = 512;

// The fractional resampler between the stage rate (96 to 192 kHz) and the middle rate: what
// aliases onto the channel at the middle rate has to go, as for a whole factor. SDRangel's
// polyphase interpolator with a Kaiser window, 80 dB.
void createResampler(Interpolator& resampler, const CarrierTuning& t, double rate)
{
    resampler.createKaiser(kResamplerPhases, rate, t.passband, kMidRate - stopEdge(t), 80.0);
}

// The channel filter at the middle rate.
std::vector<float> channelTaps(const CarrierTuning& t)
{
    const double stop = stopEdge(t);

    return designLowpass((t.passband + stop) / 2.0, kMidRate, lowpassTaps(stop - t.passband, kMidRate));
}

// The oscillator of a carrier at the stream rate: a phasor turned by a fixed step each sample,
// one complex multiply in double (written out: std::complex's operator checks for NaN on some
// compilers), its length set back to 1 every 1024 samples. The frequency is exact and there is no
// table lookup or call per sample: at the stream rate, for every carrier, a table oscillator took
// a fifth of the time of the receiver and the transmitter.
class Rotator
{
public:
    void setFreq(double hz, double rate)
    {
        const double w = 2.0 * kPi * hz / rate;
        m_stepRe = std::cos(w);
        m_stepIm = std::sin(w);
        m_re = 1.0;
        m_im = 0.0;
        m_count = 0;
    }

    std::complex<float> next()
    {
        const std::complex<float> out(static_cast<float>(m_re), static_cast<float>(m_im));
        const double re = m_re * m_stepRe - m_im * m_stepIm;
        m_im = m_re * m_stepIm + m_im * m_stepRe;
        m_re = re;
        if (++m_count == 1024)
        {
            const double length = std::sqrt(m_re * m_re + m_im * m_im);
            m_re /= length;
            m_im /= length;
            m_count = 0;
        }
        return out;
    }

private:
    double m_stepRe = 1.0;
    double m_stepIm = 0.0;
    double m_re = 1.0;
    double m_im = 0.0;
    int m_count = 0;
};

// a carrier that stays as it was: same id, same place, same filters
bool sameTuning(const CarrierTuning& a, const CarrierTuning& b)
{
    return a.id == b.id && a.offset == b.offset && a.passband == b.passband && a.spacing == b.spacing;
}

} // namespace

bool CarrierRadio::rateSupported(double streamRate)
{
    return stageFactor(streamRate) > 0;
}

int CarrierRadio::stageFactor(double streamRate)
{
    const double steps = streamRate / kMidRate;

    if (!(steps >= 1.0 - 1e-9)) {
        return 0;
    }
    return static_cast<int>(std::floor(steps + 1e-9));
}

double CarrierRadio::resampleRatio(double streamRate)
{
    const int factor = stageFactor(streamRate);

    if (factor <= 0) {
        return 1.0;
    }
    const double ratio = streamRate / factor / kMidRate;
    // a multiple of 96 kHz (within the rounding of the rate): the path of whole factors only
    return std::fabs(ratio - 1.0) < 1e-9 ? 1.0 : ratio;
}

// How far the mirrors are from the carriers: a quadrature receiver (and transmitter) puts a weak
// image of every signal at the opposite offset from the centre, 2 x centre - f. On a carrier it is
// received there (a phone of one network heard by another: the image of a strong phone decodes) or
// transmitted there. A carrier's own mirror is twice its distance to the centre, so this also
// keeps carriers off the DC of the device.
double CarrierRadio::mirrorClearance(const std::vector<double>& frequencies, double centre)
{
    double nearest = 1e12;
    for (double f : frequencies)
    {
        nearest = std::accumulate(frequencies.begin(), frequencies.end(), nearest, [centre, f](double room, double g) {
            return std::min(room, std::fabs(2.0 * centre - f - g));
        });
    }
    return nearest;
}

bool CarrierRadio::mirrorsClear(const std::vector<double>& frequencies, double half, double centre)
{
    return mirrorClearance(frequencies, centre) >= 2.0 * half;
}

double CarrierRadio::centreFor(const std::vector<double>& frequencies, double half, double rate)
{
    if (frequencies.empty()) {
        return 0.0;
    }
    const double low = *std::min_element(frequencies.begin(), frequencies.end());
    const double high = *std::max_element(frequencies.begin(), frequencies.end());
    const double middle = (low + high) / 2.0;
    if (half <= 0.0) {
        return std::round(middle);
    }
    const auto clearance = [&frequencies](double centre) { return mirrorClearance(frequencies, centre); };
    const double usable = kUsableFraction * rate / 2.0;
    // the centres that take the carriers (rate 0: unknown, a band around the middle)
    double from = middle - 4.0 * half;
    double to = middle + 4.0 * half;
    if (rate > 0.0)
    {
        from = high + half - usable;
        to = low - half + usable;
        if (from > to) {
            return middle;          // no centre takes them: the rate is the fix
        }
    }
    // the centre nearest the middle with every mirror two half bands from every carrier (outside
    // its channel filter); else the one with the most room
    const double step = half / 8.0;
    double best = middle;
    double bestRoom = -1.0;
    double bestDistance = 1e12;
    for (double centre = from; centre <= to + step / 2.0; centre += step)
    {
        const double room = clearance(centre);
        const double distance = std::fabs(centre - middle);
        const bool clear = room >= 2.0 * half;
        const bool bestClear = bestRoom >= 2.0 * half;
        if ((clear && (!bestClear || distance < bestDistance)) || (!clear && !bestClear && room > bestRoom))
        {
            best = centre;
            bestRoom = room;
            bestDistance = distance;
        }
    }
    // to the Hz: a frequency the device shows as it was given
    return std::round(best);
}

double CarrierRadio::rateFor(const std::vector<double>& frequencies, double half)
{
    if (frequencies.empty()) {
        return kMinRate;
    }
    const double low = *std::min_element(frequencies.begin(), frequencies.end());
    const double high = *std::max_element(frequencies.begin(), frequencies.end());
    // rounded up to whole kS/s
    const double needed = std::ceil((high - low + 2.0 * half) / kUsableFraction / 1e3) * 1e3;
    return std::max(needed, static_cast<double>(kMinRate));
}

// ---- receiver ----

struct CarrierReceiver::Carrier
{
    Carrier(const CarrierTuning& t, double rate, int factor, double resampleRatio) :
        stage1(factor, streamTaps(t, rate, factor, kMidRate * resampleRatio)),
        stage2(2, channelTaps(t)),
        ratio(resampleRatio)
    {
        nco.setFreq(-t.offset, rate);
        // the phase step between two samples, in Hz
        discriminator.setFMScaling(static_cast<Real>(CarrierRadio::kAudioRate / 2.0));
        if (ratio != 1.0) {
            createResampler(resampler, t, kMidRate * ratio);
        }
    }

    // the stage output to the middle rate; the distance is kept in double, so the rate is exact
    void resample()
    {
        resampled.clear();
        for (const std::complex<float>& x : stage)
        {
            Complex out;
            if (distance - 1.0 >= 1.0) {
                resampler.push(x);              // no output for this input
            } else
            {
                // in float a distance just below 2 rounds to 2, where the resampler gives nothing
                Real d = std::min(static_cast<Real>(distance), std::nextafter(2.0f, 1.0f));
                resampler.decimate(&d, x, &out);
                resampled.push_back(out);
                distance += ratio;
            }
            distance -= 1.0;
        }
    }

    Rotator nco;                                // the oscillator; SDRangel's discriminator
    PhaseDiscriminators discriminator;
    FirDecimator stage1;
    FirDecimator stage2;
    Interpolator resampler;                     // SDRangel's polyphase resampler, if the rate needs it
    double ratio;
    double distance = 1.0;
    std::vector<std::complex<float>> stage;
    std::vector<std::complex<float>> resampled;
    std::vector<std::complex<float>> base;
    std::vector<float> audio;
};

CarrierReceiver::CarrierReceiver(double streamRate) :
    m_rate(streamRate),
    m_stage(CarrierRadio::stageFactor(streamRate)),
    m_ratio(CarrierRadio::resampleRatio(streamRate)),
    m_fill(0),
    m_samples(0),
    m_idle(0),
    m_idleAudio(0.0)
{
}

CarrierReceiver::~CarrierReceiver() = default;

void CarrierReceiver::setTap(int carrier, CarrierTap tap)
{
    m_tapCarrier = tap ? carrier : -1;
    m_tap = std::move(tap);
}

void CarrierReceiver::setCarriers(const std::vector<CarrierTuning>& carriers)
{
    // the carriers that stay keep their filters, their FM state and their part of the block in
    // progress: a change of the others does not touch them
    std::vector<std::unique_ptr<Carrier>> kept(carriers.size());
    std::vector<int> ids;
    std::vector<int> from(carriers.size(), -1);

    for (size_t i = 0; i < carriers.size(); i++)
    {
        for (size_t j = 0; j < m_tuning.size() && j < m_carriers.size(); j++)
        {
            if (m_carriers[j] && sameTuning(m_tuning[j], carriers[i]))
            {
                kept[i] = std::move(m_carriers[j]);
                from[i] = static_cast<int>(j);
                break;
            }
        }
        ids.push_back(carriers[i].id);
    }
    // new carriers decimate in step with the kept ones
    const Carrier *pace = nullptr;
    for (const std::unique_ptr<Carrier>& c : kept)
    {
        if (c) {
            pace = c.get();
        }
    }
    for (size_t i = 0; i < carriers.size(); i++)
    {
        if (kept[i] || m_stage <= 0) {
            continue;
        }
        kept[i] = std::make_unique<Carrier>(carriers[i], m_rate, m_stage, m_ratio);
        if (pace)
        {
            kept[i]->stage1.setPhase(pace->stage1.phase());
            kept[i]->distance = pace->distance;
            kept[i]->stage2.setPhase(pace->stage2.phase());
        }
    }

    const bool running = pace != nullptr;
    if (!running)
    {
        // the block in progress ends: its samples count on the clock
        m_samples += static_cast<uint64_t>(m_fill);
        m_fill = 0;
    }
    CarrierBatch batch;
    batch.reset(running ? m_batch.sample : m_samples, CarrierRadio::kBlock, ids);
    std::vector<double> power(ids.size(), 0.0);
    for (size_t i = 0; i < carriers.size(); i++)
    {
        if (from[i] < 0 || m_fill <= 0) {
            continue;
        }
        const float *old = m_batch.carrier(static_cast<size_t>(from[i]));
        std::copy(old, old + m_fill, batch.carrier(i));
        power[i] = m_power[static_cast<size_t>(from[i])];
    }

    m_tuning = carriers;
    m_carriers = std::move(kept);
    m_batch = std::move(batch);
    m_power = std::move(power);
    if (m_carriers.empty() || m_stage <= 0) {
        m_carriers.clear();
    }
}

void CarrierReceiver::feed(const std::complex<float>* samples, size_t count)
{
    if (m_carriers.empty())
    {
        // the clock goes on without carriers (the remainder of the decimation is kept)
        if (m_ratio != 1.0)
        {
            m_idleAudio += static_cast<double>(count) * CarrierRadio::kAudioRate / m_rate;
            const double whole = std::floor(m_idleAudio);
            m_samples += static_cast<uint64_t>(whole);
            m_idleAudio -= whole;
            return;
        }
        const size_t factor = static_cast<size_t>(m_stage > 0 ? 2 * m_stage : 1);
        m_idle += count;
        m_samples += m_idle / factor;
        m_idle %= factor;
        return;
    }

    m_mixed.resize(count);

    for (size_t index = 0; index < m_carriers.size(); index++)
    {
        const std::unique_ptr<Carrier>& c = m_carriers[index];
        for (size_t i = 0; i < count; i++) {
            m_mixed[i] = samples[i] * c->nco.next();
        }
        c->stage.clear();
        c->stage1.process(m_mixed.data(), count, c->stage);
        const std::vector<std::complex<float>> *mid = &c->stage;
        if (m_ratio != 1.0)
        {
            c->resample();
            mid = &c->resampled;
        }
        c->base.clear();
        c->stage2.process(mid->data(), mid->size(), c->base);
        c->audio.resize(c->base.size());
        for (size_t i = 0; i < c->base.size(); i++) {
            c->audio[i] = c->discriminator.phaseDiscriminator(c->base[i]);
        }
        if (m_tap && static_cast<int>(index) == m_tapCarrier && !c->base.empty()) {
            m_tap(c->base.data(), c->audio.data(), c->base.size());
        }
    }

    // all carriers have the same filters and decimate in step
    const size_t produced = m_carriers[0]->audio.size();

    for (size_t j = 0; j < produced; j++)
    {
        for (size_t c = 0; c < m_carriers.size(); c++)
        {
            m_batch.carrier(c)[m_fill] = m_carriers[c]->audio[j];
            m_power[c] += std::norm(m_carriers[c]->base[j]);
        }
        if (++m_fill < CarrierRadio::kBlock) {
            continue;
        }
        for (size_t c = 0; c < m_carriers.size(); c++)
        {
            const double mean = m_power[c] / CarrierRadio::kBlock;
            m_batch.levels[c] = static_cast<float>(10.0 * std::log10(mean > 1e-20 ? mean : 1e-20));
            m_power[c] = 0.0;
        }
        if (m_handler) {
            m_handler(m_batch);
        }
        m_samples += CarrierRadio::kBlock;
        m_fill = 0;
        m_batch.sample = m_samples;
    }
}

// ---- transmitter ----

struct CarrierTransmitter::Carrier
{
    Carrier(const CarrierTuning& t, double rate, int factor, double resampleRatio) :
        stage1(2, channelTaps(t)),
        stage2(factor, streamTaps(t, rate, factor, kMidRate * resampleRatio)),
        ratio(resampleRatio)
    {
        nco.setFreq(t.offset, rate);
        if (ratio != 1.0) {
            createResampler(resampler, t, kMidRate);
        }
    }

    // the middle rate up to the stage rate; the distance is kept in double, so the rate is exact
    void resample(const std::vector<std::complex<float>>& in, std::vector<std::complex<float>>& out)
    {
        out.clear();
        for (const std::complex<float>& x : in)
        {
            // the outputs before this input, then the input goes into the filter (decided in
            // double: in float a distance just below 1 would round to 1)
            while (distance < 1.0)
            {
                Real d = std::min(static_cast<Real>(distance), std::nextafter(1.0f, 0.0f));
                Complex y;
                resampler.interpolate(&d, x, &y);
                out.push_back(y);
                distance += 1.0 / ratio;
            }
            resampler.push(x);
            distance -= 1.0;
        }
    }

    Rotator nco;                                // the oscillator
    FirInterpolator stage1;
    FirInterpolator stage2;
    Interpolator resampler;                     // SDRangel's polyphase resampler, if the rate needs it
    double ratio;
    double distance = 0.0;
    double phase = 0.0;
    // keying: a carrier comes up and goes down over one block, not at once (a step would splatter
    // over the whole stream, also into the neighbouring carriers)
    enum class Ramp { Up, On, Down } ramp = Ramp::Up;
};

CarrierTransmitter::CarrierTransmitter(double streamRate) :
    m_rate(streamRate),
    m_stage(CarrierRadio::stageFactor(streamRate)),
    m_ratio(CarrierRadio::resampleRatio(streamRate)),
    m_taken(0)
{
}

CarrierTransmitter::~CarrierTransmitter() = default;

void CarrierTransmitter::setCarriers(const std::vector<CarrierTuning>& carriers)
{
    // the carriers that stay keep their filters and their FM phase
    std::vector<std::unique_ptr<Carrier>> kept(carriers.size());

    for (size_t i = 0; i < carriers.size(); i++)
    {
        for (size_t j = 0; j < m_tuning.size() && j < m_carriers.size(); j++)
        {
            if (m_carriers[j] && sameTuning(m_tuning[j], carriers[i]))
            {
                kept[i] = std::move(m_carriers[j]);
                break;
            }
        }
    }
    // new carriers resample in step with the running ones: every carrier gives the same number of
    // stream samples per block
    const Carrier *pace = nullptr;
    for (const std::unique_ptr<Carrier>& c : kept)
    {
        if (c) {
            pace = c.get();
        }
    }
    for (const std::unique_ptr<Carrier>& c : m_carriers)
    {
        if (c && !pace) {
            pace = c.get();
        }
    }
    for (const std::unique_ptr<Carrier>& c : m_fading)
    {
        if (c && !pace) {
            pace = c.get();
        }
    }
    for (size_t i = 0; i < carriers.size(); i++)
    {
        if (!kept[i] && m_stage > 0)
        {
            kept[i] = std::make_unique<Carrier>(carriers[i], m_rate, m_stage, m_ratio);
            if (pace) {
                kept[i]->distance = pace->distance;
            }
        }
    }
    // the ones that go are sent down over the next block
    for (std::unique_ptr<Carrier>& gone : m_carriers)
    {
        if (gone)
        {
            gone->ramp = Carrier::Ramp::Down;
            m_fading.push_back(std::move(gone));
        }
    }
    m_tuning = carriers;
    m_carriers = std::move(kept);
    if (m_stage <= 0)
    {
        m_carriers.clear();
        m_fading.clear();
    }
}

void CarrierTransmitter::renderBlock()
{
    const size_t block = static_cast<size_t>(CarrierRadio::kBlock);
    // stream samples of this block: with a resampler one more or less from block to block
    size_t out = block * 2 * static_cast<size_t>(m_stage);
    // the carriers that go down still count: the sum stays below full scale
    const size_t carriers = m_carriers.size() + m_fading.size();
    // Each carrier has the share weight / sum of the weights: on 1, coming up r, going down 1 - r
    // (r a raised cosine over the block). The sum of the shares is kTxLevel at every sample (below
    // full scale), and no level steps: a step of the envelope of a carrier would splatter.
    size_t on = 0;
    size_t up = 0;
    size_t down = 0;
    for (const std::unique_ptr<Carrier>& c : m_carriers)
    {
        on += c->ramp == Carrier::Ramp::On ? 1 : 0;
        up += c->ramp == Carrier::Ramp::Up ? 1 : 0;
    }
    down = m_fading.size();
    const double toPhase = 2.0 * kPi / CarrierRadio::kAudioRate;

    // what was taken goes
    m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(m_taken));
    m_taken = 0;
    const size_t start = m_pending.size();
    bool sized = false;

    m_audio.resize(block);
    m_base.resize(block);
    for (size_t index = 0; index < carriers; index++)
    {
        const bool active = index < m_carriers.size();
        Carrier& c = active ? *m_carriers[index] : *m_fading[index - m_carriers.size()];

        // a carrier that goes down is not modulated any more
        std::fill(m_audio.begin(), m_audio.end(), 0.0f);
        if (active && m_source) {
            m_source(index, m_audio.data(), block);
        }
        for (size_t i = 0; i < block; i++)
        {
            c.phase = std::fmod(c.phase + toPhase * m_audio[i], 2.0 * kPi);
            m_base[i] = std::complex<float>(static_cast<float>(std::cos(c.phase)), static_cast<float>(std::sin(c.phase)));
        }
        m_mid.clear();
        c.stage1.process(m_base.data(), block, m_mid);
        const std::vector<std::complex<float>> *mid = &m_mid;
        if (m_ratio != 1.0)
        {
            c.resample(m_mid, m_resampled);
            mid = &m_resampled;
        }
        m_up.clear();
        c.stage2.process(mid->data(), mid->size(), m_up);
        if (!sized)
        {
            // the first carrier gives the length of the block; all go in step
            out = m_ratio != 1.0 ? m_up.size() : out;
            m_pending.resize(start + out, std::complex<float>(0.0f, 0.0f));
            if ((up > 0 || down > 0) && m_rise.size() != out)
            {
                // a raised cosine over the stream samples of the block
                m_rise.resize(out);
                for (size_t i = 0; i < out; i++) {
                    m_rise[i] = 0.5 - 0.5 * std::cos(kPi * static_cast<double>(i) / static_cast<double>(out));
                }
            }
            sized = true;
        }
        const size_t n = std::min(out, m_up.size());
        if (up == 0 && down == 0)
        {
            // no carrier comes up or goes down: every carrier has the same share all the block
            const float level = on > 0 ? static_cast<float>(CarrierRadio::kTxLevel / static_cast<double>(on)) : 0.0f;
            for (size_t i = 0; i < n; i++) {
                m_pending[start + i] += m_up[i] * c.nco.next() * level;
            }
            continue;
        }
        for (size_t i = 0; i < n; i++)
        {
            const double rise = m_rise[i];
            // the shares of the carriers, at least one carrier's: from or to no carrier at all, the
            // ramps come from or go to silence instead of the last carrier keeping the full level
            const double weights = std::max(1.0,
                static_cast<double>(on) + static_cast<double>(up) * rise + static_cast<double>(down) * (1.0 - rise));
            const double weight = c.ramp == Carrier::Ramp::On ? 1.0 : (c.ramp == Carrier::Ramp::Up ? rise : 1.0 - rise);
            const float level = static_cast<float>(CarrierRadio::kTxLevel * weight / weights);
            m_pending[start + i] += m_up[i] * c.nco.next() * level;
        }
        if (c.ramp == Carrier::Ramp::Up) {
            c.ramp = Carrier::Ramp::On;
        }
    }
    m_fading.clear();
}

void CarrierTransmitter::pull(std::complex<float>* samples, size_t count)
{
    if (m_carriers.empty() && m_fading.empty() && m_taken >= m_pending.size())
    {
        std::fill(samples, samples + count, std::complex<float>(0.0f, 0.0f));
        return;
    }
    size_t done = 0;

    while (done < count)
    {
        if (m_taken >= m_pending.size())
        {
            if (m_carriers.empty() && m_fading.empty())
            {
                std::fill(samples + done, samples + count, std::complex<float>(0.0f, 0.0f));
                return;
            }
            renderBlock();
        }
        const size_t n = std::min(count - done, m_pending.size() - m_taken);
        std::copy(m_pending.begin() + static_cast<std::ptrdiff_t>(m_taken),
            m_pending.begin() + static_cast<std::ptrdiff_t>(m_taken + n), samples + done);
        m_taken += n;
        done += n;
    }
}

} // namespace modemcellular
