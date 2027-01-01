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

#include <cmath>
#include <cstdint>
#include <cstring>

#ifdef ACARSDEMOD_HAS_MBE
#include <mbelib-neo/mbelib.h>
#endif

#include "acarsaerovocoder.h"

#ifdef ACARSDEMOD_HAS_MBE

namespace {

// Aero-C 4800x3600 frame decode, from libaeroambe's mbelib fork
// (mbelib-master/ambe4800x3600.c and ambe4800x3600_const.h, ISC licence,
// Copyright (C) 2010 mbelib Author, modifications by Jonti Olds).
#include "acarsaerovocoder_const.h"

// 96 bit AMBE 4800x3600 frame to 6x24 bitplane mapping (libaeroambe AeroAMBE).
const uint8_t rX[96] = {
    23, 11, 14, 2, 5, 8, 9, 11, 22, 10, 13, 1, 4, 7, 8, 10, 21, 9, 12, 0, 3, 6, 7, 9, 20, 8, 11, 14, 2, 5, 6,
    8, 19, 7, 10, 13, 1, 4, 5, 7, 18, 6, 9, 12, 0, 3, 4, 6, 17, 5, 8, 11, 14, 2, 3, 5, 16, 4, 7, 10, 13, 1, 2,
    4, 15, 3, 6, 9, 12, 0, 1, 3, 14, 2, 5, 8, 11, 12, 0, 2, 13, 1, 4, 7, 10, 11, 13, 1, 12, 0, 3, 6, 9, 10, 12, 0
};

const uint8_t rW[96] = {
    0, 0, 1, 1, 2, 3, 4, 5, 0, 0, 1, 1, 2, 3, 4, 5, 0, 0, 1, 1, 2, 3, 4, 5, 0, 0, 1, 2, 2, 3, 4, 5, 0, 0, 1, 2,
    2, 3, 4, 5, 0, 0, 1, 2, 2, 3, 4, 5, 0, 0, 1, 2, 3, 3, 4, 5, 0, 0, 1, 2, 3, 3, 4, 5, 0, 0, 1, 2, 3, 3, 4, 5,
    0, 0, 1, 2, 3, 4, 4, 5, 0, 0, 1, 2, 3, 4, 5, 5, 0, 0, 1, 2, 3, 4, 5, 5
};

int eccAmbe4800x3600C0(char ambe_fr[6][24])
{
    char in[23], out[23];

    for (int j = 0; j < 23; j++) {
        in[j] = ambe_fr[0][j + 1];
    }
    int errs = mbe_golay2312(in, out);
    for (int j = 0; j < 23; j++) {
        ambe_fr[0][j + 1] = out[j];
    }
    return errs;
}

int eccAmbe4800x3600Data(char ambe_fr[6][24], char *ambe_d)
{
    int errs = 0;
    char *ambe = ambe_d;
    char hin[15], hout[15];

    // C0: 12 data bits
    for (int j = 23; j > 11; j--) {
        *ambe++ = ambe_fr[0][j];
    }

    // C1..C3: three Hamming(15,11) blocks
    for (int i = 1; i < 4; i++)
    {
        for (int j = 0; j < 15; j++) {
            hin[j] = ambe_fr[i][j];
        }
        errs += mbe_hamming1511(hin, hout);
        for (int j = 14; j >= 4; j--) {
            *ambe++ = hout[j];
        }
    }

    // C4 (13 bits) and C5 (14 bits), unprotected
    for (int j = 12; j >= 0; j--) {
        *ambe++ = ambe_fr[4][j];
    }
    for (int j = 13; j >= 0; j--) {
        *ambe++ = ambe_fr[5][j];
    }

    return errs;
}

void demodulateAmbe4800x3600Data(char ambe_fr[6][24])
{
    unsigned short pr[115];
    unsigned short foo = 0;

    for (int i = 23; i >= 12; i--)
    {
        foo <<= 1;
        foo |= (unsigned short) ambe_fr[0][i];
    }
    pr[0] = (unsigned short) (16 * foo);
    for (int i = 1; i < 115; i++) {
        pr[i] = (unsigned short) ((173 * pr[i - 1]) + 13849 - (65536 * (((173 * pr[i - 1]) + 13849) / 65536)));
    }
    for (int i = 1; i < 115; i++) {
        pr[i] = pr[i] / 32768;
    }

    int k = 1;
    for (int i = 1; i < 4; i++)
    {
        for (int j = 14; j >= 0; j--)
        {
            ambe_fr[i][j] = (char) (ambe_fr[i][j] ^ pr[k]);
            k++;
        }
    }
}

// Decode the 72 Aero 4800x3600 parameter bits into an MBE model in cur_mp, predicting
// from prev_mp. Returns 0 for a voice frame, 2 for a silence/erasure frame and 3 for a
// tone frame (as the libaeroambe mbelib fork does).
int decodeAmbe3600Parms(char *ambe_d, mbe_parms *cur_mp, mbe_parms *prev_mp)
{
    int b0, b2;
    float Cik[9][18], flokl[57], deltal[57], Tl[57], Gm[9], Ri[9];
    float sum, c1, c2, deltaGamma, BigGamma, unvc;
    char bb[58][12];
    std::memset(bb, 0, sizeof(bb));

    cur_mp->repeatCount = prev_mp->repeatCount;

    // Fundamental frequency index b0
    b0 = 0;
    b0 |= ambe_d[0] << 6;
    b0 |= ambe_d[1] << 5;
    b0 |= ambe_d[2] << 4;
    b0 |= ambe_d[3] << 3;
    b0 |= ambe_d[4] << 2;
    b0 |= ambe_d[5] << 1;
    b0 |= ambe_d[71];

    if ((b0 >> 1) == 0x35) {
        return 3;   // Tone frame
    }

    if ((b0 >> 1) > 0x34)
    {
        // Silence frame
        cur_mp->w0 = (float) (2.0 * M_PI) / 32.0f;
        cur_mp->L = 14;
        for (int l = 1; l <= 14; l++) {
            cur_mp->Vl[l] = 0;
        }
        return 2;
    }

    cur_mp->w0 = (float) ((4.0 * M_PI) / ((2.0 * b0) + 39.5));
    cur_mp->L = (int) (0.9254 * (10 + (b0 >> 1)));

    if (cur_mp->L < 9) {
        cur_mp->L = 9;
    } else if (cur_mp->L > 56) {
        cur_mp->L = 56;
    }

    const int L9 = cur_mp->L - 9;
    unvc = 0.2046f / std::sqrt(cur_mp->w0);

    // Read parameter bits into bb
    const int *bo1 = bitorder[L9][0];
    const int *bo2 = bo1 + 1;
    for (int i = 6; i < 71; i++)
    {
        bb[*bo1][*bo2] = ambe_d[i];
        bo1 += 2;
        bo2 += 2;
    }

    // Voicing bits Vl
    int j = 0;
    const int c = cur_mp->L / 8;
    int k = 8 - 1;
    for (int i = 1; i <= cur_mp->L; i++)
    {
        cur_mp->Vl[i] = bb[1][k];
        if (j == c)
        {
            j = 0;
            if (k > 0) {
                k--;
            }
        }
        else
        {
            j++;
        }
    }

    float rho;
    if (cur_mp->L <= 15) {
        rho = 0.3f;
    } else if (cur_mp->L <= 24) {
        rho = 0.03f * (float) cur_mp->L - 0.05f;
    } else {
        rho = 0.8f;
    }

    // Gain index b2
    b2 = 0;
    for (int i = 5; i >= 0; i--) {
        b2 = (b2 << 1) | bb[2][i];
    }

    Gm[1] = 0.0f;
    deltaGamma = 0.42f * B2Aero[b2];
    cur_mp->gamma = deltaGamma + 0.5f * prev_mp->gamma;

    // Seven group average DCT coefficients
    for (int i = 0; i < 7; i++)
    {
        int ba1 = 0;
        const int bm = bitalloc[L9][i];
        for (int jj = bm - 1; jj >= 0; jj--)
        {
            ba1 = ba1 ^ bb[i + 3][jj];
            if (jj > 0) {
                ba1 <<= 1;
            }
        }
        float x;
        if (bm <= 4) {
            x = fxlookup[lookupoffset[bm] + ba1];
        } else {
            x = (float) ba1 - std::pow(2.0f, (float) (bm - 1));
            if (x < 0.0f) {
                x -= 0.5f;
            } else {
                x += 0.5f;
            }
        }
        x = x * dq_quantstep[bm - 1] * dq_prba_mul[i] + (dq_prba_add[i] * (1.0f - rho));
        Gm[i + 2] = x;
    }

    // Inverse DCT the gain vector
    for (int i = 1; i <= 8; i++)
    {
        sum = 0.0f;
        for (int mm = 1; mm <= 8; mm++)
        {
            const int am = (mm == 1) ? 1 : 2;
            sum += (float) am * Gm[mm] * std::cos((float) (M_PI * (mm - 1) * (i - 0.5)) / 8.0f);
        }
        Ri[i] = sum;
    }

    // Higher order coefficients
    int m = 7;
    for (int i = 1; i <= 8; i++)
    {
        Cik[i][1] = Ri[i];
        const int vl = AmbeAeroLmprbl[L9][i - 1];
        for (int kk = 2; kk <= vl; kk++)
        {
            int ba1 = 0;
            const int bm = bitalloc[L9][m];
            m++;
            for (int jj = bm - 1; jj >= 0; jj--)
            {
                ba1 = ba1 ^ bb[2 + m][jj];
                if (jj > 0) {
                    ba1 <<= 1;
                }
            }
            if (bm == 0)
            {
                Cik[i][kk] = 0.0f;
            }
            else
            {
                float x;
                if (bm <= 4) {
                    x = fxlookup[lookupoffset[bm] + ba1];
                } else {
                    x = (float) ba1 - std::pow(2.0f, (float) (bm - 1));
                    if (x < 0.0f) {
                        x -= 0.5f;
                    } else {
                        x += 0.5f;
                    }
                }
                x = x * dq_quantstep[bm - 1] * dq_hoc_mul[i - 1][kk - 2]
                  + (dq_hoc_add[i - 1][kk - 2] * (1.0f - rho));
                Cik[i][kk] = x;
            }
        }
    }

    // Inverse DCT each block
    int l = 1;
    for (int i = 1; i <= 8; i++)
    {
        const int ji = AmbeAeroLmprbl[L9][i - 1];
        for (int jj = 1; jj <= ji; jj++)
        {
            sum = 0.0f;
            for (int kk = 1; kk <= ji; kk++)
            {
                const int ak = (kk == 1) ? 1 : 2;
                sum += (float) ak * Cik[i][kk]
                     * std::cos((float) (M_PI * (kk - 1) * (jj - 0.5)) / (float) ji);
            }
            Tl[l] = sum;
            l++;
        }
    }

    // Fix up prediction when L grows
    if (cur_mp->L > prev_mp->L)
    {
        for (int ll = prev_mp->L + 1; ll <= cur_mp->L; ll++)
        {
            prev_mp->Ml[ll] = prev_mp->Ml[prev_mp->L];
            prev_mp->log2Ml[ll] = prev_mp->log2Ml[prev_mp->L];
        }
    }
    prev_mp->log2Ml[0] = prev_mp->log2Ml[1];
    prev_mp->Ml[0] = prev_mp->Ml[1];

    float Sum43 = 0.0f;
    for (l = 1; l <= cur_mp->L; l++)
    {
        flokl[l] = ((float) prev_mp->L / (float) cur_mp->L) * (float) l;
        const int intkl = (int) flokl[l];
        deltal[l] = flokl[l] - (float) intkl;
        Sum43 += ((1.0f - deltal[l]) * prev_mp->log2Ml[intkl])
               + (deltal[l] * prev_mp->log2Ml[intkl + 1]);
    }
    Sum43 = (0.65f / (float) cur_mp->L) * Sum43;

    float Sum42 = 0.0f;
    for (l = 1; l <= cur_mp->L; l++) {
        Sum42 += Tl[l];
    }
    Sum42 = Sum42 / (float) cur_mp->L;
    BigGamma = cur_mp->gamma - 0.5f * (std::log((float) cur_mp->L) / std::log(2.0f)) - Sum42;

    for (l = 1; l <= cur_mp->L; l++)
    {
        const int intkl = (int) flokl[l];
        c1 = 0.65f * (1.0f - deltal[l]) * prev_mp->log2Ml[intkl];
        c2 = 0.65f * deltal[l] * prev_mp->log2Ml[intkl + 1];
        cur_mp->log2Ml[l] = Tl[l] + c1 + c2 - Sum43 + BigGamma;
        if (cur_mp->Vl[l] == 1) {
            cur_mp->Ml[l] = std::exp(0.693f * cur_mp->log2Ml[l]);
        } else {
            cur_mp->Ml[l] = unvc * std::exp(0.693f * cur_mp->log2Ml[l]);
        }
    }

    return 0;
}

} // namespace

struct AcarsAeroVocoder::State
{
    mbe_parms m_cur;
    mbe_parms m_prev;
    mbe_parms m_prevEnhanced;
};

AcarsAeroVocoder::AcarsAeroVocoder() :
    m_state(new State())
{
    reset();
}

AcarsAeroVocoder::~AcarsAeroVocoder()
{
    delete m_state;
}

bool AcarsAeroVocoder::isAvailable()
{
    return true;
}

void AcarsAeroVocoder::reset()
{
    mbe_initMbeParms(&m_state->m_cur, &m_state->m_prev, &m_state->m_prevEnhanced);
    m_lastErrors = 0;
    m_lastSpecial = false;
}

bool AcarsAeroVocoder::decode(const uint8_t *frame, short *audio)
{
    m_lastErrors = 0;
    m_lastSpecial = false;

    // 96 bits, LSB first within each 12 octet frame, into the 6x24 bitplanes.
    char ambe_fr[6][24];
    std::memset(ambe_fr, 0, sizeof(ambe_fr));

    for (int i = 0; i < 96; i++)
    {
        const int bit = (frame[i / 8] >> (i % 8)) & 1;
        ambe_fr[rW[i]][rX[i]] = (char) bit;
    }

    char ambe_d[72];
    int errs = eccAmbe4800x3600C0(ambe_fr);
    demodulateAmbe4800x3600Data(ambe_fr);
    int errs2 = errs + eccAmbe4800x3600Data(ambe_fr, ambe_d);
    m_lastErrors = errs2;

    int bad = decodeAmbe3600Parms(ambe_d, &m_state->m_cur, &m_state->m_prev);

    if ((bad == 2) || (bad == 3))
    {
        m_state->m_cur.repeatCount = 0;
        m_lastSpecial = true;
    }
    else if (errs2 > 3)
    {
        const int prevRepeat = m_state->m_prev.repeatCount;
        mbe_useLastMbeParms(&m_state->m_cur, &m_state->m_prev);
        m_state->m_cur.repeatCount = prevRepeat + 1;
        m_lastSpecial = true;
    }
    else
    {
        m_state->m_cur.repeatCount = 0;
    }

    if (bad == 0)
    {
        if (m_state->m_cur.repeatCount <= 3)
        {
            mbe_moveMbeParms(&m_state->m_cur, &m_state->m_prev);
            mbe_spectralAmpEnhance(&m_state->m_cur);

            // mbevocoder's synthesis is at the DVSI AMBE-3000R level (MBE_OUTPUT_SCALE),
            // about 10.5 dB below the mbelib fork JAERO uses for Aero. Scale back up so
            // the default volume matches JAERO's decoded audio.
            float floatPcm[m_samplesPerFrame];
            mbe_synthesizeSpeechf(floatPcm, &m_state->m_cur, &m_state->m_prevEnhanced);
            for (int i = 0; i < m_samplesPerFrame; i++)
            {
                long v = std::lround((double) floatPcm[i] * 7.0 * 3.3);
                if (v > 32760) {
                    v = 32760;
                } else if (v < -32760) {
                    v = -32760;
                }
                audio[i] = (short) v;
            }

            mbe_moveMbeParms(&m_state->m_cur, &m_state->m_prevEnhanced);
            return true;
        }
    }

    mbe_synthesizeSilence(audio);
    mbe_initMbeParms(&m_state->m_cur, &m_state->m_prev, &m_state->m_prevEnhanced);
    return false;
}

#else

struct AcarsAeroVocoder::State {};

AcarsAeroVocoder::AcarsAeroVocoder() : m_state(nullptr) {}
AcarsAeroVocoder::~AcarsAeroVocoder() {}

bool AcarsAeroVocoder::isAvailable()
{
    return false;
}

void AcarsAeroVocoder::reset()
{
    m_lastErrors = 0;
    m_lastSpecial = false;
}

bool AcarsAeroVocoder::decode(const uint8_t *frame, short *audio)
{
    (void) frame;
    std::memset(audio, 0, m_samplesPerFrame * sizeof(short));
    return false;
}

#endif // ACARSDEMOD_HAS_MBE
