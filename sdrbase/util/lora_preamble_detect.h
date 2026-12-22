///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// Accumulated-energy LoRa preamble detection.                                   //
// Ported from gr-lora_sdr PR #163 by Alixpat (GPL-3.0-or-later)                 //
// (https://github.com/tapparelj/gr-lora_sdr/pull/163): the preamble is detected //
// on the sum of the dechirped spectra of the last n_up_req windows instead of   //
// n_up_req consecutive identical hard symbol decisions, so a single noisy       //
// symbol near the sensitivity limit no longer loses the frame. The strongest    //
// bin must exceed a Gamma-tail threshold for a target per-window false alarm    //
// probability, the oldest two windows must carry preamble energy, and a few     //
// weak windows among the rest are tolerated.                                    //
///////////////////////////////////////////////////////////////////////////////////

#ifndef _UTIL_LORAPREAMBLEDETECT_H_
#define _UTIL_LORAPREAMBLEDETECT_H_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

class LoRaPreambleDetector
{
public:
    //! Target false alarm probability per window of the detection threshold.
    static constexpr double m_detPfa = 1e-6;
    //! Minimum energy of a saved window relative to the strongest one.
    static constexpr float m_detMinRatio = 0.25f;

    //! Configure for the current spreading factor and required preamble length.
    void init(unsigned int requiredUpchirps, unsigned int symbolCount)
    {
        m_n = requiredUpchirps;
        m_nbSymbols = symbolCount;
        m_spec.assign(static_cast<size_t>(requiredUpchirps) * symbolCount, 0.0f);
        m_acc.assign(symbolCount, 0.0f);
        reset();
        m_thresh = 0.0f;

        if (m_n == 0 || m_nbSymbols == 0) {
            return;
        }

        // Without signal each bin of the sum of n spectra follows a Gamma
        // distribution of shape n once normalized by the noise power. Find by
        // bisection the value exceeded by one of the N bins with probability
        // m_detPfa, expressed relative to the mean of the accumulated spectrum.
        const double pBin = m_detPfa / static_cast<double>(m_nbSymbols);
        double lo = 0.0;
        double hi = 200.0;
        for (int it = 0; it < 100; it++) {
            const double x = 0.5 * (lo + hi);
            double term = 1.0;
            double tail = 1.0;
            for (unsigned int j = 1; j < m_n; j++) {
                term *= x / static_cast<double>(j);
                tail += term;
            }
            if (std::exp(-x) * tail > pBin) {
                lo = x;
            } else {
                hi = x;
            }
        }
        m_thresh = static_cast<float>(hi / static_cast<double>(m_n));
    }

    //! Clear the window history (keeps the threshold).
    void reset()
    {
        m_cnt = 0;
        m_run = 0;
        m_prevBin = 0;
    }

    float threshold() const { return m_thresh; }
    unsigned int windowCount() const { return m_n; }
    bool isFull() const { return m_n > 0 && m_cnt == m_n; }

    //! Slot for the next window spectrum; drops the oldest window when full.
    unsigned int prepareStore()
    {
        if (m_n > 0 && m_cnt == m_n) {
            if (m_n > 1) {
                std::move(m_spec.begin() + m_nbSymbols, m_spec.end(), m_spec.begin());
            }
            m_cnt--;
        }
        return m_cnt;
    }

    //! Pointer to the squared-magnitude spectrum of a stored window slot.
    float* slot(unsigned int index)
    {
        return m_spec.data() + static_cast<size_t>(index) * m_nbSymbols;
    }

    void commitStore() { m_cnt++; }

    //! True when the accumulated spectra hold a preamble; kHat is its strongest bin.
    bool evaluate(unsigned int& kHat)
    {
        if (m_n == 0 || m_nbSymbols == 0 || m_cnt != m_n) {
            return false;
        }

        double specSum = 0.0;
        unsigned int kMax = 0;
        for (unsigned int k = 0; k < m_nbSymbols; k++) {
            float acc = 0.0f;
            for (unsigned int w = 0; w < m_n; w++) {
                acc += m_spec[static_cast<size_t>(w) * m_nbSymbols + k];
            }
            m_acc[k] = acc;
            specSum += acc;
            if (acc > m_acc[kMax]) {
                kMax = k;
            }
        }

        const double noiseEst = specSum / static_cast<double>(m_nbSymbols);
        const int halfBins = static_cast<int>(m_nbSymbols / 2);
        const int diff = modInt(static_cast<int>(kMax) - m_prevBin + halfBins,
                                static_cast<int>(m_nbSymbols)) - halfBins;
        if (noiseEst > 0.0 && m_acc[kMax] > m_thresh * noiseEst
            && (m_run == 0 || std::abs(diff) <= 1))
        {
            m_run++;
            m_prevBin = static_cast<int>(kMax);

            // Energy of each window around the detected bin.
            std::vector<float> winEn(m_n, 0.0f);
            for (unsigned int w = 0; w < m_n; w++) {
                for (int d = -1; d <= 1; d++) {
                    winEn[w] = std::max(winEn[w],
                        m_spec[static_cast<size_t>(w) * m_nbSymbols
                               + modInt(static_cast<int>(kMax) + d, static_cast<int>(m_nbSymbols))]);
                }
            }
            const float winEnMin = m_detMinRatio
                * *std::max_element(winEn.begin(), winEn.end());

            // With a strong signal a single window is enough to exceed the
            // threshold while the other ones still contain the noise preceding
            // the frame. The CFO and STO estimations use all the saved
            // windows, so wait until the two oldest ones contain the preamble.
            // A few weak windows are tolerated among the following ones, but
            // not more, which rejects short bursts.
            const unsigned int nOldest = std::min<unsigned int>(2, m_n);
            unsigned int weakOldest = 0;
            unsigned int weak = 0;
            for (unsigned int w = 0; w < m_n; w++) {
                if (winEn[w] > winEnMin) {
                    continue;
                }
                if (w < nOldest) {
                    weakOldest++;
                } else {
                    weak++;
                }
            }
            if (weakOldest == 0 && weak <= (m_n - nOldest) / 3) {
                m_cnt = 0;
                m_run = 0;
                kHat = kMax;
                return true;
            }
        } else {
            m_run = 0;
        }
        return false;
    }

private:
    static int modInt(int a, int b)
    {
        if (b <= 0) {
            return 0;
        }
        return (a % b + b) % b;
    }

    unsigned int m_n = 0;                 //!< required consecutive upchirps (preamble - 3)
    unsigned int m_nbSymbols = 0;         //!< FFT bins (2^SF)
    unsigned int m_cnt = 0;               //!< windows saved
    unsigned int m_run = 0;               //!< consecutive windows above threshold
    int m_prevBin = 0;                    //!< strongest bin at the previous window
    float m_thresh = 0.0f;                //!< threshold relative to the accumulated spectrum mean
    std::vector<float> m_spec;            //!< squared spectra of the last m_n windows
    std::vector<float> m_acc;             //!< sum of the saved spectra
};

#endif // _UTIL_LORAPREAMBLEDETECT_H_
