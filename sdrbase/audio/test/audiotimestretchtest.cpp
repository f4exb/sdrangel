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

// Self test of AudioTimeStretch, not built by default:
//   cmake --build <build dir> --target audiotimestretchtest
// Prints the time per input sample at the end (information, not checked).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "audio/audiotimestretch.h"

static int s_passed = 0;
static int s_failed = 0;

static void check(bool ok, const char *what)
{
    if (ok)
    {
        s_passed++;

        if (std::getenv("TEST_VERBOSE")) { // the measured values of the passed checks too
            std::printf("ok: %s\n", what);
        }
    }
    else
    {
        s_failed++;
        std::printf("FAIL: %s\n", what);
    }
}

struct Collector
{
    std::vector<qint16> m_samples;
    void push(qint16 s) { m_samples.push_back(s); }
};

static std::vector<qint16> tone(double frequency, double amplitude, int rate, int count)
{
    std::vector<qint16> v(count);

    for (int i = 0; i < count; i++) {
        v[i] = static_cast<qint16>(std::lround(amplitude * std::sin(2.0 * M_PI * frequency * i / rate)));
    }

    return v;
}

// 150 Hz voiced sound: harmonics to 3.4 kHz with two formants (as the FreeDV loop tests' bursts)
static std::vector<qint16> harmonic(double f0, double peak, int rate, int count)
{
    std::vector<double> x(count, 0.0);

    for (int k = 1; k * f0 < 3400.0; k++)
    {
        const double f = k * f0;
        const double g = 1.0 / std::sqrt(k) * (1.0 + 2.0 * std::exp(-std::pow((f - 700.0) / 250.0, 2))
            + 1.5 * std::exp(-std::pow((f - 1200.0) / 300.0, 2)));

        for (int i = 0; i < count; i++) {
            x[i] += g * std::sin(2.0 * M_PI * f * i / rate + 0.3 * k * k);
        }
    }

    const double m = *std::max_element(x.begin(), x.end(), [](double a, double b) { return std::fabs(a) < std::fabs(b); });
    std::vector<qint16> v(count);

    for (int i = 0; i < count; i++) {
        v[i] = static_cast<qint16>(std::lround(x[i] * peak / std::fabs(m)));
    }

    return v;
}

static std::vector<qint16> stretch(AudioTimeStretch& ts, const std::vector<qint16>& in)
{
    Collector c;

    for (qint16 s : in) {
        ts.push(s, c);
    }

    return c.m_samples;
}

static double rms(const std::vector<qint16>& v, size_t from, size_t to)
{
    double sum = 0.0;

    for (size_t i = from; i < to; i++) {
        sum += static_cast<double>(v[i]) * v[i];
    }

    return std::sqrt(sum / (to - from));
}

// Frequency of the strongest component between lo and hi Hz (Goertzel scan, 0.01 Hz steps, parabolic peak)
static double peakFrequency(const std::vector<qint16>& v, size_t from, size_t to, int rate, double lo, double hi)
{
    std::vector<double> p;

    for (double f = lo; f <= hi; f += 0.01)
    {
        const double w = 2.0 * M_PI * f / rate;
        double re = 0.0, im = 0.0;

        for (size_t i = from; i < to; i++)
        {
            const double h = 0.5 - 0.5 * std::cos(2.0 * M_PI * (i - from) / (to - from));
            re += h * v[i] * std::cos(w * i);
            im -= h * v[i] * std::sin(w * i);
        }

        p.push_back(re * re + im * im);
    }

    const size_t k = std::max_element(p.begin(), p.end()) - p.begin();
    double d = 0.0;

    if ((k > 0) && (k + 1 < p.size()))
    {
        const double a = p[k - 1], b = p[k], c = p[k + 1];
        const double den = a - 2.0 * b + c;
        d = (den != 0.0) ? 0.5 * (a - c) / den : 0.0;
    }

    return lo + (k + d) * 0.01;
}

static int maxStep(const std::vector<qint16>& v, size_t from, size_t to)
{
    int m = 0;

    for (size_t i = from + 1; i < to; i++) {
        m = std::max(m, std::abs(static_cast<int>(v[i]) - static_cast<int>(v[i - 1])));
    }

    return m;
}

static void testLength()
{
    const int rate = 8000;
    const std::vector<qint16> in = harmonic(150.0, 16000.0, rate, 10 * rate);

    for (double ratio : {0.5, 0.8, 0.96, 1.0, 1.04, 1.25, 2.0})
    {
        AudioTimeStretch ts;
        ts.setSampleRate(rate);
        ts.setRatio(ratio);
        const std::vector<qint16> out = stretch(ts, in);
        const double expected = ratio * in.size();
        // what is held: up to a window and the search range of input, and a hop of output
        const double slack = ratio * ts.getLatency() + ts.getSampleRate() * 0.012 + 1;
        char what[128];
        std::snprintf(what, sizeof(what), "length at ratio %.2f: %zu, expected %.0f (-%.0f)", ratio, out.size(), expected, slack);
        check((out.size() <= expected) && (out.size() >= expected - slack), what);
    }
}

// Tones and the voiced sound keep their pitch (0.5 %) and level (0.3 dB); no sample step larger than the signal's
// own steepest (a join off the waveform would make one); the 12 ms level does not dip (phase cancelling at a join)
static void testPitchLevelJoins()
{
    const int rate = 8000;

    struct Case { const char *name; double f; bool harmonic; };
    const Case cases[] = {{"tone 100 Hz", 100.0, false}, {"tone 150 Hz", 150.0, false}, {"tone 440 Hz", 440.0, false},
        {"tone 1000 Hz", 1000.0, false}, {"tone 3000 Hz", 3000.0, false}, {"voiced 150 Hz", 150.0, true},
        {"voiced 95 Hz", 95.0, true}, {"voiced 230 Hz", 230.0, true}};

    for (const Case& cs : cases)
    {
        const std::vector<qint16> in = cs.harmonic ? harmonic(cs.f, 16000.0, rate, 6 * rate) : tone(cs.f, 16000.0, rate, 6 * rate);
        const int inStep = maxStep(in, 0, in.size());

        for (double ratio : {0.8, 0.96, 1.04, 1.25})
        {
            AudioTimeStretch ts;
            ts.setSampleRate(rate);
            ts.setRatio(ratio);
            const std::vector<qint16> out = stretch(ts, in);
            const size_t from = rate / 2, to = out.size() - rate / 2;
            char what[160];

            const double fIn = peakFrequency(in, rate / 2, in.size() - rate / 2, rate, cs.f * 0.98, cs.f * 1.02);
            const double fOut = peakFrequency(out, from, to, rate, cs.f * 0.98, cs.f * 1.02);
            std::snprintf(what, sizeof(what), "%s ratio %.2f: pitch %.3f Hz (input %.3f)", cs.name, ratio, fOut, fIn);
            check(std::fabs(fOut / fIn - 1.0) < 0.005, what);

            const double dB = 20.0 * std::log10(rms(out, from, to) / rms(in, rate / 2, in.size() - rate / 2));
            std::snprintf(what, sizeof(what), "%s ratio %.2f: level %+.2f dB", cs.name, ratio, dB);
            check(std::fabs(dB) < 0.3, what);

            const int step = maxStep(out, 0, out.size());
            std::snprintf(what, sizeof(what), "%s ratio %.2f: largest sample step %d (input %d)", cs.name, ratio, step, inStep);
            check(step <= inStep * 1.05 + 2, what);

            // 12 ms windows (one hop): none more than 1 dB under the median (the voiced sound: its period is
            // longer than 12 ms below 84 Hz, so 24 ms windows for it)
            const size_t w = cs.harmonic ? (rate * 24) / 1000 : (rate * 12) / 1000;
            std::vector<double> levels;

            for (size_t i = from; i + w <= to; i += w) {
                levels.push_back(rms(out, i, i + w));
            }

            std::vector<double> sorted = levels;
            std::sort(sorted.begin(), sorted.end());
            const double median = sorted[sorted.size() / 2];
            const double dip = 20.0 * std::log10(sorted.front() / median);
            std::snprintf(what, sizeof(what), "%s ratio %.2f: deepest level dip %.2f dB", cs.name, ratio, dip);
            check(dip > -1.0, what);
        }
    }
}

// Ratio 1.0: the input comes out unchanged, from the start; and again after a time at another ratio (shifted by
// what that time changed)
static void testPassThrough()
{
    const int rate = 8000;
    std::mt19937 gen(7);
    std::uniform_int_distribution<int> dist(-32768, 32767);
    std::vector<qint16> in(5 * rate);

    std::generate(in.begin(), in.end(), [&]() { return static_cast<qint16>(dist(gen)); });

    {
        AudioTimeStretch ts;
        ts.setSampleRate(rate);
        const std::vector<qint16> out = stretch(ts, in);
        bool same = !out.empty();

        for (size_t i = 0; i < out.size(); i++) {
            same = same && (out[i] == in[i]);
        }

        char what[128];
        std::snprintf(what, sizeof(what), "ratio 1.0: %zu samples out, equal to the input", out.size());
        check(same && (out.size() + ts.getLatency() + rate / 50 >= in.size()), what);
    }

    {
        AudioTimeStretch ts;
        ts.setSampleRate(rate);
        ts.setRatio(0.9);
        Collector c;

        for (int i = 0; i < 2 * rate; i++) {
            ts.push(in[i], c);
        }

        ts.setRatio(1.0);

        for (size_t i = 2 * rate; i < in.size(); i++) {
            ts.push(in[i], c);
        }

        // the last 2 s of output: one constant shift against the input
        const std::vector<qint16>& out = c.m_samples;
        const size_t from = out.size() - 2 * rate;
        long shift = -1;

        for (long d = 0; d < 2 * rate; d++)
        {
            bool same = true;

            for (size_t i = from; same && (i < out.size()); i++) {
                same = (i + d < in.size()) && (out[i] == in[i + d]);
            }

            if (same)
            {
                shift = d;
                break;
            }
        }

        char what[128];
        std::snprintf(what, sizeof(what), "ratio 0.9 then 1.0: the last 2 s equal to the input shifted by %ld", shift);
        check(shift > 0, what);
    }
}

// The ratio changes while running: each part's length follows its ratio, pitch and joins as before
static void testRatioChange()
{
    const int rate = 8000;
    const std::vector<qint16> in = harmonic(150.0, 16000.0, rate, 9 * rate);
    const int inStep = maxStep(in, 0, in.size());
    AudioTimeStretch ts;
    ts.setSampleRate(rate);
    Collector c;
    const double ratios[] = {0.96, 1.04, 0.9};
    size_t counts[3];

    for (int part = 0; part < 3; part++)
    {
        ts.setRatio(ratios[part]);
        const size_t before = c.m_samples.size();

        for (int i = part * 3 * rate; i < (part + 1) * 3 * rate; i++) {
            ts.push(in[i], c);
        }

        counts[part] = c.m_samples.size() - before;
    }

    for (int part = 0; part < 3; part++)
    {
        const double expected = ratios[part] * 3 * rate;
        const double slack = ts.getLatency() + rate * 0.012 + 1;
        char what[128];
        std::snprintf(what, sizeof(what), "ratio change, part %d at %.2f: %zu samples, expected %.0f +-%.0f", part, ratios[part], counts[part], expected, slack);
        check(std::fabs(counts[part] - expected) <= slack, what);
    }

    const std::vector<qint16>& out = c.m_samples;
    const double f = peakFrequency(out, rate / 2, out.size() - rate / 2, rate, 147.0, 153.0);
    const int step = maxStep(out, 0, out.size());
    char what[128];
    std::snprintf(what, sizeof(what), "ratio change: pitch %.3f Hz, largest step %d (input %d)", f, step, inStep);
    check((std::fabs(f / 150.0 - 1.0) < 0.005) && (step <= inStep * 1.05 + 2), what);
}

static void testSilence()
{
    AudioTimeStretch ts;
    ts.setRatio(0.96);
    const std::vector<qint16> out = stretch(ts, std::vector<qint16>(8000, 0));
    check(std::all_of(out.begin(), out.end(), [](qint16 s) { return s == 0; }) && !out.empty(), "silence stays silence");
}

static void bench()
{
    const int rate = 8000;
    const std::vector<qint16> in = harmonic(150.0, 16000.0, rate, 60 * rate);
    AudioTimeStretch ts;
    ts.setSampleRate(rate);
    ts.setRatio(0.96);
    Collector c;
    c.m_samples.reserve(in.size());
    const auto t0 = std::chrono::steady_clock::now();

    for (qint16 s : in) {
        ts.push(s, c);
    }

    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
    std::printf("bench 8000 S/s ratio 0.96: %.1f ns per input sample (%.3f %% of one core at 8 kS/s)\n",
        ns / in.size(), ns / in.size() * rate / 1e7);
}

int main()
{
    testLength();
    testPitchLevelJoins();
    testPassThrough();
    testRatioChange();
    testSilence();
    bench();

    std::printf("%d passed, %d failed\n", s_passed, s_failed);
    return s_failed == 0 ? 0 : 1;
}
