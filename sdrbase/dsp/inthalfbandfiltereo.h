///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2020 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
//                                                                               //
// Integer half-band FIR based interpolator and decimator                        //
// This is the even/odd double buffer variant. Really useful only when SIMD is   //
// used                                                                          //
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

#ifndef SDRBASE_DSP_INTHALFBANDFILTEREO_H_
#define SDRBASE_DSP_INTHALFBANDFILTEREO_H_

#include <stdint.h>
#include <cstddef>
#include <cstdlib>
#include <algorithm>
#include <type_traits>
#if defined(USE_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "dsp/dsptypes.h"
#include "dsp/hbfiltertraits.h"

template<typename EOStorageType, typename AccuType, uint32_t HBFilterOrder, bool IQorder>
class IntHalfbandFilterEO {
public:
    IntHalfbandFilterEO()
    {
        m_size = HBFIRFilterTraits<HBFilterOrder>::hbOrder/2;

        for (int i = 0; i < 2*m_size; i++)
        {
            m_even[0][i] = 0;
            m_even[1][i] = 0;
            m_odd[0][i] = 0;
            m_odd[1][i] = 0;
            m_samples[i][0] = 0;
            m_samples[i][1] = 0;
        }

        m_ptr = 0;
        m_state = 0;
    }

    enum DecimateMode
    {
        DecimateCenterMode = 0,
        DecimateLowerMode = 1,
        DecimateUpperMode = 2
    };

    /**
     * Decimate a block of interleaved (I,Q) samples. The stage state machine
     * and rotations are identical to workDecimate{Lower,Upper,}Half but the
     * block loop has no per-sample virtual/pointer-to-member dispatch and the
     * FIR is computed with the current m_ptr parity hoisted out of the loop.
     * Returns the number of output samples written to out (2 ints per sample).
     */
    std::size_t decimateBlock(DecimateMode mode, const qint32* in, std::size_t n, qint32* out)
    {
        switch (mode)
        {
        case DecimateCenterMode:
            return decimateBlockImpl<0>(in, n, out);
        case DecimateLowerMode:
            return decimateBlockImpl<1>(in, n, out);
        default:
            return decimateBlockImpl<2>(in, n, out);
        }
    }

    // downsample by 2, return center part of original spectrum
    bool workDecimateCenter(Sample* sample)
    {
        // insert sample into ring-buffer
        storeSample((FixReal) sample->real(), (FixReal) sample->imag());

        switch(m_state)
        {
            case 0:
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 1;
                // tell caller we don't have a new sample
                return false;

            default:
                // save result
                doFIR(sample);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 0;

                // tell caller we have a new sample
                return true;
        }
    }

    // upsample by 2, return center part of original spectrum - double buffer variant
    bool workInterpolateCenterZeroStuffing(Sample* sampleIn, Sample *SampleOut)
    {
        switch(m_state)
        {
            case 0:
                // insert sample into ring-buffer
                storeSample((FixReal) 0, (FixReal) 0);
                // save result
                doFIR(SampleOut);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 1;
                // tell caller we didn't consume the sample
                return false;

            default:
                // insert sample into ring-buffer
                storeSample((FixReal) sampleIn->real(), (FixReal) sampleIn->imag());
                // save result
                doFIR(SampleOut);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 0;
                // tell caller we consumed the sample
                return true;
        }
    }

    /** Optimized upsampler by 2 not calculating FIR with inserted null samples */
    bool workInterpolateCenter(Sample* sampleIn, Sample *SampleOut)
    {
        switch(m_state)
        {
        case 0:
            // return the middle peak
            SampleOut->setReal(m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][0]);
            SampleOut->setImag(m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][1]);
            m_state = 1;  // next state
            return false; // tell caller we didn't consume the sample

        default:
            // calculate with non null samples
            doInterpolateFIR(SampleOut);

            // insert sample into ring double buffer
            m_samples[m_ptr][0] = sampleIn->real();
            m_samples[m_ptr][1] = sampleIn->imag();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][0] = sampleIn->real();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][1] = sampleIn->imag();

            // advance pointer
            if (m_ptr < (HBFIRFilterTraits<HBFilterOrder>::hbOrder/2) - 1) {
                m_ptr++;
            } else {
                m_ptr = 0;
            }

            m_state = 0; // next state
            return true; // tell caller we consumed the sample
        }
    }

    bool workDecimateCenter(int32_t *x, int32_t *y)
    {
        // insert sample into ring-buffer
        storeSample32(*x, *y);

        switch(m_state)
        {
            case 0:
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 1;
                // tell caller we don't have a new sample
                return false;

            default:
                // save result
                doFIR(x, y);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 0;
                // tell caller we have a new sample
                return true;
        }
    }

    // downsample by 2, return lower half of original spectrum
    bool workDecimateLowerHalf(Sample* sample)
    {
        switch(m_state)
        {
            case 0:
                // insert sample into ring-buffer
                storeSample((FixReal) -sample->imag(), (FixReal) sample->real());
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 1;
                // tell caller we don't have a new sample
                return false;

            case 1:
                // insert sample into ring-buffer
                storeSample((FixReal) -sample->real(), (FixReal) -sample->imag());
                // save result
                doFIR(sample);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 2;
                // tell caller we have a new sample
                return true;

            case 2:
                // insert sample into ring-buffer
                storeSample((FixReal) sample->imag(), (FixReal) -sample->real());
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 3;
                // tell caller we don't have a new sample
                return false;

            default:
                // insert sample into ring-buffer
                storeSample((FixReal) sample->real(), (FixReal) sample->imag());
                // save result
                doFIR(sample);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 0;
                // tell caller we have a new sample
                return true;
        }
    }

    // upsample by 2, from lower half of original spectrum - double buffer variant
    bool workInterpolateLowerHalfZeroStuffing(Sample* sampleIn, Sample *sampleOut)
    {
        Sample s;

        switch(m_state)
        {
        case 0:
            // insert sample into ring-buffer
            storeSample((FixReal) 0, (FixReal) 0);

            // save result
            doFIR(&s);
            sampleOut->setReal(s.imag());
            sampleOut->setImag(-s.real());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 1;

            // tell caller we didn't consume the sample
            return false;

        case 1:
            // insert sample into ring-buffer
            storeSample((FixReal) sampleIn->real(), (FixReal) sampleIn->imag());

            // save result
            doFIR(&s);
            sampleOut->setReal(-s.real());
            sampleOut->setImag(-s.imag());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 2;

            // tell caller we consumed the sample
            return true;

        case 2:
            // insert sample into ring-buffer
            storeSample((FixReal) 0, (FixReal) 0);

            // save result
            doFIR(&s);
            sampleOut->setReal(-s.imag());
            sampleOut->setImag(s.real());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 3;

            // tell caller we didn't consume the sample
            return false;

        default:
            // insert sample into ring-buffer
            storeSample((FixReal) sampleIn->real(), (FixReal) sampleIn->imag());

            // save result
            doFIR(&s);
            sampleOut->setReal(s.real());
            sampleOut->setImag(s.imag());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 0;

            // tell caller we consumed the sample
            return true;
        }
    }

    /** Optimized upsampler by 2 not calculating FIR with inserted null samples */
    bool workInterpolateLowerHalf(Sample* sampleIn, Sample *sampleOut)
    {
        Sample s;

        switch(m_state)
        {
        case 0:
            // return the middle peak
            sampleOut->setReal(m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][1]);  // imag
            sampleOut->setImag(-m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][0]); // - real
            m_state = 1;  // next state
            return false; // tell caller we didn't consume the sample

        case 1:
            // calculate with non null samples
            doInterpolateFIR(&s);
            sampleOut->setReal(-s.real());
            sampleOut->setImag(-s.imag());

            // insert sample into ring double buffer
            m_samples[m_ptr][0] = sampleIn->real();
            m_samples[m_ptr][1] = sampleIn->imag();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][0] = sampleIn->real();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][1] = sampleIn->imag();

            // advance pointer
            if (m_ptr < (HBFIRFilterTraits<HBFilterOrder>::hbOrder/2) - 1) {
                m_ptr++;
            } else {
                m_ptr = 0;
            }

            m_state = 2; // next state
            return true; // tell caller we consumed the sample

        case 2:
            // return the middle peak
            sampleOut->setReal(-m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][1]);  // - imag
            sampleOut->setImag(m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][0]); // real
            m_state = 3;  // next state
            return false; // tell caller we didn't consume the sample

        default:
            // calculate with non null samples
            doInterpolateFIR(&s);
            sampleOut->setReal(s.real());
            sampleOut->setImag(s.imag());

            // insert sample into ring double buffer
            m_samples[m_ptr][0] = sampleIn->real();
            m_samples[m_ptr][1] = sampleIn->imag();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][0] = sampleIn->real();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][1] = sampleIn->imag();

            // advance pointer
            if (m_ptr < (HBFIRFilterTraits<HBFilterOrder>::hbOrder/2) - 1) {
                m_ptr++;
            } else {
                m_ptr = 0;
            }

            m_state = 0; // next state
            return true; // tell caller we consumed the sample
        }
    }

    // downsample by 2, return upper half of original spectrum
    bool workDecimateUpperHalf(Sample* sample)
    {
        switch(m_state)
        {
            case 0:
                // insert sample into ring-buffer
                storeSample((FixReal) sample->imag(), (FixReal) -sample->real());
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 1;
                // tell caller we don't have a new sample
                return false;

            case 1:
                // insert sample into ring-buffer
                storeSample((FixReal) -sample->real(), (FixReal) -sample->imag());
                // save result
                doFIR(sample);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 2;
                // tell caller we have a new sample
                return true;

            case 2:
                // insert sample into ring-buffer
                storeSample((FixReal) -sample->imag(), (FixReal) sample->real());
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 3;
                // tell caller we don't have a new sample
                return false;

            default:
                // insert sample into ring-buffer
                storeSample((FixReal) sample->real(), (FixReal) sample->imag());
                // save result
                doFIR(sample);
                // advance write-pointer
                advancePointer();
                // next state
                m_state = 0;
                // tell caller we have a new sample
                return true;
        }
    }

    // upsample by 2, move original spectrum to upper half - double buffer variant
    bool workInterpolateUpperHalfZeroStuffing(Sample* sampleIn, Sample *sampleOut)
    {
        Sample s;

        switch(m_state)
        {
        case 0:
            // insert sample into ring-buffer
            storeSample((FixReal) 0, (FixReal) 0);

            // save result
            doFIR(&s);
            sampleOut->setReal(-s.imag());
            sampleOut->setImag(s.real());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 1;

            // tell caller we didn't consume the sample
            return false;

        case 1:
            // insert sample into ring-buffer
            storeSample((FixReal) sampleIn->real(), (FixReal) sampleIn->imag());

            // save result
            doFIR(&s);
            sampleOut->setReal(-s.real());
            sampleOut->setImag(-s.imag());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 2;

            // tell caller we consumed the sample
            return true;

        case 2:
            // insert sample into ring-buffer
            storeSample((FixReal) 0, (FixReal) 0);

            // save result
            doFIR(&s);
            sampleOut->setReal(s.imag());
            sampleOut->setImag(-s.real());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 3;

            // tell caller we didn't consume the sample
            return false;

        default:
            // insert sample into ring-buffer
            storeSample((FixReal) sampleIn->real(), (FixReal) sampleIn->imag());

            // save result
            doFIR(&s);
            sampleOut->setReal(s.real());
            sampleOut->setImag(s.imag());

            // advance write-pointer
            advancePointer();

            // next state
            m_state = 0;

            // tell caller we consumed the sample
            return true;
        }
    }

    /** Optimized upsampler by 2 not calculating FIR with inserted null samples */
    bool workInterpolateUpperHalf(Sample* sampleIn, Sample *sampleOut)
    {
        Sample s;

        switch(m_state)
        {
        case 0:
            // return the middle peak
            sampleOut->setReal(-m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][1]); // - imag
            sampleOut->setImag(m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][0]); // + real
            m_state = 1;  // next state
            return false; // tell caller we didn't consume the sample

        case 1:
            // calculate with non null samples
            doInterpolateFIR(&s);
            sampleOut->setReal(-s.real());
            sampleOut->setImag(-s.imag());

            // insert sample into ring double buffer
            m_samples[m_ptr][0] = sampleIn->real();
            m_samples[m_ptr][1] = sampleIn->imag();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][0] = sampleIn->real();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][1] = sampleIn->imag();

            // advance pointer
            if (m_ptr < (HBFIRFilterTraits<HBFilterOrder>::hbOrder/2) - 1) {
                m_ptr++;
            } else {
                m_ptr = 0;
            }

            m_state = 2; // next state
            return true; // tell caller we consumed the sample

        case 2:
            // return the middle peak
            sampleOut->setReal(m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][1]);  // + imag
            sampleOut->setImag(-m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][0]);   // - real
            m_state = 3;  // next state
            return false; // tell caller we didn't consume the sample

        default:
            // calculate with non null samples
            doInterpolateFIR(&s);
            sampleOut->setReal(s.real());
            sampleOut->setImag(s.imag());

            // insert sample into ring double buffer
            m_samples[m_ptr][0] = sampleIn->real();
            m_samples[m_ptr][1] = sampleIn->imag();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][0] = sampleIn->real();
            m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][1] = sampleIn->imag();

            // advance pointer
            if (m_ptr < (HBFIRFilterTraits<HBFilterOrder>::hbOrder/2) - 1) {
                m_ptr++;
            } else {
                m_ptr = 0;
            }

            m_state = 0; // next state
            return true; // tell caller we consumed the sample
        }
    }

    void myDecimate(const Sample* sample1, Sample* sample2)
    {
        storeSample((FixReal) sample1->real(), (FixReal) sample1->imag());
        advancePointer();

        storeSample((FixReal) sample2->real(), (FixReal) sample2->imag());
        doFIR(sample2);
        advancePointer();
    }

    void myDecimate(int32_t x1, int32_t y1, int32_t *x2, int32_t *y2)
    {
        storeSample32(x1, y1);
        advancePointer();

        storeSample32(*x2, *y2);
        doFIR(x2, y2);
        advancePointer();
    }

    void myDecimateCen(int32_t x1, int32_t y1, int32_t *x2, int32_t *y2, int32_t x3, int32_t y3, int32_t *x4, int32_t *y4)
    {
        storeSample32(x1, y1);
        advancePointer();

        storeSample32(*x2, *y2);
        doFIR(x2, y2);
        advancePointer();

        storeSample32(x3, y3);
        advancePointer();

        storeSample32(*x4, *y4);
        doFIR(x4, y4);
        advancePointer();
    }

    void myDecimateCen(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t x3, int32_t y3, int32_t x4, int32_t y4, int32_t *out)
    {
        storeSample32(x1, y1);
        advancePointer();

        storeSample32(x2, y2);
        doFIR(&out[0], &out[1]);
        advancePointer();

        storeSample32(x3, y3);
        advancePointer();

        storeSample32(x4, y4);
        doFIR(&out[2], &out[3]);
        advancePointer();
    }

    void myDecimateCen(int32_t *in, int32_t *out)
    {
        storeSample32(in[0], in[1]);
        advancePointer();

        storeSample32(in[2], in[3]);
        doFIR(&out[0], &out[1]);
        advancePointer();

        storeSample32(in[4], in[5]);
        advancePointer();

        storeSample32(in[6], in[7]);
        doFIR(&out[2], &out[3]);
        advancePointer();
    }

    void myDecimateInf(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t x3, int32_t y3, int32_t x4, int32_t y4, int32_t *out)
    {
        storeSample32(-y1, x1);
        advancePointer();

        storeSample32(-x2, -y2);
        doFIR(&out[0], &out[1]);
        advancePointer();

        storeSample32(y3, -x3);
        advancePointer();

        storeSample32(x4, y4);
        doFIR(&out[2], &out[3]);
        advancePointer();
    }

    void myDecimateInf(int32_t *in, int32_t *out)
    {
        storeSample32(-in[1], in[0]);
        advancePointer();

        storeSample32(-in[2], -in[3]);
        doFIR(&out[0], &out[1]);
        advancePointer();

        storeSample32(in[5], -in[4]);
        advancePointer();

        storeSample32(in[6], in[7]);
        doFIR(&out[2], &out[3]);
        advancePointer();
    }

    void myDecimateSup(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t x3, int32_t y3, int32_t x4, int32_t y4, int32_t *out)
    {
        storeSample32(y1, -x1);
        advancePointer();

        storeSample32(-x2, -y2);
        doFIR(&out[0], &out[1]);
        advancePointer();

        storeSample32(-y3, x3);
        advancePointer();

        storeSample32(x4, y4);
        doFIR(&out[2], &out[3]);
        advancePointer();
    }

    void myDecimateSup(int32_t *in, int32_t *out)
    {
        storeSample32(in[1], -in[0]);
        advancePointer();

        storeSample32(-in[2], -in[3]);
        doFIR(&out[0], &out[1]);
        advancePointer();

        storeSample32(-in[5], in[4]);
        advancePointer();

        storeSample32(in[6], in[7]);
        doFIR(&out[2], &out[3]);
        advancePointer();
    }

    /** Simple zero stuffing and filter */
    void myInterpolateZeroStuffing(Sample* sample1, Sample* sample2)
    {
        storeSample((FixReal) sample1->real(), (FixReal) sample1->imag());
        doFIR(sample1);
        advancePointer();

        storeSample((FixReal) 0, (FixReal) 0);
        doFIR(sample2);
        advancePointer();
    }

    /** Simple zero stuffing and filter */
    void myInterpolateZeroStuffing(int32_t *x1, int32_t *y1, int32_t *x2, int32_t *y2)
    {
        storeSample32(*x1, *y1);
        doFIR(x1, y1);
        advancePointer();

        storeSample32(0, 0);
        doFIR(x2, y2);
        advancePointer();
    }

    /** Optimized upsampler by 2 not calculating FIR with inserted null samples */
    void myInterpolate(qint32 *x1, qint32 *y1, qint32 *x2, qint32 *y2)
    {
        // insert sample into ring double buffer
        m_samples[m_ptr][0] = *x1;
        m_samples[m_ptr][1] = *y1;
        m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][0] = *x1;
        m_samples[m_ptr + HBFIRFilterTraits<HBFilterOrder>::hbOrder/2][1] = *y1;

        // advance pointer
        if (m_ptr < (HBFIRFilterTraits<HBFilterOrder>::hbOrder/2) - 1) {
            m_ptr++;
        } else {
            m_ptr = 0;
        }

        // first output sample calculated with the middle peak
        *x1 = m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][0];
        *y1 = m_samples[m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder/4) - 1][1];

        // second sample calculated with the filter
        doInterpolateFIR(x2, y2);
    }

    void myInterpolateInf(qint32 *x1, qint32 *y1, qint32 *x2, qint32 *y2, qint32 *x3, qint32 *y3, qint32 *x4, qint32 *y4)
    {
        myInterpolate(x1, y1, x2, y2);
        myInterpolate(x3, y3, x4, y4);
        // rotation
        qint32 x;
        x = *x1;
        *x1 = *y1;
        *y1 = -x;
        *x2 = -*x2;
        *y2 = -*y2;
        x = *x3;
        *x3 = -*y3;
        *y3 = x;
    }

    void myInterpolateSup(qint32 *x1, qint32 *y1, qint32 *x2, qint32 *y2, qint32 *x3, qint32 *y3, qint32 *x4, qint32 *y4)
    {
        myInterpolate(x1, y1, x2, y2);
        myInterpolate(x3, y3, x4, y4);
        // rotation
        qint32 x;
        x = *x1;
        *x1 = -*y1;
        *y1 = x;
        *x2 = -*x2;
        *y2 = -*y2;
        x = *x3;
        *x3 = *y3;
        *y3 = -x;
    }

protected:
    EOStorageType m_even[2][HBFIRFilterTraits<HBFilterOrder>::hbOrder];
    EOStorageType m_odd[2][HBFIRFilterTraits<HBFilterOrder>::hbOrder];
    EOStorageType m_samples[HBFIRFilterTraits<HBFilterOrder>::hbOrder][2];

    int m_ptr;
    int m_size;
    int m_state;

    void storeSampleEven(qint32 x, qint32 y)
    {
        const int h = m_ptr >> 1;
        const EOStorageType i = IQorder ? x : y;
        const EOStorageType q = IQorder ? y : x;
        m_even[0][h] = i;
        m_even[1][h] = q;
        m_even[0][h + m_size] = i;
        m_even[1][h + m_size] = q;
    }

    void storeSampleOdd(qint32 x, qint32 y)
    {
        const int h = m_ptr >> 1;
        const EOStorageType i = IQorder ? x : y;
        const EOStorageType q = IQorder ? y : x;
        m_odd[0][h] = i;
        m_odd[1][h] = q;
        m_odd[0][h + m_size] = i;
        m_odd[1][h + m_size] = q;
    }

    void storeSample(const FixReal& sampleI, const FixReal& sampleQ)
    {
        if ((m_ptr & 1) == 0) {
            storeSampleEven(sampleI, sampleQ);
        } else {
            storeSampleOdd(sampleI, sampleQ);
        }
    }

    void storeSample32(int32_t x, int32_t y)
    {
        if ((m_ptr & 1) == 0) {
            storeSampleEven(x, y);
        } else {
            storeSampleOdd(x, y);
        }
    }

    void advancePointer()
    {
        m_ptr = m_ptr + 1 < 2*m_size ? m_ptr + 1: 0;
    }

    template<int Mode, int State>
    static inline void rotateSample(qint32 r, qint32 i, qint32& outR, qint32& outI)
    {
        if constexpr (Mode == 0)
        {
            (void) State;
            outR = r;
            outI = i;
        }
        else if constexpr (Mode == 1)
        {
            if constexpr (State == 0) {
                outR = -i; outI = r;
            } else if constexpr (State == 1) {
                outR = -r; outI = -i;
            } else if constexpr (State == 2) {
                outR = i; outI = -r;
            } else {
                outR = r; outI = i;
            }
        }
        else
        {
            if constexpr (State == 0) {
                outR = i; outI = -r;
            } else if constexpr (State == 1) {
                outR = -r; outI = -i;
            } else if constexpr (State == 2) {
                outR = -i; outI = r;
            } else {
                outR = r; outI = i;
            }
        }
    }

    struct BlockDecimWorkspace
    {
        static constexpr int W = 515;
        // Not value-initialized: every entry read by the NEON kernel is
        // written from the ring buffer or the current input block first.
        alignas(16) qint32 FI[W];
        alignas(16) qint32 FQ[W];
        alignas(16) qint32 RI[W];
        alignas(16) qint32 RQ[W];
        alignas(16) qint32 E[2 * W];
    };

    static inline AccuType firTap(EOStorageType x1, EOStorageType x2, qint32 coeff)
    {
        if constexpr (sizeof(AccuType) > sizeof(EOStorageType)) { // the sum of the samples may need one more bit
            return static_cast<AccuType>(x1) * coeff + static_cast<AccuType>(x2) * coeff;
        } else {
            return (static_cast<AccuType>(x1) + static_cast<AccuType>(x2)) * coeff;
        }
    }

    /**
     * FIR over consecutive outputs. odd and even point to the interleaved (I,Q) samples of the first
     * output, with at least hbOrder/2 - 1 older samples before them. I and Q have the same coefficients,
     * so they are just neighbouring values. The inner loops run over the outputs and not over the
     * coefficients: compilers can then use SIMD instructions on any architecture.
     */
    static inline void firBlock(
        const EOStorageType* __restrict odd,
        const EOStorageType* __restrict even,
        AccuType* __restrict acc,
        qint32* __restrict out,
        int nbValues)
    {
        using Traits = HBFIRFilterTraits<HBFilterOrder>;
        constexpr int coeffCount = Traits::hbOrder / 4;
        constexpr int shift = Traits::hbShift - 1;
        static_assert(coeffCount % 4 == 0, "the coefficients are processed four at a time");
        const EOStorageType* const center = even - 2 * (coeffCount - 1);

        for (int i = 0; i < nbValues; ++i) {
            acc[i] = static_cast<AccuType>(center[i]) * (static_cast<AccuType>(1) << shift);
        }

        for (int k = 0; k < coeffCount; k += 4)
        {
            const EOStorageType* const newer = odd - 2 * k;
            const EOStorageType* const older = odd - 2 * (2 * coeffCount - 1 - k);
            const qint32 c0 = Traits::hbCoeffs[k];
            const qint32 c1 = Traits::hbCoeffs[k + 1];
            const qint32 c2 = Traits::hbCoeffs[k + 2];
            const qint32 c3 = Traits::hbCoeffs[k + 3];

            for (int i = 0; i < nbValues; ++i)
            {
                acc[i] += firTap(newer[i], older[i], c0)
                    + firTap(newer[i - 2], older[i + 2], c1)
                    + firTap(newer[i - 4], older[i + 4], c2)
                    + firTap(newer[i - 6], older[i + 6], c3);
            }
        }

        for (int i = 0; i < nbValues; ++i) {
            out[i] = static_cast<qint32>(acc[i] >> shift);
        }
    }

    template<int Mode>
    std::size_t decimateBlockImpl(const qint32* __restrict in, std::size_t n, qint32* __restrict out)
    {
        if (n == 0) {
            return 0;
        }

        using Traits = HBFIRFilterTraits<HBFilterOrder>;
        constexpr int ringSize = Traits::hbOrder / 2;
        constexpr int ringStride = ringSize * 2;

        EOStorageType* const evenI = m_even[0];
        EOStorageType* const evenQ = m_even[1];
        EOStorageType* const oddI = m_odd[0];
        EOStorageType* const oddQ = m_odd[1];

        std::size_t outSamples = 0;
        std::size_t idx = 0;
        int ptr = m_ptr;
        int state = m_state;

        auto storeEvenAt = [&](int slot, qint32 x, qint32 y)
        {
            const EOStorageType v0 = static_cast<EOStorageType>(IQorder ? x : y);
            const EOStorageType v1 = static_cast<EOStorageType>(IQorder ? y : x);
            evenI[slot] = v0;
            evenI[slot + ringSize] = v0;
            evenQ[slot] = v1;
            evenQ[slot + ringSize] = v1;
        };

        auto storeOddAt = [&](int slot, qint32 x, qint32 y)
        {
            const EOStorageType v0 = static_cast<EOStorageType>(IQorder ? x : y);
            const EOStorageType v1 = static_cast<EOStorageType>(IQorder ? y : x);
            oddI[slot] = v0;
            oddI[slot + ringSize] = v0;
            oddQ[slot] = v1;
            oddQ[slot + ringSize] = v1;
        };

        // Tail/prologue helper. Keeps the runtime state machine exactly in step
        // with ptr; only used for the <=3 samples outside the aligned hot loop.
        auto processOne = [&](const qint32* s)
        {
            qint32 r;
            qint32 i;
            switch (state)
            {
            case 0: rotateSample<Mode, 0>(s[0], s[1], r, i); break;
            case 1: rotateSample<Mode, 1>(s[0], s[1], r, i); break;
            case 2: rotateSample<Mode, 2>(s[0], s[1], r, i); break;
            default: rotateSample<Mode, 3>(s[0], s[1], r, i); break;
            }
            const bool oddPtr = (ptr & 1) != 0;
            const int h = ptr >> 1;
            if (oddPtr) {
                storeOddAt(h, r, i);
            } else {
                storeEvenAt(h, r, i);
            }
            const bool emitSample = (Mode == 0) ? (state == 1) : ((state == 1) || (state == 3));
            if (emitSample)
            {
                qint32 x;
                qint32 y;
                if (oddPtr) {
                    doFIRValuesH<false>(h, x, y);
                } else {
                    doFIRValuesH<true>(h, x, y);
                }
                out[2 * outSamples] = x;
                out[2 * outSamples + 1] = y;
                ++outSamples;
            }
            ++ptr;
            if (ptr >= ringStride) {
                ptr = 0;
            }
            if constexpr (Mode == 0) {
                state = (state + 1) & 1;
            } else {
                state = (state + 1) & 3;
            }
        };

        // Align to state 0. In normal DownChannelizer use ptr parity always
        // matches state parity, so this consumes at most 3 samples.
        while ((idx < n) && (state != 0))
        {
            processOne(in + 2 * idx);
            ++idx;
        }

        // Fast path: state 0 with even ptr. Decimation maintains this invariant
        // after alignment; the parity check also covers a filter reused from
        // interpolation and falls back to the exact scalar state machine.
        if ((state == 0) && ((ptr & 1) == 0))
        {
            int h = ptr >> 1;
            bool linearDone = false;

#if defined(USE_NEON) && defined(__aarch64__)
            if constexpr (std::is_same<EOStorageType, qint32>::value
                    && std::is_same<AccuType, qint64>::value)
            {
                if (idx + 3 < n)
                {
                    using Traits = HBFIRFilterTraits<HBFilterOrder>;
                    constexpr int coeffCount = Traits::hbOrder / 4;
                    constexpr int shift = Traits::hbShift - 1;
                    constexpr int hist = 2 * coeffCount - 1; // history samples before each output
                    static_assert(coeffCount % 4 == 0, "NEON kernel needs hbOrder/4 to be a multiple of 4");

                    static constexpr int blockW = BlockDecimWorkspace::W;
                    static_assert((blockW - hist) % 2 == 0, "two outputs at a time must fill the workspace exactly");
                    static_assert(blockW >= 2 * hist, "the history must not overlap when it is moved");
                    BlockDecimWorkspace ws;

                    const int hStart = h;
                    // History: hist samples before the next output, oldest to newest.
                    for (int j = 0; j < hist; ++j)
                    {
                        int slot = hStart + 1 + j;
                        if (slot >= ringSize) {
                            slot -= ringSize;
                        }
                        const qint32 oi = static_cast<qint32>(m_odd[0][slot]);
                        const qint32 oq = static_cast<qint32>(m_odd[1][slot]);
                        ws.FI[j] = oi;
                        ws.FQ[j] = oq;
                        const int rp = blockW - 1 - j;
                        ws.RI[rp] = oi;
                        ws.RQ[rp] = oq;
                        ws.E[2 * j] = static_cast<qint32>(m_even[0][slot]);
                        ws.E[2 * j + 1] = static_cast<qint32>(m_even[1][slot]);
                    }

                    const qint32* const coeffs = Traits::hbCoeffs;
                    auto fire = [&](int pp, int32x2_t& result)
                    {
                        const int j = blockW - 1 - pp;
                        const int ib = pp - hist;
                        int64x2_t aI = vdupq_n_s64(0);
                        int64x2_t aQ = vdupq_n_s64(0);
                        for (int k = 0; k < coeffCount; k += 4)
                        {
                            int32x4_t avI = vld1q_s32(ws.RI + j + k);
                            int32x4_t bvI = vld1q_s32(ws.FI + ib + k);
                            int32x4_t avQ = vld1q_s32(ws.RQ + j + k);
                            int32x4_t bvQ = vld1q_s32(ws.FQ + ib + k);
                            int32x4_t c = vld1q_s32(coeffs + k);
                            // Accumulate both operands separately so the additions
                            // stay in 64-bit lanes and cannot overflow qint32.
                            aI = vmlal_s32(aI, vget_low_s32(avI), vget_low_s32(c));
                            aI = vmlal_high_s32(aI, avI, c);
                            aI = vmlal_s32(aI, vget_low_s32(bvI), vget_low_s32(c));
                            aI = vmlal_high_s32(aI, bvI, c);
                            aQ = vmlal_s32(aQ, vget_low_s32(avQ), vget_low_s32(c));
                            aQ = vmlal_high_s32(aQ, avQ, c);
                            aQ = vmlal_s32(aQ, vget_low_s32(bvQ), vget_low_s32(c));
                            aQ = vmlal_high_s32(aQ, bvQ, c);
                        }
                        const int64x2_t sumIQ = vpaddq_s64(aI, aQ);
                        const int32x2_t cv = vld1_s32(ws.E + 2 * (pp - (coeffCount - 1)));
                        const int64x2_t c64 = vshll_n_s32(cv, shift);
                        result = vshrn_n_s64(vaddq_s64(sumIQ, c64), shift);
                    };

                    auto storePair32 = [](qint32* p, qint32 a, qint32 b)
                    {
                        p[0] = a;
                        p[1] = b;
                    };

                    int linP = hist;
                    int hNext = hStart;

                    while (idx + 3 < n)
                    {
                        if (linP + 1 >= blockW)
                        {
                            std::copy_n(ws.FI + (blockW - hist), hist, ws.FI);
                            std::copy_n(ws.FQ + (blockW - hist), hist, ws.FQ);
                            std::copy_n(ws.RI, hist, ws.RI + (blockW - hist));
                            std::copy_n(ws.RQ, hist, ws.RQ + (blockW - hist));
                            std::copy_n(ws.E + 2 * (blockW - hist), 2 * hist, ws.E);
                            linP = hist;
                        }

                        do
                        {
                            qint32 e0r, e0i, o0r, o0i, e1r, e1i, o1r, o1i;
                            rotateSample<Mode, 0>(in[2 * idx],     in[2 * idx + 1], e0r, e0i);
                            rotateSample<Mode, 1>(in[2 * idx + 2], in[2 * idx + 3], o0r, o0i);
                            rotateSample<Mode, 2>(in[2 * idx + 4], in[2 * idx + 5], e1r, e1i);
                            rotateSample<Mode, 3>(in[2 * idx + 6], in[2 * idx + 7], o1r, o1i);

                            // Workspace slot 0/1 match ring component 0/1, which
                            // storeSample swaps when IQorder is false.
                            const qint32 e0c0 = IQorder ? e0r : e0i;
                            const qint32 e0c1 = IQorder ? e0i : e0r;
                            const qint32 e1c0 = IQorder ? e1r : e1i;
                            const qint32 e1c1 = IQorder ? e1i : e1r;
                            const qint32 o0c0 = IQorder ? o0r : o0i;
                            const qint32 o0c1 = IQorder ? o0i : o0r;
                            const qint32 o1c0 = IQorder ? o1r : o1i;
                            const qint32 o1c1 = IQorder ? o1i : o1r;

                            ws.E[2 * linP] = e0c0;
                            ws.E[2 * linP + 1] = e0c1;
                            ws.E[2 * linP + 2] = e1c0;
                            ws.E[2 * linP + 3] = e1c1;

                            const int jR = blockW - 1 - linP;
                            storePair32(ws.FI + linP, o0c0, o1c0);
                            storePair32(ws.FQ + linP, o0c1, o1c1);
                            storePair32(ws.RI + jR - 1, o1c0, o0c0);
                            storePair32(ws.RQ + jR - 1, o1c1, o0c1);

                            int32x2_t r0, r1;
                            fire(linP, r0);
                            fire(linP + 1, r1);
                            vst1_s32(&out[2 * outSamples], r0);
                            vst1_s32(&out[2 * outSamples + 2], r1);

                            outSamples += 2;
                            linP += 2;
                            idx += 4;
                            hNext += 2;
                            if (hNext >= ringSize) {
                                hNext -= ringSize;
                            }
                        } while (idx + 3 < n && linP + 1 < blockW);
                    }

                    // Restore the last hist samples into the ring so per-sample
                    // work() or the tail state machine continues seamlessly.
                    for (int k = 0; k < hist; ++k)
                    {
                        int slot = hNext + 1 + k;
                        if (slot >= ringSize) {
                            slot -= ringSize;
                        }
                        const int fi = linP - hist + k;
                        const EOStorageType oi = static_cast<EOStorageType>(ws.FI[fi]);
                        const EOStorageType oq = static_cast<EOStorageType>(ws.FQ[fi]);
                        const EOStorageType ei = static_cast<EOStorageType>(ws.E[2 * fi]);
                        const EOStorageType eq = static_cast<EOStorageType>(ws.E[2 * fi + 1]);
                        m_odd[0][slot] = oi;
                        m_odd[0][slot + ringSize] = oi;
                        m_odd[1][slot] = oq;
                        m_odd[1][slot + ringSize] = oq;
                        m_even[0][slot] = ei;
                        m_even[0][slot + ringSize] = ei;
                        m_even[1][slot] = eq;
                        m_even[1][slot + ringSize] = eq;
                    }

                    h = hNext;
                    linearDone = true;
                }
            }
#endif

            if (!linearDone)
            {
                // Same samples as in the ring buffers but in a linear order: history first, then the new samples
                constexpr int hist = ringSize - 1; // history samples before each output
                constexpr int blockSize = 128;     // even: lower and upper modes need two outputs per state cycle
                constexpr std::size_t cycle = Mode == 0 ? 2 : 4; // input samples per state cycle
                EOStorageType odd[2 * (hist + blockSize)];
                EOStorageType even[2 * (hist + blockSize)];
                AccuType acc[2 * blockSize];

                if (idx + cycle <= n)
                {
                    for (int j = 0; j < hist; ++j)
                    {
                        const int slot = h + 1 + j; // the ring buffers are doubled: no wrap needed
                        odd[2 * j] = oddI[slot];
                        odd[2 * j + 1] = oddQ[slot];
                        even[2 * j] = evenI[slot];
                        even[2 * j + 1] = evenQ[slot];
                    }

                    while (idx + cycle <= n)
                    {
                        const std::size_t available = ((n - idx) / cycle) * (cycle / 2);
                        const int count = static_cast<int>(std::min<std::size_t>(available, blockSize));
                        const qint32* const x = in + 2 * idx;
                        EOStorageType* const newOdd = odd + 2 * hist;
                        EOStorageType* const newEven = even + 2 * hist;
                        constexpr int c0 = IQorder ? 0 : 1;
                        constexpr int c1 = IQorder ? 1 : 0;

                        for (int j = 0; j < count; j += static_cast<int>(cycle / 2))
                        {
                            qint32 v[2];
                            rotateSample<Mode, 0>(x[4 * j], x[4 * j + 1], v[0], v[1]);
                            newEven[2 * j] = v[c0];
                            newEven[2 * j + 1] = v[c1];
                            rotateSample<Mode, 1>(x[4 * j + 2], x[4 * j + 3], v[0], v[1]);
                            newOdd[2 * j] = v[c0];
                            newOdd[2 * j + 1] = v[c1];

                            if constexpr (Mode != 0)
                            {
                                rotateSample<Mode, 2>(x[4 * j + 4], x[4 * j + 5], v[0], v[1]);
                                newEven[2 * j + 2] = v[c0];
                                newEven[2 * j + 3] = v[c1];
                                rotateSample<Mode, 3>(x[4 * j + 6], x[4 * j + 7], v[0], v[1]);
                                newOdd[2 * j + 2] = v[c0];
                                newOdd[2 * j + 3] = v[c1];
                            }
                        }

                        qint32* const y = out + 2 * outSamples;
                        firBlock(newOdd, newEven, acc, y, 2 * count);

                        // The last samples are the history of the next block
                        std::copy(odd + 2 * count, odd + 2 * (count + hist), odd);
                        std::copy(even + 2 * count, even + 2 * (count + hist), even);
                        outSamples += count;
                        idx += 2 * count;
                        h = (h + count) % ringSize;
                    }

                    // Back to the ring buffers for the remaining samples and the next call
                    for (int j = 0; j < hist; ++j)
                    {
                        const int slot = (h + 1 + j) % ringSize;
                        oddI[slot] = oddI[slot + ringSize] = odd[2 * j];
                        oddQ[slot] = oddQ[slot + ringSize] = odd[2 * j + 1];
                        evenI[slot] = evenI[slot + ringSize] = even[2 * j];
                        evenQ[slot] = evenQ[slot + ringSize] = even[2 * j + 1];
                    }
                }
            }

            ptr = h << 1;
            state = 0;
        }

        while (idx < n)
        {
            processOne(in + 2 * idx);
            ++idx;
        }

        m_ptr = ptr;
        m_state = state;

        return outSamples;
    }

    template<bool EvenPtr>
    inline void doFIRValuesH(int h, qint32& outI, qint32& outQ)
    {
        using Traits = HBFIRFilterTraits<HBFilterOrder>;
        constexpr int coeffCount = Traits::hbOrder / 4;
        const int a = h + (Traits::hbOrder / 2); // tip pointer
        const int b = h + 1;      // tail pointer
        const int centerIdx = EvenPtr ? (h + coeffCount) : (h + coeffCount + 1);

        const EOStorageType* const iBuf = EvenPtr ? m_even[0] : m_odd[0];
        const EOStorageType* const qBuf = EvenPtr ? m_even[1] : m_odd[1];
        const EOStorageType* const cIBuf = EvenPtr ? m_odd[0] : m_even[0];
        const EOStorageType* const cQBuf = EvenPtr ? m_odd[1] : m_even[1];

#if defined(USE_NEON) && defined(__aarch64__)
        if constexpr (std::is_same<EOStorageType, qint32>::value
                && std::is_same<AccuType, qint64>::value)
        {
            static_assert(coeffCount % 4 == 0, "NEON kernel needs hbOrder/4 to be a multiple of 4");
            const qint32* const i32 = reinterpret_cast<const qint32*>(iBuf);
            const qint32* const q32 = reinterpret_cast<const qint32*>(qBuf);
            const qint32* const coeffs = Traits::hbCoeffs;
            int64x2_t accI = vdupq_n_s64(0);
            int64x2_t accQ = vdupq_n_s64(0);
            int64x2_t accI1 = vdupq_n_s64(0);
            int64x2_t accQ1 = vdupq_n_s64(0);

            for (int k = 0; k < coeffCount; k += 4)
            {
                // a descends with the coefficient index; load ascending and reverse lanes.
                int32x4_t aI = vld1q_s32(i32 + a - k - 3);
                aI = vrev64q_s32(aI);
                aI = vextq_s32(aI, aI, 2);
                int32x4_t bI = vld1q_s32(i32 + b + k);

                int32x4_t aQ = vld1q_s32(q32 + a - k - 3);
                aQ = vrev64q_s32(aQ);
                aQ = vextq_s32(aQ, aQ, 2);
                int32x4_t bQ = vld1q_s32(q32 + b + k);

                int32x4_t c = vld1q_s32(coeffs + k);
                // Widen each operand before the multiplication: the sum of two
                // near-full-scale 24-bit samples would overflow qint32.
                accI = vmlal_s32(accI, vget_low_s32(aI), vget_low_s32(c));
                accI1 = vmlal_high_s32(accI1, aI, c);
                accI = vmlal_s32(accI, vget_low_s32(bI), vget_low_s32(c));
                accI1 = vmlal_high_s32(accI1, bI, c);
                accQ = vmlal_s32(accQ, vget_low_s32(aQ), vget_low_s32(c));
                accQ1 = vmlal_high_s32(accQ1, aQ, c);
                accQ = vmlal_s32(accQ, vget_low_s32(bQ), vget_low_s32(c));
                accQ1 = vmlal_high_s32(accQ1, bQ, c);
            }

            const qint32* const cI32 = reinterpret_cast<const qint32*>(cIBuf);
            const qint32* const cQ32 = reinterpret_cast<const qint32*>(cQBuf);
            qint64 iAcc = vaddvq_s64(accI) + vaddvq_s64(accI1)
                + (static_cast<qint64>(cI32[centerIdx]) << (Traits::hbShift - 1));
            qint64 qAcc = vaddvq_s64(accQ) + vaddvq_s64(accQ1)
                + (static_cast<qint64>(cQ32[centerIdx]) << (Traits::hbShift - 1));

            outI = static_cast<qint32>(iAcc >> (Traits::hbShift - 1));
            outQ = static_cast<qint32>(qAcc >> (Traits::hbShift - 1));
            return;
        }
#endif

        AccuType iAcc = 0;
        AccuType qAcc = 0;
        int ai = a;
        int bi = b;

        for (int i = 0; i < coeffCount; ++i)
        {
            iAcc += (static_cast<AccuType>(iBuf[ai]) + static_cast<AccuType>(iBuf[bi])) * Traits::hbCoeffs[i];
            qAcc += (static_cast<AccuType>(qBuf[ai]) + static_cast<AccuType>(qBuf[bi])) * Traits::hbCoeffs[i];
            --ai;
            ++bi;
        }

        const AccuType centerScale = static_cast<AccuType>(1) << (Traits::hbShift - 1);
        iAcc += static_cast<AccuType>(cIBuf[centerIdx]) * centerScale;
        qAcc += static_cast<AccuType>(cQBuf[centerIdx]) * centerScale;

        outI = static_cast<qint32>(iAcc >> (Traits::hbShift - 1));
        outQ = static_cast<qint32>(qAcc >> (Traits::hbShift - 1));
    }

    template<bool EvenPtr>
    inline void doFIRValues(qint32& outI, qint32& outQ)
    {
        doFIRValuesH<EvenPtr>(m_ptr >> 1, outI, outQ);
    }

    void doFIR(Sample* sample)
    {
        qint32 x;
        qint32 y;
        if ((m_ptr & 1) == 0) {
            doFIRValues<true>(x, y);
        } else {
            doFIRValues<false>(x, y);
        }
        sample->setReal(x);
        sample->setImag(y);
    }

    void doFIR(int32_t *x, int32_t *y)
    {
        qint32 ox;
        qint32 oy;
        if ((m_ptr & 1) == 0) {
            doFIRValues<true>(ox, oy);
        } else {
            doFIRValues<false>(ox, oy);
        }
        *x = ox;
        *y = oy;
    }

    void doInterpolateFIR(Sample* sample)
    {
        AccuType iAcc = 0;
        AccuType qAcc = 0;

        qint16 a = m_ptr;
        qint16 b = m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder / 2) - 1;

        // go through samples in buffer
        for (int i = 0; i < HBFIRFilterTraits<HBFilterOrder>::hbOrder / 4; i++)
        {
            iAcc += (static_cast<AccuType>(m_samples[a][0]) + static_cast<AccuType>(m_samples[b][0])) * HBFIRFilterTraits<HBFilterOrder>::hbCoeffs[i];
            qAcc += (static_cast<AccuType>(m_samples[a][1]) + static_cast<AccuType>(m_samples[b][1])) * HBFIRFilterTraits<HBFilterOrder>::hbCoeffs[i];
            a++;
            b--;
        }

        sample->setReal(iAcc >> (HBFIRFilterTraits<HBFilterOrder>::hbShift -1));
        sample->setImag(qAcc >> (HBFIRFilterTraits<HBFilterOrder>::hbShift -1));
    }

    void doInterpolateFIR(qint32 *x, qint32 *y)
    {
        AccuType iAcc = 0;
        AccuType qAcc = 0;

        qint16 a = m_ptr;
        qint16 b = m_ptr + (HBFIRFilterTraits<HBFilterOrder>::hbOrder / 2) - 1;

        // go through samples in buffer
        for (int i = 0; i < HBFIRFilterTraits<HBFilterOrder>::hbOrder / 4; i++)
        {
            iAcc += (static_cast<AccuType>(m_samples[a][0]) + static_cast<AccuType>(m_samples[b][0])) * HBFIRFilterTraits<HBFilterOrder>::hbCoeffs[i];
            qAcc += (static_cast<AccuType>(m_samples[a][1]) + static_cast<AccuType>(m_samples[b][1])) * HBFIRFilterTraits<HBFilterOrder>::hbCoeffs[i];
            a++;
            b--;
        }

        *x = iAcc >> (HBFIRFilterTraits<HBFilterOrder>::hbShift -1);
        *y = qAcc >> (HBFIRFilterTraits<HBFilterOrder>::hbShift -1);
    }
};

//template<typename EOStorageType, typename AccuType, uint32_t HBFilterOrder>
//IntHalfbandFilterEO<EOStorageType, AccuType, HBFilterOrder>::IntHalfbandFilterEO()
//{
//    m_size = HBFIRFilterTraits<HBFilterOrder>::hbOrder/2;

//    for (int i = 0; i < 2*m_size; i++)
//    {
//        m_even[0][i] = 0;
//        m_even[1][i] = 0;
//        m_odd[0][i] = 0;
//        m_odd[1][i] = 0;
//        m_samples[i][0] = 0;
//        m_samples[i][1] = 0;
//    }

//    m_ptr = 0;
//    m_state = 0;
//}

#endif /* SDRBASE_DSP_INTHALFBANDFILTEREO_H_ */
