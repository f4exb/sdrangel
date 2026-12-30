///////////////////////////////////////////////////////////////////////////////////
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

#ifndef INCLUDE_DSP_FLUSHDENORMALS_H
#define INCLUDE_DSP_FLUSHDENORMALS_H

#include <cstdint>

// SSE2: GCC and Clang define __SSE2__, MSVC defines _M_X64 for 64 bit and _M_IX86_FP for 32 bit
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && (_M_IX86_FP >= 2))
#define SDR_FLUSHDENORMALS_X86
#include <xmmintrin.h>
#endif

/**
 * Treats denormal (subnormal) floating point numbers as zero in the current thread for the
 * lifetime of the object, then restores the previous mode.
 *
 * A recursive filter fed with zeros decays into denormal numbers and, because of rounding, may
 * never reach zero: a narrowband filter such as PhaseLock's biquad or LowPassFilterRC stalls at
 * a few subnormal units in the last place rather than flushing to zero. Arithmetic on denormals
 * can be many times slower than on normal numbers, and a FIR filter fed the decaying tail is as
 * slow, its history being full of them.
 *
 * The mode belongs to the thread, so create the object in the thread that does the processing.
 * On x86 restoring MXCSR also restores its sticky exception flags, so those raised while the
 * object was alive are cleared; nothing reads them.
 *
 * Supported: x86 with SSE2 (GCC, Clang and MSVC, 32 or 64 bit) and AArch64 (GCC, Clang).
 * On any other architecture, such as 32 bit ARM or MSVC ARM64, the object does nothing.
 */
class FlushDenormals final
{
public:
    FlushDenormals() :
        m_savedMode(getMode())
    {
        setMode(m_savedMode | m_flushBits);
    }

    ~FlushDenormals() { setMode(m_savedMode); }

    FlushDenormals(const FlushDenormals&) = delete;
    FlushDenormals& operator=(const FlushDenormals&) = delete;

private:
#ifdef SDR_FLUSHDENORMALS_X86
    using Mode = unsigned int;
    static constexpr Mode m_flushBits = 0x8040; //!< MXCSR: flush to zero (bit 15), denormals are zero (bit 6)
    static Mode getMode() { return _mm_getcsr(); }
    static void setMode(Mode mode) { _mm_setcsr(mode); }
#elif defined(__aarch64__)
    using Mode = std::uint64_t;
    static constexpr Mode m_flushBits = 1u << 24; //!< FPCR: flush to zero
    static Mode getMode() { Mode mode; __asm__ __volatile__("mrs %0, fpcr" : "=r"(mode)); return mode; }
    static void setMode(Mode mode) { __asm__ __volatile__("msr fpcr, %0" : : "r"(mode)); }
#else
    // No way to flush denormals here (32 bit ARM, MSVC ARM64, ...): leave the FP mode alone
    using Mode = unsigned int;
    static constexpr Mode m_flushBits = 0; // not supported: no change
    static Mode getMode() { return 0; }
    static void setMode(Mode) {}
#endif

    const Mode m_savedMode;
};

#ifdef SDR_FLUSHDENORMALS_X86
#undef SDR_FLUSHDENORMALS_X86
#endif

#endif // INCLUDE_DSP_FLUSHDENORMALS_H
