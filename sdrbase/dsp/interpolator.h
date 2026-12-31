///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron>                                      //
// Copyright (C) 2015-2016, 2018-2019 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
// Copyright (C) 2015 Hoernchen <la@tfc-server.de>                               //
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

#ifndef INCLUDE_INTERPOLATOR_H
#define INCLUDE_INTERPOLATOR_H

#ifdef USE_SSE2
#include <emmintrin.h>
#endif
#include "dsp/dsptypes.h"
#include "export.h"
#include <stdio.h>

class SDRBASE_API Interpolator {
public:
	Interpolator();
	~Interpolator();

	void create(int phaseSteps, double sampleRate, double cutoff, double nbTapsPerPhase = 4.5);
	//! Low pass with a Kaiser window: flat to passband, attenuationdB from stopband (Hz at sampleRate)
	void createKaiser(int phaseSteps, double sampleRate, double passband, double stopband, double attenuationdB);
	void free();

	// Only stores a sample in the filter's history, no output: for a caller that bypasses the interpolator (at a
	// distance of 1) but may use it later, which then goes on from recent samples and not from stale ones or zeros
	void push(const Complex& next)
	{
		advanceFilter(next);
	}

	// Original code allowed for upsampling, but was never used that way
	// The decimation factor should always be lower than 2 for proper work
	bool decimate(Real *distance, const Complex& next, Complex* result)
	{
		advanceFilter(next);
		*distance -= 1.0;

		if (*distance >= 1.0) {
			return false;
		}

		doInterpolate((int) floor(*distance * (Real)m_phaseSteps), result);

		return true;
	}

	// interpolation simplified from the generalized resampler
	bool interpolate(Real *distance, const Complex& next, Complex* result)
	{
	    bool consumed = false;

        if (*distance >= 1.0)
        {
            advanceFilter(next);
            *distance -= 1.0;
            consumed = true;
        }

        doInterpolate((int)floor(*distance * (Real)m_phaseSteps), result);

        return consumed;
	}

	// original interpolator which is actually an arbitrary rational resampler P/Q for any positive P, Q
	// sampling frequency must be the highest of the two
	bool resample(Real* distance, const Complex& next, bool* consumed, Complex* result)
	{
		while (*distance >= 1.0)
		{
			if (!(*consumed))
			{
				advanceFilter(next);
				*distance -= 1.0;
				*consumed = true;
			}
			else
			{
				return false;
			}
		}

		doInterpolate((int)floor(*distance * (Real)m_phaseSteps), result);

		return true;
	}

private:
	float* m_taps;
	float* m_alignedTaps;
	std::vector<Complex> m_samples; //!< Delay line, stored twice
	int m_ptr;
	int m_phaseSteps;
	int m_nTaps;

	static void createPolyphaseLowPass(
	    std::vector<Real>& taps,
	    int phaseSteps,
	    double gain,
	    double sampleRateHz,
	    double cutoffFreqHz,
	    double transitionWidthHz,
	    double oobAttenuationdB);
	static double besselI0(double x);
	void initPolyphase(const std::vector<Real>& taps, int phaseSteps);

    static void createPolyphaseLowPass(
        std::vector<Real>& taps,
        int phaseSteps,
        double gain,
        double sampleRateHz,
        double cutoffFreqHz,
        double nbTapsPerPhase);

	void createTaps(int nTaps, double sampleRate, double cutoff, std::vector<Real>* taps);

	void advanceFilter(const Complex& next)
	{
		m_ptr--;

		if (m_ptr < 0) {
		    m_ptr = m_nTaps - 1;
		}

		m_samples[m_ptr] = next;
		m_samples[m_ptr + m_nTaps] = next;
	}

    void advanceFilter()
    {
        m_ptr--;

        if (m_ptr < 0) {
            m_ptr = m_nTaps - 1;
        }

        m_samples[m_ptr] = 0;
        m_samples[m_ptr + m_nTaps] = 0;
    }

	void doInterpolate(int phase, Complex* result)
	{
		if (phase < 0) {
		    phase = 0;
		}

		// The samples are stored twice, so the last m_nTaps samples are always contiguous
		const float* src = (const float*)&m_samples[m_ptr];
		const float* filter = &m_alignedTaps[phase * m_nTaps * 2];
#if USE_SSE2
		// Four independent sums: each addition does not have to wait for the previous one
		__m128 sum0 = _mm_setzero_ps();
		__m128 sum1 = _mm_setzero_ps();
		__m128 sum2 = _mm_setzero_ps();
		__m128 sum3 = _mm_setzero_ps();
		const int todo = m_nTaps / 2;
		int i = 0;

		for (; i + 4 <= todo; i += 4)
		{
			sum0 = _mm_add_ps(sum0, _mm_mul_ps(_mm_loadu_ps(src), _mm_load_ps(filter)));
			sum1 = _mm_add_ps(sum1, _mm_mul_ps(_mm_loadu_ps(src + 4), _mm_load_ps(filter + 4)));
			sum2 = _mm_add_ps(sum2, _mm_mul_ps(_mm_loadu_ps(src + 8), _mm_load_ps(filter + 8)));
			sum3 = _mm_add_ps(sum3, _mm_mul_ps(_mm_loadu_ps(src + 12), _mm_load_ps(filter + 12)));
			src += 16;
			filter += 16;
		}

		for (; i < todo; i++)
		{
			sum0 = _mm_add_ps(sum0, _mm_mul_ps(_mm_loadu_ps(src), _mm_load_ps(filter)));
			src += 4;
			filter += 4;
		}

		const __m128 sum = _mm_add_ps(_mm_add_ps(sum0, sum1), _mm_add_ps(sum2, sum3));

		// add upper half to lower half and store
		_mm_storel_pi((__m64*)result, _mm_add_ps(sum, _mm_movehl_ps(sum, sum)));
#else
		Real rAcc = 0;
		Real iAcc = 0;

		for (int i = 0; i < m_nTaps; i++)
		{
			rAcc += src[2 * i] * filter[2 * i];
			iAcc += src[2 * i + 1] * filter[2 * i + 1];
		}

		*result = Complex(rAcc, iAcc);
#endif
	}
};

#endif // INCLUDE_INTERPOLATOR_H
