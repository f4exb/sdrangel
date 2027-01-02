///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2016, 2018-2020 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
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

#ifndef INCLUDE_GPL_DSP_DECIMATORS_H_
#define INCLUDE_GPL_DSP_DECIMATORS_H_

#include <algorithm>
#include <type_traits>
#if defined(USE_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "dsp/dsptypes.h"
#include "dsp/inthalfbandfiltereo.h"

#define DECIMATORS_HB_FILTER_ORDER 64

template<uint SdrBits, uint InputBits>
struct decimation_shifts
{
    static const uint pre1   = 0;
    static const uint pre2   = 0;
    static const uint post2  = 0;
    static const uint pre4   = 0;
    static const uint post4  = 0;
    static const uint pre8   = 0;
    static const uint post8  = 0;
    static const uint pre16  = 0;
    static const uint post16 = 0;
    static const uint pre32  = 0;
    static const uint post32 = 0;
    static const uint pre64  = 0;
    static const uint post64 = 0;
};

template<>
struct decimation_shifts<16, 24>
{
    static const uint pre1   = 0;
    static const uint pre2   = 0;
    static const uint post2  = 9;
    static const uint pre4   = 0;
    static const uint post4  = 10;
    static const uint pre8   = 0;
    static const uint post8  = 11;
    static const uint pre16  = 0;
    static const uint post16 = 12;
    static const uint pre32  = 0;
    static const uint post32 = 13;
    static const uint pre64  = 0;
    static const uint post64 = 14;
};

template<>
struct decimation_shifts<24, 24>
{
    static const uint pre1   = 0;
    static const uint pre2   = 0;
    static const uint post2  = 1;
    static const uint pre4   = 0;
    static const uint post4  = 2;
    static const uint pre8   = 0;
    static const uint post8  = 3;
    static const uint pre16  = 0;
    static const uint post16 = 4;
    static const uint pre32  = 0;
    static const uint post32 = 5;
    static const uint pre64  = 0;
    static const uint post64 = 6;
};

template<>
struct decimation_shifts<16, 16>
{
    static const uint pre1   = 0;
    static const uint pre2   = 0;
    static const uint post2  = 1;
    static const uint pre4   = 0;
    static const uint post4  = 2;
    static const uint pre8   = 0;
    static const uint post8  = 3;
    static const uint pre16  = 0;
    static const uint post16 = 4;
    static const uint pre32  = 0;
    static const uint post32 = 5;
    static const uint pre64  = 0;
    static const uint post64 = 6;
};

template<>
struct decimation_shifts<24, 16>
{
    static const uint pre1   = 8;
    static const uint pre2   = 7;
    static const uint post2  = 0;
    static const uint pre4   = 6;
    static const uint post4  = 0;
    static const uint pre8   = 5;
    static const uint post8  = 0;
    static const uint pre16  = 4;
    static const uint post16 = 0;
    static const uint pre32  = 3;
    static const uint post32 = 0;
    static const uint pre64  = 2;
    static const uint post64 = 0;
};

template<>
struct decimation_shifts<16, 12>
{
    static const uint pre1   = 4;
    static const uint pre2   = 3;
    static const uint post2  = 0;
    static const uint pre4   = 2;
    static const uint post4  = 0;
    static const uint pre8   = 1;
    static const uint post8  = 0;
    static const uint pre16  = 0;
    static const uint post16 = 0;
    static const uint pre32  = 0;
    static const uint post32 = 1;
    static const uint pre64  = 0;
    static const uint post64 = 2;
};

template<>
struct decimation_shifts<24, 12>
{
    static const uint pre1   = 12;
    static const uint pre2   = 11;
    static const uint post2  = 0;
    static const uint pre4   = 10;
    static const uint post4  = 0;
    static const uint pre8   = 9;
    static const uint post8  = 0;
    static const uint pre16  = 8;
    static const uint post16 = 0;
    static const uint pre32  = 7;
    static const uint post32 = 0;
    static const uint pre64  = 6;
    static const uint post64 = 0;
};

template<>
struct decimation_shifts<16, 8>
{
    static const uint pre1   = 8;
    static const uint pre2   = 7;
    static const uint post2  = 0;
    static const uint pre4   = 6;
    static const uint post4  = 0;
    static const uint pre8   = 5;
    static const uint post8  = 0;
    static const uint pre16  = 4;
    static const uint post16 = 0;
    static const uint pre32  = 3;
    static const uint post32 = 0;
    static const uint pre64  = 2;
    static const uint post64 = 0;
};

template<>
struct decimation_shifts<24, 8>
{
    static const uint pre1   = 16;
    static const uint pre2   = 15;
    static const uint post2  = 0;
    static const uint pre4   = 14;
    static const uint post4  = 0;
    static const uint pre8   = 13;
    static const uint post8  = 0;
    static const uint pre16  = 12;
    static const uint post16 = 0;
    static const uint pre32  = 11;
    static const uint post32 = 0;
    static const uint pre64  = 10;
    static const uint post64 = 0;
};

#ifdef _MSC_VER
#pragma pack(push,1)
template<typename T>
struct TripleByteLE
{
    uint8_t b0;
    uint8_t b1;
    uint8_t b2;

    typedef union {
#pragma pack(push,1)
        struct {
            int32_t i;
        };
#pragma pack(pop)
#pragma pack(push, 1)
        struct {
            uint8_t i0;
            uint8_t i1;
            uint8_t i2;
            uint8_t i3;
        };
#pragma pack(pop)
    } isample;

    operator T() const {
        isample s;
        s.i0 = 0;
        s.i1 = b0;
        s.i2 = b1;
        s.i3 = b2;
        return s.i;
    }
};
#pragma pack(pop)
#else
template<typename T>
struct TripleByteLE
{
    uint8_t b0;
    uint8_t b1;
    uint8_t b2;

    typedef union {
        struct {
            int32_t i;
        } __attribute__((__packed__));
        struct {
            uint8_t i0;
            uint8_t i1;
            uint8_t i2;
            uint8_t i3;
        } __attribute__((__packed__));
    } isample;

    operator T() const {
        isample s;
        s.i0 = 0;
        s.i1 = b0;
        s.i2 = b1;
        s.i3 = b2;
        return s.i;
    }
} __attribute__((__packed__));
#endif

#ifdef _MSC_VER
#pragma pack(push, 1)
template<>
struct TripleByteLE<qint32>
{
    uint8_t b0;
    uint8_t b1;
    uint8_t b2;

    typedef union {
#pragma pack(push, 1)
        struct {
            qint32 i;
        };
#pragma pack(pop)
#pragma pack(push, 1)
        struct {
            uint8_t i0;
            uint8_t i1;
            uint8_t i2;
            uint8_t i3;
        };
#pragma pack(pop)
    } isample;

    operator qint32() const {
        isample s;
        s.i0 = 0;
        s.i1 = b0;
        s.i2 = b1;
        s.i3 = b2;
        return s.i >> 8;
    }
};
#pragma pack(pop)
#else
template<>
struct TripleByteLE<qint32>
{
    uint8_t b0;
    uint8_t b1;
    uint8_t b2;

    typedef union {
        struct {
            qint32 i;
        } __attribute__((__packed__));
        struct {
            uint8_t i0;
            uint8_t i1;
            uint8_t i2;
            uint8_t i3;
        } __attribute__((__packed__));
    } isample;

    operator qint32() const {
        isample s;
        s.i0 = 0;
        s.i1 = b0;
        s.i2 = b1;
        s.i3 = b2;
        return s.i >> 8;
    }
} __attribute__((__packed__));
#endif

#ifdef _MSC_VER
#pragma pack(push, 1)
template<>
struct TripleByteLE<qint64>
{
    uint8_t b0;
    uint8_t b1;
    uint8_t b2;

    typedef union {
#pragma pack(push, 1)
        struct {
            qint64 i;
        };
#pragma pack(pop)
#pragma pack(push, 1)
        struct {
            uint32_t ia;
            uint8_t i0;
            uint8_t i1;
            uint8_t i2;
            uint8_t i3;
        };
#pragma pack(pop)
    } isample;

    operator qint64() const {
        isample s;
        s.ia = 0;
        s.i0 = 0;
        s.i1 = b0;
        s.i2 = b1;
        s.i3 = b2;
        return s.i >> 40;
    }
};
#pragma pack(pop)
#else
template<>
struct TripleByteLE<qint64>
{
    uint8_t b0;
    uint8_t b1;
    uint8_t b2;

    typedef union {
        struct {
            qint64 i;
        } __attribute__((__packed__));
        struct {
            uint32_t ia;
            uint8_t i0;
            uint8_t i1;
            uint8_t i2;
            uint8_t i3;
        } __attribute__((__packed__));
    } isample;

    operator qint64() const {
        isample s;
        s.ia = 0;
        s.i0 = 0;
        s.i1 = b0;
        s.i2 = b1;
        s.i3 = b2;
        return s.i >> 40;
    }
} __attribute__((__packed__));
#endif

/** Decimators with integer input and integer output */
template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
class Decimators
{
public:
    // interleaved I/Q input buffer
	void decimate1(SampleVector::iterator* it, const T* buf, qint32 len);

	void decimate2_u(SampleVector::iterator* it, const T* buf, qint32 len);
    void decimate2_inf(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate2_sup(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate2_cen(SampleVector::iterator* it, const T* buf, qint32 len);

    void decimate4_inf(SampleVector::iterator* it, const T* buf, qint32 len);
    void decimate4_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate4_sup(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate4_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate4_cen(SampleVector::iterator* it, const T* buf, qint32 len);

    void decimate8_inf(SampleVector::iterator* it, const T* buf, qint32 len);
    void decimate8_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate8_sup(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate8_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate8_cen(SampleVector::iterator* it, const T* buf, qint32 len);

    void decimate16_inf(SampleVector::iterator* it, const T* buf, qint32 len);
    void decimate16_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate16_sup(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate16_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate16_cen(SampleVector::iterator* it, const T* buf, qint32 len);

    void decimate32_inf(SampleVector::iterator* it, const T* buf, qint32 len);
    void decimate32_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate32_sup(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate32_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate32_cen(SampleVector::iterator* it, const T* buf, qint32 len);

    void decimate64_inf(SampleVector::iterator* it, const T* buf, qint32 len);
    void decimate64_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate64_sup(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate64_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len);
	void decimate64_cen(SampleVector::iterator* it, const T* buf, qint32 len);

    // separate I and Q input buffers
    void decimate1(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);
    void decimate2_u(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);
    void decimate2_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);
    void decimate4_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);
    void decimate8_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);
    void decimate16_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);
    void decimate32_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);
    void decimate64_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len);

private:
    /** Position of the output band relative to the center of the input. See DeviceSampleStatic::calculateSourceFrequencyShift() */
    enum Position
    {
        Infra,       //!< below, with the FSHIFT_STD scheme
        Supra,       //!< above, with the FSHIFT_STD scheme
        Center,
        InfraTxSync, //!< below, with the FSHIFT_TXSYNC scheme
        SupraTxSync  //!< above, with the FSHIFT_TXSYNC scheme
    };

    template<int Log2Decim, Position Pos>
    static constexpr int stageMode(int stage);
    template<int Log2Decim, Position Pos, int CycleSize, typename LoadFunction>
    void decimateBlocks(SampleVector::iterator* it, int nbSamples, uint post, LoadFunction load);
    template<int Log2Decim, Position Pos>
    void decimateInterleaved(SampleVector::iterator* it, const T* buf, qint32 len, uint pre, uint post);
    template<int Log2Decim>
    void decimateSeparate(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len, uint pre, uint post);

#ifdef SDR_RX_SAMPLE_24BIT
    IntHalfbandFilterEO<qint32, qint64, DECIMATORS_HB_FILTER_ORDER, IQOrder> m_decimator2;  // 1st stages
    IntHalfbandFilterEO<qint32, qint64, DECIMATORS_HB_FILTER_ORDER, true> m_decimator2s; // 1st stages - straight
    IntHalfbandFilterEO<qint32, qint64, DECIMATORS_HB_FILTER_ORDER, true> m_decimator4;  // 2nd stages
    IntHalfbandFilterEO<qint32, qint64, DECIMATORS_HB_FILTER_ORDER, true> m_decimator8;  // 3rd stages
    IntHalfbandFilterEO<qint32, qint64, DECIMATORS_HB_FILTER_ORDER, true> m_decimator16; // 4th stages
    IntHalfbandFilterEO<qint32, qint64, DECIMATORS_HB_FILTER_ORDER, true> m_decimator32; // 5th stages
    IntHalfbandFilterEO<qint32, qint64, DECIMATORS_HB_FILTER_ORDER, true> m_decimator64; // 6th stages
#else
    IntHalfbandFilterEO<qint32, qint32, DECIMATORS_HB_FILTER_ORDER, IQOrder> m_decimator2;  // 1st stages
    IntHalfbandFilterEO<qint32, qint32, DECIMATORS_HB_FILTER_ORDER, true> m_decimator2s; // 1st stages - straight
    IntHalfbandFilterEO<qint32, qint32, DECIMATORS_HB_FILTER_ORDER, true> m_decimator4;  // 2nd stages
    IntHalfbandFilterEO<qint32, qint32, DECIMATORS_HB_FILTER_ORDER, true> m_decimator8;  // 3rd stages
    IntHalfbandFilterEO<qint32, qint32, DECIMATORS_HB_FILTER_ORDER, true> m_decimator16; // 4th stages
    IntHalfbandFilterEO<qint32, qint32, DECIMATORS_HB_FILTER_ORDER, true> m_decimator32; // 5th stages
    IntHalfbandFilterEO<qint32, qint32, DECIMATORS_HB_FILTER_ORDER, true> m_decimator64; // 6th stages
#endif
};

/** Half band taken by a stage of the decimation chain: 0 is center, 1 is lower and 2 is upper (IntHalfbandFilterEO::DecimateMode) */
template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
template<int Log2Decim, typename Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::Position Pos>
constexpr int Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::stageMode(int stage)
{
    constexpr int side = (Pos == Infra) || (Pos == InfraTxSync) ? 1 : 2;
    constexpr int opposite = 3 - side;

    if constexpr (Pos == Center) {
        return 0;
    } else if constexpr ((Pos == Infra) || (Pos == Supra)) {
        // The first stage takes one side, the next ones the other side and the last one the center if there are more than two
        return stage == 0 ? side : (stage > 1) && (stage == Log2Decim - 1) ? 0 : opposite;
    } else if constexpr (Log2Decim == 6) {
        return stage % 2 == 0 ? side : opposite;
    } else {
        return (stage == 0) || (stage % 2 == 1) ? side : opposite;
    }
}

/**
 * Runs the decimation chain on blocks of samples, one stage after the other. Only complete cycles
 * of CycleSize input samples are processed.
 * load(pos, n, out) writes n interleaved input samples starting at sample index pos.
 */
template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
template<int Log2Decim, typename Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::Position Pos, int CycleSize, typename LoadFunction>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimateBlocks(SampleVector::iterator* it, int nbSamples, uint post, LoadFunction load)
{
    constexpr int blockSize = 2048;
    static_assert(blockSize % CycleSize == 0, "a block must have complete cycles only");
    constexpr bool swapFirst = (Pos == Center) || (Log2Decim == 1); // I and Q are put in the right order by the first filter
    qint32 work[2][2 * blockSize];
    nbSamples -= nbSamples % CycleSize;

    for (int pos = 0; pos < nbSamples; pos += blockSize)
    {
        int n = std::min(nbSamples - pos, blockSize);
        load(pos, n, work[0]);
        int last = 0; // index of the work buffer with the last result

        auto decimate = [&](auto& filter, int stage)
        {
            typedef typename std::remove_reference<decltype(filter)>::type Filter;
            const auto mode = static_cast<typename Filter::DecimateMode>(stageMode<Log2Decim, Pos>(stage));
            n = static_cast<int>(filter.decimateBlock(mode, work[last], n, work[1 - last]));
            last = 1 - last;
        };

        if constexpr (swapFirst) {
            decimate(m_decimator2, 0);
        } else {
            decimate(m_decimator2s, 0);
        }

        if constexpr (Log2Decim > 1) { decimate(m_decimator4, 1); }
        if constexpr (Log2Decim > 2) { decimate(m_decimator8, 2); }
        if constexpr (Log2Decim > 3) { decimate(m_decimator16, 3); }
        if constexpr (Log2Decim > 4) { decimate(m_decimator32, 4); }
        if constexpr (Log2Decim > 5) { decimate(m_decimator64, 5); }

        constexpr int real = IQOrder || swapFirst ? 0 : 1;
        const qint32* const out = work[last];

        for (int i = 0; i < n; i++)
        {
            (**it).setReal(out[2*i + real] >> post);
            (**it).setImag(out[2*i + 1 - real] >> post);
            ++(*it);
        }
    }
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
template<int Log2Decim, typename Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::Position Pos>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimateInterleaved(SampleVector::iterator* it, const T* buf, qint32 len, uint pre, uint post)
{
    // The lower and upper modes need four samples per stage, thus two output samples per cycle
    constexpr int cycleSize = (Pos == Center) && (Log2Decim > 2) ? 1 << Log2Decim : 2 << Log2Decim;

    decimateBlocks<Log2Decim, Pos, cycleSize>(it, len / 2, post, [=](int pos, int n, qint32* out)
    {
        for (int i = 0; i < 2 * n; i++) {
            out[i] = buf[2*pos + i] << pre;
        }
    });
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
template<int Log2Decim>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimateSeparate(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len, uint pre, uint post)
{
    decimateBlocks<Log2Decim, Center, 1 << Log2Decim>(it, len, post, [=](int pos, int n, qint32* out)
    {
        for (int i = 0; i < n; i++)
        {
            out[2*i] = bufI[pos + i] << pre;
            out[2*i + 1] = bufQ[pos + i] << pre;
        }
    });
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate1(SampleVector::iterator* it, const T* buf, qint32 len)
{
#if defined(USE_NEON) && defined(__aarch64__)
    if constexpr (std::is_same<StorageType, qint32>::value
            && std::is_same<T, qint16>::value
            && std::is_same<FixReal, qint32>::value
            && (SdrBits == 24) && (InputBits == 12))
    {
        constexpr int pre = static_cast<int>(decimation_shifts<SdrBits, InputBits>::pre1);
        const int sampleCount = len / 2; // matches scalar loop (pos < len - 1)
        int i = 0;

        for (; i + 4 <= sampleCount; i += 4)
        {
            const int16x8_t v = vld1q_s16(buf + 2 * i);
            int32x4_t lo = vshlq_n_s32(vmovl_s16(vget_low_s16(v)), pre);
            int32x4_t hi = vshlq_n_s32(vmovl_s16(vget_high_s16(v)), pre);

            if (!IQOrder)
            {
                lo = vrev64q_s32(lo);
                hi = vrev64q_s32(hi);
            }

            int32_t tmp[8] __attribute__((aligned(16)));
            vst1q_s32(tmp, lo);
            vst1q_s32(tmp + 4, hi);
            Sample* out = &(**it);
            out[0].setReal(tmp[0]); out[0].setImag(tmp[1]);
            out[1].setReal(tmp[2]); out[1].setImag(tmp[3]);
            out[2].setReal(tmp[4]); out[2].setImag(tmp[5]);
            out[3].setReal(tmp[6]); out[3].setImag(tmp[7]);
            *it += 4;
        }

        for (; i < sampleCount; ++i)
        {
            const qint32 xreal = IQOrder ? buf[2 * i] : buf[2 * i + 1];
            const qint32 yimag = IQOrder ? buf[2 * i + 1] : buf[2 * i];
            (**it).setReal(xreal << pre);
            (**it).setImag(yimag << pre);
            ++(*it);
        }
        return;
    }
#endif

	qint32 xreal, yimag;

	for (int pos = 0; pos < len - 1; pos += 2)
	{
		xreal = IQOrder ? buf[pos+0] : buf[pos+1];
		yimag = IQOrder ? buf[pos+1] : buf[pos+0];
		(**it).setReal(xreal << decimation_shifts<SdrBits, InputBits>::pre1); // Valgrind optim (2 - comment not repeated)
		(**it).setImag(yimag << decimation_shifts<SdrBits, InputBits>::pre1);
		++(*it); // Valgrind optim (comment not repeated)
	}
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate2_u(SampleVector::iterator* it, const T* buf, qint32 len)
{
	StorageType xreal, yimag;

	for (int pos = 0; pos < len - 7; pos += 8)
	{
		xreal = IQOrder ?
            (buf[pos+0] - buf[pos+3]) << decimation_shifts<SdrBits, InputBits>::pre2 :
            (buf[pos+1] + buf[pos+2] - 255) << decimation_shifts<SdrBits, InputBits>::pre2;
		yimag = IQOrder ?
            (buf[pos+1] + buf[pos+2] - 255) << decimation_shifts<SdrBits, InputBits>::pre2 :
            (buf[pos+0] - buf[pos+3]) << decimation_shifts<SdrBits, InputBits>::pre2;
		(**it).setReal(xreal >> decimation_shifts<SdrBits, InputBits>::post2);
		(**it).setImag(yimag >> decimation_shifts<SdrBits, InputBits>::post2);
		++(*it);

		xreal = IQOrder ?
            (buf[pos+7] - buf[pos+4]) << decimation_shifts<SdrBits, InputBits>::pre2 :
            (255 - buf[pos+5] - buf[pos+6]) << decimation_shifts<SdrBits, InputBits>::pre2;
		yimag = IQOrder ?
            (255 - buf[pos+5] - buf[pos+6]) << decimation_shifts<SdrBits, InputBits>::pre2 :
            (buf[pos+7] - buf[pos+4]) << decimation_shifts<SdrBits, InputBits>::pre2;
		(**it).setReal(xreal >> decimation_shifts<SdrBits, InputBits>::post2);
		(**it).setImag(yimag >> decimation_shifts<SdrBits, InputBits>::post2);
		++(*it);
	}
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate2_inf(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<1, Infra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre2, decimation_shifts<SdrBits, InputBits>::post2);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate2_sup(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<1, Supra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre2, decimation_shifts<SdrBits, InputBits>::post2);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate2_cen(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<1, Center>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre2, decimation_shifts<SdrBits, InputBits>::post2);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate4_inf(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<2, Infra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre4, decimation_shifts<SdrBits, InputBits>::post4);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate4_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<2, InfraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre4, decimation_shifts<SdrBits, InputBits>::post4);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate4_sup(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<2, Supra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre4, decimation_shifts<SdrBits, InputBits>::post4);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate4_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<2, SupraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre4, decimation_shifts<SdrBits, InputBits>::post4);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate4_cen(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<2, Center>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre4, decimation_shifts<SdrBits, InputBits>::post4);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate8_inf(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<3, Infra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre8, decimation_shifts<SdrBits, InputBits>::post8);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate8_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<3, InfraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre8, decimation_shifts<SdrBits, InputBits>::post8);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate8_sup(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<3, Supra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre8, decimation_shifts<SdrBits, InputBits>::post8);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate8_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<3, SupraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre8, decimation_shifts<SdrBits, InputBits>::post8);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate8_cen(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<3, Center>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre8, decimation_shifts<SdrBits, InputBits>::post8);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate16_inf(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<4, Infra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre16, decimation_shifts<SdrBits, InputBits>::post16);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate16_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<4, InfraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre16, decimation_shifts<SdrBits, InputBits>::post16);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate16_sup(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<4, Supra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre16, decimation_shifts<SdrBits, InputBits>::post16);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate16_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<4, SupraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre16, decimation_shifts<SdrBits, InputBits>::post16);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate16_cen(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<4, Center>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre16, decimation_shifts<SdrBits, InputBits>::post16);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate32_inf(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<5, Infra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre32, decimation_shifts<SdrBits, InputBits>::post32);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate32_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<5, InfraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre32, decimation_shifts<SdrBits, InputBits>::post32);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate32_sup(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<5, Supra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre32, decimation_shifts<SdrBits, InputBits>::post32);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate32_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<5, SupraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre32, decimation_shifts<SdrBits, InputBits>::post32);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate32_cen(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<5, Center>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre32, decimation_shifts<SdrBits, InputBits>::post32);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate64_inf(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<6, Infra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre64, decimation_shifts<SdrBits, InputBits>::post64);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate64_inf_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<6, InfraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre64, decimation_shifts<SdrBits, InputBits>::post64);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate64_sup(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<6, Supra>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre64, decimation_shifts<SdrBits, InputBits>::post64);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate64_cen(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<6, Center>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre64, decimation_shifts<SdrBits, InputBits>::post64);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate64_sup_txsync(SampleVector::iterator* it, const T* buf, qint32 len)
{
    decimateInterleaved<6, SupraTxSync>(it, buf, len, decimation_shifts<SdrBits, InputBits>::pre64, decimation_shifts<SdrBits, InputBits>::post64);
}


// ==============================================================================================================

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate1(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    qint32 xreal, yimag;

    for (int pos = 0; pos < len; pos += 1)
    {
        xreal = IQOrder ? bufI[pos] : bufQ[pos];
        yimag = IQOrder ? bufQ[pos] : bufI[pos];
        (**it).setReal(xreal << decimation_shifts<SdrBits, InputBits>::pre1); // Valgrind optim (2 - comment not repeated)
        (**it).setImag(yimag << decimation_shifts<SdrBits, InputBits>::pre1);
        ++(*it); // Valgrind optim (comment not repeated)
    }
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate2_u(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    StorageType xreal, yimag;

    for (int pos = 0; pos < len - 3; pos += 4)
    {
        // 0: I[0] 1: Q[0] 2: I[1] 3: Q[1]
        xreal = (bufI[pos] - bufQ[pos+1]) << decimation_shifts<SdrBits, InputBits>::pre2;
        yimag = (bufQ[pos] + bufI[pos+1] - 255) << decimation_shifts<SdrBits, InputBits>::pre2;
        (**it).setReal((IQOrder ? xreal : yimag) >> decimation_shifts<SdrBits, InputBits>::post2);
        (**it).setImag((IQOrder ? yimag : xreal) >> decimation_shifts<SdrBits, InputBits>::post2);
        ++(*it);

        // 4: I[2] 5: Q[2] 6: I[3] 7: Q[3]
        xreal = (bufQ[pos+3] - bufI[pos+2]) << decimation_shifts<SdrBits, InputBits>::pre2;
        yimag = (255 - bufQ[pos+2] - bufI[pos+3]) << decimation_shifts<SdrBits, InputBits>::pre2;
        (**it).setReal((IQOrder ? xreal : yimag) >> decimation_shifts<SdrBits, InputBits>::post2);
        (**it).setImag((IQOrder ? yimag : xreal) >> decimation_shifts<SdrBits, InputBits>::post2);
        ++(*it);
    }
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate2_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    decimateSeparate<1>(it, bufI, bufQ, len, decimation_shifts<SdrBits, InputBits>::pre2, decimation_shifts<SdrBits, InputBits>::post2);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate4_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    decimateSeparate<2>(it, bufI, bufQ, len, decimation_shifts<SdrBits, InputBits>::pre4, decimation_shifts<SdrBits, InputBits>::post4);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate8_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    decimateSeparate<3>(it, bufI, bufQ, len, decimation_shifts<SdrBits, InputBits>::pre8, decimation_shifts<SdrBits, InputBits>::post8);
}


template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate16_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    decimateSeparate<4>(it, bufI, bufQ, len, decimation_shifts<SdrBits, InputBits>::pre16, decimation_shifts<SdrBits, InputBits>::post16);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate32_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    decimateSeparate<5>(it, bufI, bufQ, len, decimation_shifts<SdrBits, InputBits>::pre32, decimation_shifts<SdrBits, InputBits>::post32);
}

template<typename StorageType, typename T, uint SdrBits, uint InputBits, bool IQOrder>
void Decimators<StorageType, T, SdrBits, InputBits, IQOrder>::decimate64_cen(SampleVector::iterator* it, const T* bufI, const T* bufQ, qint32 len)
{
    decimateSeparate<6>(it, bufI, bufQ, len, decimation_shifts<SdrBits, InputBits>::pre64, decimation_shifts<SdrBits, InputBits>::post64);
}

#endif /* INCLUDE_GPL_DSP_DECIMATORS_H_ */
