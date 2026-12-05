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

// Self test of AudioRateConverter, not built by default:
//   cmake --build <build dir> --target audiorateconvertertest
// Prints the time per output sample of a few stages at the end (information, not checked).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "audio/audiofifo.h"
#include "audio/audioblockwriter.h"
#include "audio/audiorateconverter.h"

static int s_passed = 0;
static int s_failed = 0;

static void check(bool ok, const char *what)
{
    if (ok) {
        s_passed++;
    } else {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

static std::vector<AudioSample> tone(double frequency, double amplitude, int sampleRate, int count)
{
    std::vector<AudioSample> v(count);

    for (int i = 0; i < count; i++)
    {
        qint16 s = (qint16) std::lround(amplitude * std::sin(2.0 * M_PI * frequency * i / sampleRate));
        v[i] = AudioSample{s, (qint16) -s};
    }

    return v;
}

// Everything pushed through the stage, as the writer's FIFO receives it
static std::vector<AudioSample> run(AudioRateConverter& converter, const std::vector<AudioSample>& in, int outputRate)
{
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 2.0 * in.size() / outputRate + 1.0, outputRate);

    for (const auto& s : in) {
        converter.push(s, writer);
    }

    writer.flush();
    std::vector<AudioSample> out(fifo.fill());

    if (!out.empty()) {
        out.resize(fifo.read(reinterpret_cast<quint8*>(out.data()), static_cast<uint32_t>(out.size())));
    }

    return out;
}

static std::vector<AudioSample> convert(int inputRate, int outputRate, double passband, const std::vector<AudioSample>& in)
{
    AudioRateConverter converter;
    converter.setRates(inputRate, outputRate, passband);
    return run(converter, in, outputRate);
}

// RMS of the left channel in dB relative to a sine of this amplitude, without the first and last 0.1 s
static double levelDb(const std::vector<AudioSample>& v, int sampleRate, double amplitude)
{
    std::size_t skip = sampleRate / 10;
    double sum = 0.0;
    std::size_t n = 0;

    for (std::size_t i = skip; i + skip < v.size(); i++, n++) {
        sum += (double) v[i].l * v[i].l;
    }

    return n == 0 ? -999.0 : 10.0 * std::log10(sum / n / (amplitude * amplitude / 2.0));
}

// Frequency from the upward zero crossings (linear between samples), without the first and last 0.1 s
static double frequency(const std::vector<AudioSample>& v, int sampleRate)
{
    std::size_t skip = sampleRate / 10;
    double first = -1.0, last = -1.0;
    int crossings = 0;

    for (std::size_t i = skip; i + 1 + skip < v.size(); i++)
    {
        if ((v[i].l < 0) && (v[i + 1].l >= 0))
        {
            double t = i + (double) -v[i].l / (double) (v[i + 1].l - v[i].l);

            if (first < 0.0) {
                first = t;
            }

            last = t;
            crossings++;
        }
    }

    return crossings < 2 ? 0.0 : (crossings - 1) * (double) sampleRate / (last - first);
}

static bool rightIsMinusLeft(const std::vector<AudioSample>& v)
{
    return std::all_of(v.begin(), v.end(), [](const AudioSample& s) {
        return std::abs((int) s.r + (int) s.l) <= 1;
    });
}

// Equal rates: off, every sample unchanged; setRates reports changes only
static void testPassThrough()
{
    AudioRateConverter converter;
    check(converter.setRates(48000, 48000, 4000.0), "pass through: first setRates is a change");
    check(!converter.isActive(), "pass through: equal rates, stage off");
    check(!converter.setRates(48000, 48000, 4000.0), "pass through: same rates again, no change");

    std::vector<AudioSample> in(10000);
    std::srand(1);

    std::generate(in.begin(), in.end(), []() {
        return AudioSample{(qint16) (std::rand() - RAND_MAX / 2), (qint16) (std::rand() - RAND_MAX / 2)};
    });

    std::vector<AudioSample> out = run(converter, in, 48000);
    bool same = out.size() == in.size();

    for (std::size_t i = 0; same && (i < in.size()); i++) {
        same = (out[i].l == in[i].l) && (out[i].r == in[i].r);
    }

    check(same, "pass through: samples unchanged");

    AudioRateConverter off;
    off.setRates(0, 44100, 4000.0);
    check(!off.isActive(), "pass through: input rate 0, stage off");
    off.setRates(48000, 0, 4000.0);
    check(!off.isActive(), "pass through: output rate 0, stage off");
    check(off.setRates(48000, 44100, 4000.0) && off.isActive(), "pass through: rates differ, stage on");
    check(!off.setRates(48000, 44100, 4000.0), "pass through: unchanged rates do not rebuild");
}

// Output count, level and tone frequency at the codec setting (flat to 4 kHz) and full band
static void testRates()
{
    struct Case { int in; int out; double passband; double f; const char *name; };
    const Case cases[] = {
        {48000, 44100, 4000.0, 1000.0, "48000->44100 codec 1 kHz"},
        {48000, 44100, 4000.0, 3000.0, "48000->44100 codec 3 kHz"},
        {48000, 22050, 4000.0, 1000.0, "48000->22050 codec 1 kHz"},
        {48000, 11025, 4000.0, 1000.0, "48000->11025 codec 1 kHz"},
        {48000, 11025, 4000.0, 3000.0, "48000->11025 codec 3 kHz"},
        {48000, 32000, 4000.0, 1000.0, "48000->32000 codec 1 kHz"},
        {48000, 88200, 4000.0, 1000.0, "48000->88200 codec 1 kHz"},
        {48000, 96000, 4000.0, 3000.0, "48000->96000 codec 3 kHz"},
        {48000, 8000, 4000.0, 1000.0, "48000->8000 guard 1 kHz"},
        {8000, 6000, 4000.0, 1000.0, "8000->6000 guard 1 kHz"},
        {48000, 44100, 1e9, 15000.0, "48000->44100 full band 15 kHz"},
        {44100, 48000, 1e9, 1000.0, "44100->48000 full band 1 kHz"},
        {44100, 48000, 1e9, 15000.0, "44100->48000 full band 15 kHz"},
    };
    const double amplitude = 16384.0;
    const int seconds = 10;
    char what[200];

    for (const auto& c : cases)
    {
        std::vector<AudioSample> out = convert(c.in, c.out, c.passband, tone(c.f, amplitude, c.in, c.in * seconds));
        long expected = (long) seconds * c.out;
        long count = (long) out.size();
        double level = levelDb(out, c.out, amplitude);
        double f = frequency(out, c.out);
        std::printf("%-32s out %ld (expected %ld) level %+.4f dB tone %.4f Hz\n", c.name, count, expected, level, f);

        std::snprintf(what, sizeof(what), "%s: output count %ld (got %ld)", c.name, expected, count); // no extra sample at the start
        check(count == expected, what);
        std::snprintf(what, sizeof(what), "%s: level within 0.05 dB (got %+.4f dB)", c.name, level);
        check(std::fabs(level) < 0.05, what);
        std::snprintf(what, sizeof(what), "%s: tone within 10 ppm (got %.4f Hz)", c.name, f);
        check(std::fabs(f - c.f) < c.f * 1e-5, what);
        std::snprintf(what, sizeof(what), "%s: right channel is minus left", c.name);
        check(rightIsMinusLeft(out), what);
    }
}

// What lies above the output's half rate must not come back as an alias
static void testStopBand()
{
    const double amplitude = 16384.0;
    std::vector<AudioSample> out = convert(48000, 44100, 4000.0, tone(23000.0, amplitude, 48000, 48000 * 4));
    double level = levelDb(out, 44100, amplitude);
    std::printf("48000->44100 codec 23 kHz        level %+.1f dB\n", level);
    check(level < -60.0, "stop band: 23 kHz into 44100 at least 60 dB down");

    out = convert(48000, 11025, 4000.0, tone(7000.0, amplitude, 48000, 48000 * 4));
    level = levelDb(out, 11025, amplitude);
    std::printf("48000->11025 codec 7 kHz         level %+.1f dB\n", level);
    check(level < -60.0, "stop band: 7 kHz into 11025 at least 60 dB down");
}

// A full scale square wave rings past full scale: it must saturate, not wrap around
static void testSaturation()
{
    std::vector<AudioSample> in(48000);

    for (std::size_t i = 0; i < in.size(); i++)
    {
        qint16 s = ((i / 240) % 2) == 0 ? 32767 : -32768; // 100 Hz
        in[i] = AudioSample{s, s};
    }

    std::vector<AudioSample> out = convert(48000, 44100, 4000.0, in);
    int maxStep = 0;

    for (std::size_t i = 1; i < out.size(); i++) {
        maxStep = std::max(maxStep, std::abs((int) out[i].l - (int) out[i - 1].l));
    }

    std::printf("48000->44100 square full scale   largest step %d\n", maxStep);
    check(maxStep < 50000, "saturation: no wrap around on a full scale square wave");
}

// A rate change rebuilds the stage, the new rate applies at once
static void testRateChange()
{
    AudioRateConverter converter;
    converter.setRates(48000, 44100, 4000.0);
    std::vector<AudioSample> in = tone(1000.0, 16384.0, 48000, 48000);
    std::vector<AudioSample> out = run(converter, in, 44100);
    check(out.size() == 44100, "rate change: 1 s at 44100");
    check(converter.setRates(48000, 48000, 4000.0) && !converter.isActive(), "rate change: back to 48000, stage off");
    out = run(converter, in, 48000);
    check(out.size() == in.size(), "rate change: 1 s at 48000, unchanged");
    check(converter.setRates(48000, 32000, 4000.0) && converter.isActive(), "rate change: to 32000, stage on");
    out = run(converter, in, 32000);
    check(out.size() == 32000, "rate change: 1 s at 32000");
}

static void bench(int inputRate, int outputRate, double passband, const char *name)
{
    std::vector<AudioSample> in = tone(1000.0, 16384.0, inputRate, inputRate * 20);
    AudioRateConverter converter;
    converter.setRates(inputRate, outputRate, passband);
    AudioFifo fifo;
    AudioBlockWriter writer(&fifo, 1.0, outputRate);
    std::vector<AudioSample> drain(outputRate);
    long outputs = 0;
    auto start = std::chrono::steady_clock::now();

    for (std::size_t i = 0; i < in.size(); i++)
    {
        converter.push(in[i], writer);

        if ((i % 4800) == 0) { // keep the FIFO from filling, as the output would
            outputs += fifo.read(reinterpret_cast<quint8*>(drain.data()), static_cast<uint32_t>(drain.size()));
        }
    }

    writer.flush();
    outputs += fifo.read(reinterpret_cast<quint8*>(drain.data()), static_cast<uint32_t>(drain.size()));
    double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    std::printf("bench %-28s %.1f ns per output sample (stage + writer + FIFO)\n", name, ns / outputs);
}

// The consumer's own buffer as the sink (a microphone on its way to a modulator): the same samples as the writer
// gets, for both directions and at equal rates
struct VectorSink
{
    std::vector<AudioSample> m_samples;
    void push(const AudioSample& sample) { m_samples.push_back(sample); }
};

static void testBufferSink()
{
    const int cases[][2] = {{44100, 48000}, {48000, 44100}, {48000, 48000}, {11025, 48000}};

    for (const auto& rates : cases)
    {
        std::vector<AudioSample> in = tone(1000.0, 8000.0, rates[0], rates[0]);
        AudioRateConverter toWriter;
        AudioRateConverter toBuffer;
        toWriter.setRates(rates[0], rates[1], 10000.0);
        toBuffer.setRates(rates[0], rates[1], 10000.0);
        std::vector<AudioSample> viaWriter = run(toWriter, in, rates[1]);
        VectorSink sink;

        for (const auto& s : in) {
            toBuffer.push(s, sink);
        }

        bool same = (viaWriter.size() == sink.m_samples.size());

        for (std::size_t i = 0; same && (i < viaWriter.size()); i++) {
            same = (viaWriter[i].l == sink.m_samples[i].l) && (viaWriter[i].r == sink.m_samples[i].r);
        }

        char what[200];
        std::snprintf(what, sizeof(what), "buffer sink %d->%d: same samples as the writer (%zu, %zu)", rates[0], rates[1],
            viaWriter.size(), sink.m_samples.size());
        check(same, what);
    }
}

int main()
{
    testPassThrough();
    testRates();
    testStopBand();
    testSaturation();
    testRateChange();
    testBufferSink();

    bench(48000, 48000, 4000.0, "48000->48000 (off)");
    bench(48000, 44100, 4000.0, "48000->44100 codec");
    bench(48000, 44100, 1e9, "48000->44100 full band");
    bench(48000, 11025, 4000.0, "48000->11025 codec");
    bench(48000, 96000, 4000.0, "48000->96000 codec");

    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed == 0 ? 0 : 1;
}
