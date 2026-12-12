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

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <type_traits>
#include <vector>

#include "carrierradio.h"
#include "firfilter.h"

using namespace modemcellular;

// the exported classes hold their carriers by unique_ptr: a copy declared (not deleted) is defined
// by MSVC's dllexport and does not compile there
static_assert(!std::is_copy_constructible<CarrierReceiver>::value && !std::is_copy_assignable<CarrierReceiver>::value,
    "CarrierReceiver must not be copyable");
static_assert(!std::is_copy_constructible<CarrierTransmitter>::value && !std::is_copy_assignable<CarrierTransmitter>::value,
    "CarrierTransmitter must not be copyable");

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static const double kPi = 3.14159265358979323846;

static void testRates()
{
    // a whole factor to 96 to 192 kHz, then a resampler unless the rate is a multiple of 96 kHz
    CHECK(CarrierRadio::stageFactor(96000.0) == 1 && CarrierRadio::resampleRatio(96000.0) == 1.0);
    CHECK(CarrierRadio::stageFactor(960000.0) == 10 && CarrierRadio::resampleRatio(960000.0) == 1.0);
    CHECK(CarrierRadio::stageFactor(2400000.0) == 25 && CarrierRadio::resampleRatio(2400000.0) == 1.0);
    CHECK(CarrierRadio::stageFactor(144000.0) == 1 && CarrierRadio::resampleRatio(144000.0) == 1.5);
    CHECK(CarrierRadio::stageFactor(2000000.0) == 20);
    CHECK(std::fabs(CarrierRadio::resampleRatio(2000000.0) - 100000.0 / 96000.0) < 1e-12);
    CHECK(CarrierRadio::stageFactor(5000000.0) == 52);
    CHECK(CarrierRadio::stageFactor(48000.0) == 0 && !CarrierRadio::rateSupported(48000.0));
    CHECK(CarrierRadio::rateSupported(1000000.0) && CarrierRadio::rateSupported(96000.0));
    // The centre for carriers: near their middle, but no carrier's mirror (2 x centre - f, the image
    // of the device) within two half bands of a carrier, nor a carrier on the centre (DC); and
    // the device still takes them all.
    const auto clearOf = [](const std::vector<double>& fs, double half, double rate, double centre) {
        for (double f : fs)
        {
            for (double g : fs)
            {
                if (std::fabs(2.0 * centre - f - g) < 2.0 * half) {
                    return false;
                }
            }
            if (rate > 0.0 && std::fabs(f - centre) + half > CarrierRadio::kUsableFraction * rate / 2.0) {
                return false;
            }
        }
        return true;
    };
    {
        // AMPS system A and B on one receiver: their middle (834.99 MHz) makes 313/353 and 310/356
        // mirror each other, and a phone of B is heard by A
        const std::vector<double> ab = {834.12e6, 834.21e6, 834.30e6, 834.39e6, 835.59e6, 835.68e6, 835.77e6, 835.86e6};
        const double c = CarrierRadio::centreFor(ab, 15e3, 2.4e6);
        CHECK(clearOf(ab, 15e3, 2.4e6, c));
        CHECK(std::fabs(c - 834.99e6) < 100e3);
        // the middle takes them all but is not clear (the GUI offers Centre there too); the found one is
        CHECK(!CarrierRadio::mirrorsClear(ab, 15e3, 834.99e6) && CarrierRadio::mirrorsClear(ab, 15e3, c));
        CHECK(std::fabs(CarrierRadio::mirrorClearance(ab, 834.99e6)) < 1.0);
        std::printf("AMPS A and B at 2400 kS/s: centre %.4f MHz (the middle 834.9900 mirrors them)\n", c / 1e6);
    }
    {
        // one network's carriers, evenly spaced: their middle mirrors them onto each other
        const std::vector<double> four = {880.59e6, 880.68e6, 880.77e6, 880.86e6};
        const double c = CarrierRadio::centreFor(four, 15e3, 1.92e6);
        CHECK(clearOf(four, 15e3, 1.92e6, c));
    }
    {
        // a carrier in the middle: aside
        const std::vector<double> three = {880.59e6, 880.68e6, 880.77e6};
        const double c = CarrierRadio::centreFor(three, 15e3, 1.92e6);
        CHECK(clearOf(three, 15e3, 1.92e6, c));
        CHECK(std::fabs(c - 880.68e6) == 15e3);     // half a channel aside, either side
    }
    {
        // rate not known
        const std::vector<double> two = {463.0e6, 463.1e6};
        const double c = CarrierRadio::centreFor(two, 12.5e3, 0.0);
        CHECK(clearOf(two, 12.5e3, 0.0, c));
    }
    // no room to move: the only centre that takes them
    CHECK(CarrierRadio::centreFor({100.0e6, 100.03e6, 100.06e6}, 15e3, 120e3) == 100.03e6);
    CHECK(CarrierRadio::centreFor({}, 15e3, 1e6) == 0.0);
    CHECK(CarrierRadio::centreFor({100.0e6, 100.1e6}, 0.0, 1e6) == 100.05e6);     // no band: the middle, no search
    // the rate carriers need: span with their bands over the usable part, whole kS/s, at least 96 kS/s
    CHECK(CarrierRadio::rateFor({880.59e6, 880.68e6, 880.77e6, 880.86e6}, 15e3) == 400e3);
    CHECK(CarrierRadio::rateFor({463.0e6, 463.1e6}, 12.5e3) == 167e3);
    CHECK(CarrierRadio::rateFor({463.0e6, 463.0435e6}, 12.5e3) == 92e3 + 4e3);     // 91.4 -> 92 -> the least, 96
    CHECK(CarrierRadio::rateFor({880.0e6, 880.045e6}, 15e3) == 100e3);             // exactly 100: not 101
    CHECK(CarrierRadio::rateFor({463.0e6, 463.065225e6}, 12.5e3) == 121e3);        // 120.3: up to 121, not 120
    CHECK(CarrierRadio::rateFor({}, 15e3) == 96e3);
    CHECK(!CarrierReceiver(50000.0).valid());
    CHECK(CarrierReceiver(1e6).valid());
    CHECK(CarrierTransmitter(2e6).valid());
}

static void testFilters()
{
    // DC gain 1, and an interpolator of 4 keeps a constant
    const std::vector<float> taps = designLowpass(10000.0, 96000.0, 31);
    double sum = 0.0;
    for (float t : taps) {
        sum += t;
    }
    CHECK(taps.size() == 31 && std::fabs(sum - 1.0) < 1e-6);
    CHECK(lowpassTaps(10000.0, 96000.0) % 2 == 1);

    FirInterpolator up(4, designLowpass(10000.0, 192000.0, 63));
    std::vector<std::complex<float>> in(100, std::complex<float>(1.0f, -0.5f));
    std::vector<std::complex<float>> out;
    up.process(in.data(), in.size(), out);
    CHECK(out.size() == 400);
    CHECK(std::abs(out[399] - std::complex<float>(1.0f, -0.5f)) < 1e-3f);

    FirDecimator down(4, designLowpass(10000.0, 192000.0, 63));
    std::vector<std::complex<float>> low;
    down.process(out.data(), out.size(), low);
    CHECK(low.size() == 100);
    CHECK(std::abs(low[99] - std::complex<float>(1.0f, -0.5f)) < 1e-3f);
}

// The amplitude of a tone in audio (correlation over whole periods).
static double toneAmplitude(const std::vector<float>& audio, size_t from, double frequency)
{
    double re = 0.0;
    double im = 0.0;
    const size_t n = audio.size() - from;

    for (size_t i = from; i < audio.size(); i++)
    {
        const double w = 2.0 * kPi * frequency * static_cast<double>(i) / CarrierRadio::kAudioRate;
        re += audio[i] * std::cos(w);
        im += audio[i] * std::sin(w);
    }
    return 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(n);
}

// Three carriers through the transmitter and back through the receiver: each one comes back with
// its own tone at its deviation, the neighbour 25 kHz away (the next channel of the plan) leaves
// nothing in it.
// What is left of the audio when the tone is taken out: noise and distortion, RMS in Hz.
static double residual(const std::vector<float>& audio, size_t from, double frequency)
{
    double re = 0.0;
    double im = 0.0;
    double power = 0.0;
    const size_t n = audio.size() - from;

    for (size_t i = from; i < audio.size(); i++)
    {
        const double w = 2.0 * kPi * frequency * static_cast<double>(i) / CarrierRadio::kAudioRate;
        re += audio[i] * std::cos(w);
        im += audio[i] * std::sin(w);
        power += static_cast<double>(audio[i]) * audio[i];
    }
    const double amplitude = 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(n);
    return std::sqrt(std::max(0.0, power / static_cast<double>(n) - amplitude * amplitude / 2.0));
}

// The receiver alone: an ideal FM carrier made at the stream rate comes back with its deviation
// and little else, at any rate.
static void testReceiveIdeal(double rate)
{
    CarrierReceiver rx(rate);
    const double offset = 125000.0;
    const double tone = 1500.0;
    const double deviation = 4500.0;
    std::vector<float> heard;

    rx.setCarriers({{1, offset, 9000.0, 25000.0}});
    rx.setBatchHandler([&](const CarrierBatch& b) { heard.insert(heard.end(), b.carrier(0), b.carrier(0) + b.length); });
    std::vector<std::complex<float>> stream(7001);
    uint64_t n = 0;
    while (n < static_cast<uint64_t>(rate / 2))
    {
        for (std::complex<float>& s : stream)
        {
            const double t = static_cast<double>(n++) / rate;
            const double phase = 2.0 * kPi * offset * t - deviation / tone * std::cos(2.0 * kPi * tone * t);
            s = std::complex<float>(static_cast<float>(0.5 * std::cos(phase)), static_cast<float>(0.5 * std::sin(phase)));
        }
        rx.feed(stream.data(), stream.size());
    }
    const double own = toneAmplitude(heard, 4800, tone);
    const double rest = residual(heard, 4800, tone);
    std::printf("receive at %.0f kS/s: %.0f Hz deviation (sent %.0f), residual %.2f Hz RMS\n", rate / 1e3, own, deviation, rest);
    CHECK(std::fabs(own - deviation) < 0.03 * deviation);
    CHECK(rest < 30.0);
}

static void testLoopback(double rate)
{
    std::printf("loopback at %.0f kS/s\n", rate / 1e3);
    CarrierTransmitter tx(rate);
    CarrierReceiver rx(rate);
    const std::vector<CarrierTuning> carriers = {
        {11, 100000.0, 9000.0, 25000.0},
        {12, 125000.0, 9000.0, 25000.0},
        {13, -300000.0, 9000.0, 25000.0}
    };
    const double tones[3] = {1000.0, 1500.0, 2200.0};
    const double deviation[3] = {3000.0, 4500.0, 2000.0};
    uint64_t audioSample = 0;
    std::vector<std::vector<float>> heard(3);
    int batches = 0;
    uint64_t lastSample = 0;

    tx.setCarriers(carriers);
    rx.setCarriers(carriers);
    tx.setAudioSource([&](size_t index, float* audio, size_t count) {
        for (size_t i = 0; i < count; i++)
        {
            const double t = static_cast<double>(audioSample + i) / CarrierRadio::kAudioRate;
            audio[i] = static_cast<float>(deviation[index] * std::sin(2.0 * kPi * tones[index] * t));
        }
        if (index == 2) {
            audioSample += count;
        }
    });
    rx.setBatchHandler([&](const CarrierBatch& b) {
        CHECK(b.length == CarrierRadio::kBlock);
        CHECK(b.carriers.size() == 3 && b.carriers[0] == 11 && b.carriers[2] == 13);
        CHECK(b.sample == static_cast<uint64_t>(batches) * CarrierRadio::kBlock);
        CHECK(b.levels.size() == 3);
        lastSample = b.sample;
        for (size_t c = 0; c < 3; c++) {
            heard[c].insert(heard[c].end(), b.carrier(c), b.carrier(c) + b.length);
        }
        batches++;
    });

    // 0.5 s in odd chunk sizes
    std::vector<std::complex<float>> stream(7001);
    size_t total = 0;
    while (total < static_cast<size_t>(rate / 2))
    {
        tx.pull(stream.data(), stream.size());
        // each carrier is at 1/3 of full scale
        CHECK(std::fabs(std::abs(stream[3500])) <= 1.0f + 1e-4f);
        rx.feed(stream.data(), stream.size());
        total += stream.size();
    }

    // the clock: 48000 audio samples a second of the stream, whatever its rate (within the
    // samples still in the filters and the block in progress)
    const double audio = static_cast<double>(total) * CarrierRadio::kAudioRate / rate;
    CHECK(batches >= static_cast<int>(audio / CarrierRadio::kBlock) - 1 && batches <= static_cast<int>(audio / CarrierRadio::kBlock));
    CHECK(rx.samples() == static_cast<uint64_t>(batches) * CarrierRadio::kBlock);
    CHECK(lastSample + CarrierRadio::kBlock == rx.samples());

    for (size_t c = 0; c < 3; c++)
    {
        const double own = toneAmplitude(heard[c], 4800, tones[c]);
        const double rest = residual(heard[c], 4800, tones[c]);
        std::printf("carrier %zu: %.0f Hz deviation at %.0f Hz (sent %.0f), residual %.2f Hz RMS", c, own, tones[c], deviation[c], rest);
        CHECK(std::fabs(own - deviation[c]) < 0.03 * deviation[c]);
        CHECK(rest < 30.0);
        for (size_t other = 0; other < 3; other++)
        {
            if (other == c) {
                continue;
            }
            const double leak = toneAmplitude(heard[c], 4800, tones[other]);
            std::printf(", %.1f Hz of carrier %zu", leak, other);
            CHECK(leak < 10.0);
        }
        std::printf("\n");
    }
}

// The receiver keeps the sample count without carriers; new carriers start a new block.
static void testNoCarriers()
{
    CarrierReceiver rx(96000.0);
    std::vector<std::complex<float>> stream(9600);
    int batches = 0;

    rx.setBatchHandler([&](const CarrierBatch&) { batches++; });
    rx.feed(stream.data(), stream.size());
    CHECK(batches == 0);
    CHECK(rx.samples() == 4800);

    rx.setCarriers({{1, 0.0, 9000.0, 25000.0}});
    rx.feed(stream.data(), stream.size());
    CHECK(batches == 10);
    CHECK(rx.samples() == 9600);

    CarrierTransmitter tx(96000.0);
    std::vector<std::complex<float>> out(100, std::complex<float>(1.0f, 1.0f));
    tx.pull(out.data(), out.size());
    CHECK(out[50] == std::complex<float>(0.0f, 0.0f));
}

// The sum of the carriers stays below full scale with its headroom, whatever the number of
// carriers (a 16 bit device takes 1.0 as +32768: one too many).
static void testLevel()
{
    for (double rate : {960000.0, 2000000.0})
    for (size_t carriers : {1u, 2u, 4u, 8u})
    {
        CarrierTransmitter tx(rate);
        std::vector<CarrierTuning> t;
        for (size_t i = 0; i < carriers; i++) {
            t.push_back({static_cast<int>(i + 1), -100000.0 + 25000.0 * static_cast<double>(i), 9000.0, 25000.0});
        }
        tx.setCarriers(t);
        uint64_t at = 0;
        tx.setAudioSource([&](size_t index, float* a, size_t n) {
            // full deviation, a different tone on each carrier
            for (size_t i = 0; i < n; i++) {
                a[i] = static_cast<float>(4700.0 * std::sin(2.0 * kPi * (700.0 + 300.0 * index) * static_cast<double>(at + i) / 48000.0));
            }
            if (index + 1 == carriers) {
                at += n;
            }
        });
        std::vector<std::complex<float>> s(96000);
        double peak = 0.0;
        for (int b = 0; b < 5; b++)
        {
            tx.pull(s.data(), s.size());
            for (const std::complex<float>& v : s) {
                peak = std::max(peak, static_cast<double>(std::max(std::fabs(v.real()), std::fabs(v.imag()))));
            }
        }
        std::printf("%.0f kS/s, %zu carriers: peak %.4f of full scale\n", rate / 1e3, carriers, peak);
        CHECK(peak < 0.96);
        CHECK(peak > 0.8 / static_cast<double>(carriers));
    }
}

// The time (s) the envelope of the stream takes from one level to the other, -1 if it does not pass both
static double transition(const std::vector<std::complex<float>>& s, double rate, double from, double to)
{
    long first = -1;
    for (size_t i = 0; i < s.size(); i++)
    {
        const double v = std::abs(s[i]);
        if (first < 0 && ((from > to) ? v < from : v > from)) {
            first = static_cast<long>(i);
        }
        if (first >= 0 && ((from > to) ? v < to : v > to)) {
            return static_cast<double>(static_cast<long>(i) - first) / rate;
        }
    }
    return -1.0;
}

// The only carrier comes up from silence and goes down to silence along its ramp (a block of 10 ms),
// not as a step at full level
static void testRampToSilence()
{
    const double rate = 960000.0;
    const double full = CarrierRadio::kTxLevel;
    CarrierTransmitter tx(rate);
    std::vector<std::complex<float>> s(static_cast<size_t>(rate * 0.1));

    tx.setAudioSource([](size_t, float* a, size_t n) { std::fill(a, a + n, 0.0f); });   // no deviation: a steady envelope
    tx.setCarriers({{1, 0.0, 9000.0, 25000.0}});
    tx.pull(s.data(), s.size());
    const double up = transition(s, rate, 0.1 * full, 0.9 * full);
    tx.pull(s.data(), s.size());
    const double steady = std::abs(s[s.size() / 2]);
    tx.setCarriers({});
    tx.pull(s.data(), s.size());
    const double down = transition(s, rate, 0.9 * full, 0.1 * full);
    std::printf("ramp: up %.2f ms, down %.2f ms, steady level %.3f\n", up * 1e3, down * 1e3, steady);
    CHECK(std::fabs(steady - full) < 0.05 * full);
    CHECK(up > 0.004 && up < 0.010);        // 0.1 to 0.9 of a raised cosine over 10 ms: 5.9 ms
    CHECK(down > 0.004 && down < 0.010);
    CHECK(std::abs(s.back()) == 0.0f);
}

// Without carriers the clock keeps the remainder of the decimation.
static void testIdleClock()
{
    CarrierReceiver rx(960000.0);
    std::vector<std::complex<float>> s(7001);

    for (int i = 0; i < 1000; i++) {
        rx.feed(s.data(), s.size());
    }
    CHECK(rx.samples() == 7001000 / 20);

    // at a rate that needs the resampler: 48000 audio samples a second all the same
    CarrierReceiver odd(2000000.0);
    for (int i = 0; i < 1000; i++) {
        odd.feed(s.data(), s.size());
    }
    CHECK(odd.samples() == 7001000ull * 48000ull / 2000000ull);
}

// A carrier that stays is not touched by a change of the others: the receiver hands out exactly
// the same audio for it, the blocks go on, and the transmitter sends it on without a click.
static void testChangeOthers()
{
    const double rate = 960000.0;
    const CarrierTuning a = {1, 100000.0, 9000.0, 25000.0};
    const CarrierTuning b = {2, 150000.0, 9000.0, 25000.0};
    const CarrierTuning c = {3, -200000.0, 9000.0, 25000.0};
    uint64_t at = 0;
    auto audio = [&](size_t index, float* s, size_t n) {
        for (size_t i = 0; i < n; i++) {
            s[i] = static_cast<float>(3000.0 * std::sin(2.0 * kPi * (1000.0 + 500.0 * index) * static_cast<double>(at + i) / 48000.0));
        }
    };

    // the stream: all three carriers
    CarrierTransmitter source(rate);
    source.setCarriers({a, b, c});
    source.setAudioSource([&](size_t index, float* s, size_t n) { audio(index, s, n); if (index == 2) at += n; });
    std::vector<std::complex<float>> stream(960000);
    source.pull(stream.data(), stream.size());

    // a receiver that keeps a and b, and one that changes b for c after 0.3 s (in the middle of a block)
    CarrierReceiver steady(rate), changing(rate);
    std::vector<float> heardSteady, heardChanging;
    std::vector<uint64_t> starts;
    steady.setCarriers({a, b});
    changing.setCarriers({a, b});
    steady.setBatchHandler([&](const CarrierBatch& batch) { heardSteady.insert(heardSteady.end(), batch.carrier(0), batch.carrier(0) + batch.length); });
    changing.setBatchHandler([&](const CarrierBatch& batch) {
        const int i = batch.find(1);
        CHECK(i >= 0);
        heardChanging.insert(heardChanging.end(), batch.carrier(static_cast<size_t>(i)), batch.carrier(static_cast<size_t>(i)) + batch.length);
        starts.push_back(batch.sample);
    });
    const size_t cut = 288000 + 7001;
    steady.feed(stream.data(), stream.size());
    changing.feed(stream.data(), cut);
    changing.setCarriers({c, a});
    changing.feed(stream.data() + cut, stream.size() - cut);

    CHECK(heardSteady.size() == heardChanging.size());
    double diff = 0.0;
    for (size_t i = 0; i < heardSteady.size() && i < heardChanging.size(); i++) {
        diff = std::max(diff, static_cast<double>(std::fabs(heardSteady[i] - heardChanging[i])));
    }
    CHECK(diff == 0.0);
    for (size_t i = 1; i < starts.size(); i++) {
        CHECK(starts[i] == starts[i - 1] + CarrierRadio::kBlock);
    }

    // the transmitter: a stays while b goes and c comes; a received as from a transmitter without
    // the change
    auto run = [&](bool change) {
        CarrierTransmitter tx(rate);
        uint64_t t = 0;
        tx.setCarriers({a, b});
        tx.setAudioSource([&](size_t index, float* out, size_t n) {
            for (size_t i = 0; i < n; i++) {
                out[i] = static_cast<float>(3000.0 * std::sin(2.0 * kPi * (1000.0 + 500.0 * index) * static_cast<double>(t + i) / 48000.0));
            }
            if (index == 1) {
                t += n;
            }
        });
        CarrierReceiver rx(rate);
        rx.setCarriers({a});
        std::vector<float> heard;
        rx.setBatchHandler([&](const CarrierBatch& batch) { heard.insert(heard.end(), batch.carrier(0), batch.carrier(0) + batch.length); });
        std::vector<std::complex<float>> s(9600);
        for (int i = 0; i < 100; i++)
        {
            if (change && i == 50) {
                tx.setCarriers({a, c});
            }
            tx.pull(s.data(), s.size());
            rx.feed(s.data(), s.size());
        }
        return heard;
    };
    const std::vector<float> plain = run(false);
    const std::vector<float> changed = run(true);
    double worst = 0.0;
    size_t worstAt = 0;
    for (size_t i = 0; i < plain.size() && i < changed.size(); i++)
    {
        const double d = std::fabs(plain[i] - changed[i]);
        if (d > worst)
        {
            worst = d;
            worstAt = i;
        }
    }
    size_t differing = 0;
    for (size_t i = 0; i < plain.size() && i < changed.size(); i++) {
        differing += std::fabs(plain[i] - changed[i]) > 1.0 ? 1 : 0;
    }
    std::printf("change of the others: receiver difference %.1f Hz, transmitter difference %.1f Hz at sample %zu of %zu, %zu samples over 1 Hz (change at %d)\n",
        diff, worst, worstAt, plain.size(), differing, 50 * 480);
    CHECK(plain.size() == changed.size());
    CHECK(worst < 30.0);
}

// The tap of one carrier (a scope): its FM in Hz is the deviation sent, its samples have the level
// sent; the other carrier is not tapped; without a tap nothing is called.
static void testTap()
{
    const double rate = 960000.0;
    CarrierReceiver rx(rate);
    const double offset = -100000.0;
    const double tone = 1000.0;
    const double deviation = 8000.0;
    std::vector<float> hz;
    double power = 0.0;
    size_t samples = 0;
    int calls = 0;

    rx.setCarriers({{1, 125000.0, 9000.0, 25000.0}, {2, offset, 12000.0, 30000.0}});
    rx.setTap(1, [&](const std::complex<float>* base, const float* fm, size_t count) {
        calls++;
        hz.insert(hz.end(), fm, fm + count);
        for (size_t i = 0; i < count; i++) {
            power += std::norm(base[i]);
        }
        samples += count;
    });
    std::vector<std::complex<float>> stream(9600);
    uint64_t n = 0;
    while (n < static_cast<uint64_t>(rate / 2))
    {
        for (std::complex<float>& s : stream)
        {
            const double t = static_cast<double>(n++) / rate;
            const double phase = 2.0 * kPi * offset * t - deviation / tone * std::cos(2.0 * kPi * tone * t);
            s = std::complex<float>(static_cast<float>(0.5 * std::cos(phase)), static_cast<float>(0.5 * std::sin(phase)));
        }
        rx.feed(stream.data(), stream.size());
    }
    const double own = toneAmplitude(hz, 4800, tone);
    const double level = samples ? std::sqrt(power / samples) : 0.0;
    std::printf("tap: %zu samples in %d calls (%.2f s at 48 kHz), %.0f Hz deviation (sent %.0f), level %.3f (sent 0.5)\n",
        samples, calls, samples / 48000.0, own, deviation, level);
    CHECK(std::fabs(samples / 48000.0 - 0.5) < 0.01);
    CHECK(std::fabs(own - deviation) < 0.03 * deviation);
    CHECK(std::fabs(level - 0.5) < 0.05);

    // off: a tap that was removed is never called
    bool called = false;
    rx.setTap(1, [&called](const std::complex<float>*, const float*, size_t) { called = true; });
    rx.setTap(-1, nullptr);
    rx.feed(stream.data(), stream.size());
    CHECK(!called);
}

int main()
{
    testTap();
    testRates();
    testFilters();
    for (double rate : {960000.0, 1920000.0, 1000000.0, 2000000.0, 1234567.0, 4992000.0, 5000000.0}) {
        testReceiveIdeal(rate);
        testLoopback(rate);
    }
    testNoCarriers();
    testLevel();
    testRampToSilence();
    testIdleClock();
    testChangeOthers();

    if (g_failures == 0) {
        std::printf("all carrier radio tests passed\n");
    }

    return g_failures == 0 ? 0 : 1;
}
