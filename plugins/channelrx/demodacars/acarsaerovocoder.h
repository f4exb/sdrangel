///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Jon Beniston, M7RCE <jon@beniston.com>                     //
// Some code by AI                                                               //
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

#ifndef INCLUDE_ACARSAEROVOCODER_H
#define INCLUDE_ACARSAEROVOCODER_H

#include <cstdint>

// AMBE 4800x3600 (AMBE 3.6 kbps + 1.2 kbps FEC) decoder for Inmarsat Aero-C
// 8400 bps voice frames.
//
// This is the decoder JAERO uses through libaeroambe, with the 4800x3600 frame
// ECC and parameter decode from the ISC-licensed libaeroambe mbelib fork
// (mbelib-master/ambe4800x3600.c and ambe4800x3600_const.h, Copyright (C) 2010
// mbelib Author, modified by Jonti Olds) adapted to mbevocoder's mbelib-neo
// synthesis (mbe_synthesizeSpeech / mbe_parms), so no second copy of mbelib is
// linked into the plugin. The 96 bit to 6x24 bitplane mapping and the 12 byte
// frame packing are those of libaeroambe/AeroAMBE and JAERO's AeroL::DecodeC.
class AcarsAeroVocoder
{
public:
    static constexpr int m_frameBytes = 12;
    static constexpr int m_samplesPerFrame = 160;   // 20 ms at 8 kHz

    AcarsAeroVocoder();
    ~AcarsAeroVocoder();

    static bool isAvailable();

    void reset();

    //! Decode one 12 byte Aero-C voice frame (bits LSB-first within each byte, as
    //! extracted by AcarsAeroReceiver). Writes 160 samples of 8 kHz mono audio to
    //! audio. Returns true if a frame was decoded (false leaves silence / repeats
    //! the previous model as the decoder dictates).
    bool decode(const uint8_t *frame, short *audio);

    //! Number of channel errors corrected in the last frame (C0 + C1..C3)
    int lastErrors() const { return m_lastErrors; }
    //! Whether the last frame was muted/repeated as an erasure or tone
    bool lastSpecial() const { return m_lastSpecial; }

private:
    struct State;

    State *m_state;
    int m_lastErrors = 0;
    bool m_lastSpecial = false;
};

#endif // INCLUDE_ACARSAEROVOCODER_H
