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

#if defined(__SSE2__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

/**
 * Treats denormal (subnormal) floating point numbers as zero in the current thread for the
 * lifetime of the object, then restores the previous mode.
 *
 * A recursive filter fed with zeros decays into denormal numbers and, because of rounding, may
 * never reach zero. Arithmetic on denormals can be many times slower than on normal numbers.
 * The mode belongs to the thread, so create the object in the thread that does the processing.
 */
class FlushDenormals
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
#if defined(__SSE2__) || defined(_M_X64)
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
    using Mode = unsigned int;
    static constexpr Mode m_flushBits = 0; // not supported: no change
    static Mode getMode() { return 0; }
    static void setMode(Mode) {}
#endif

    const Mode m_savedMode;
};

#endif // INCLUDE_DSP_FLUSHDENORMALS_H
