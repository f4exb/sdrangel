///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// One-byte LoRa sync word to modulated symbol mapping.                          //
// Fix and analysis from gr-lora_sdr PR #167 by Pierros Papadeas (ppapadeas),    //
// GPL-3.0-or-later (https://github.com/tapparelj/gr-lora_sdr/pull/167).         //
///////////////////////////////////////////////////////////////////////////////////

#ifndef _UTIL_LORASYNC_H_
#define _UTIL_LORASYNC_H_

// Convert one nibble of a one-byte LoRa sync word into its modulated symbol
// (chirp start bin) for the given number of symbols (2^SF).
//
// A Semtech SX126x sends each nibble as a signed 4-bit value times 8, reduced
// modulo 2^SF. The older (nibble * 8) formula only agrees for nibbles below 8
// and, for any nibble, at SF7 where (n - 16) * 8 == n * 8 (mod 128).
inline int loraSyncWordSymbol(unsigned int nibble, unsigned int symbolCount)
{
    const int n = static_cast<int>(nibble & 0x0FU);
    const int signedNibble = (n >= 8) ? (n - 16) : n;
    const int bins = static_cast<int>(symbolCount);

    if (bins <= 0) {
        return 0;
    }

    const int sym = signedNibble * 8;
    return ((sym % bins) + bins) % bins;
}

#endif // _UTIL_LORASYNC_H_
