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

#ifndef MODEMCELLULAR_SPEECHMETER_H_
#define MODEMCELLULAR_SPEECHMETER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "export.h"

template <typename Type, uint32_t Order> class IIRFilter;

namespace modemcellular
{

// What a speech meter counted: where the samples landed on the level scale, how many reached the
// limit, and how the energy splits into six bands of the telephone band. Every sample of the call
// counts (the phone transmits all the time). Levels are relative to the reference (1.0 = 0 dB).
struct MODEMCELLULAR_API SpeechStats
{
    static constexpr int kBins = 16;
    static constexpr double kLowDb = -40.0;      // the scale: kLowDb .. kHighDb in kBins bins
    static constexpr double kHighDb = 4.0;
    static constexpr int kBands = 6;
    // band edges in Hz: 300-500, 500-800, 800-1200, 1200-2000, 2000-3000, 3000-3400
    static const std::array<double, kBands + 1> kBandEdges;

    // samples per level bin; samples below the scale (silence) are in no bin, only in `samples`: the
    // pauses of speech would fill the lowest bin and dwarf the speech in a drawing of the bins
    std::array<uint64_t, kBins> bins{};
    uint64_t samples = 0;
    uint64_t atLimit = 0;                   // samples at or above the limit
    double energy = 0.0;                    // sum of the squared samples
    std::array<double, kBands> bandEnergy{};
    double peak = 0.0;                      // largest sample (absolute)
    // of the meter: its limit (relative to the reference) and the reference as deviation (Hz at
    // 1.0); 0: not known (stats not from a meter)
    double limit = 0.0;
    double referenceHz = 0.0;

    void add(const SpeechStats& other);
    bool empty() const { return samples == 0; }
    // the level 99 % of the samples are below (upper edge of that bin), dB
    double p99Db() const;
    // share of the samples at the limit, 0..1
    double limitShare() const;
    // level (rms of the samples), dB
    double levelDb() const;
    // each band's energy relative to the whole energy, dB
    std::array<double, kBands> bandsDb() const;
};

// Measures one direction of speech of a call, at 8 kHz: the last two seconds (in steps of 200 ms)
// and the whole call, every sample. The limit is where the stage clips (the red line), relative to
// the reference. Not thread safe: the owner copies the stats out.
class MODEMCELLULAR_API SpeechMeter
{
public:
    static constexpr double kSampleRate = 8000.0;
    static constexpr int kBlock = 160;          // 20 ms
    static constexpr int kStep = 1600;          // 200 ms
    static constexpr int kSteps = 10;           // 2 s

    // referenceHz: the deviation of 1.0 (NMT 3 kHz, AMPS 2.9 kHz), for the peak and the limit in Hz;
    // 0: not a deviation
    explicit SpeechMeter(double limit, double referenceHz = 0.0);
    ~SpeechMeter();
    SpeechMeter(const SpeechMeter&) = delete;
    SpeechMeter& operator=(const SpeechMeter&) = delete;

    void process(const float* samples, int count);
    // the last two seconds (the steps that are complete, and the one being filled)
    SpeechStats recent() const;
    // the whole call so far
    const SpeechStats& call() const { return m_call; }
    double limit() const { return m_limit; }
    // a new call
    void reset();

private:
    void endBlock();

    double m_limit;
    double m_referenceHz;
    struct Coeffs { std::array<double, 3> a; std::array<double, 3> b; };
    std::vector<Coeffs> m_coeffs;                                   // per band
    std::vector<std::unique_ptr<IIRFilter<double, 2>>> m_filters;  // two sections per band
    float m_block[kBlock] = {};
    double m_bandBlock[SpeechStats::kBands];
    int m_blockFill;
    std::array<SpeechStats, kSteps> m_steps;
    int m_step;                                 // the step being filled
    int m_stepFill;                             // its samples
    SpeechStats m_call;
};

} // namespace modemcellular

#endif // MODEMCELLULAR_SPEECHMETER_H_
