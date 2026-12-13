/*
 * IMBE 7200x4400 (P25 Phase 1 full rate) frame ECC and parameter decode for the TH-D74 DSP.
 *
 * Port of mbelib's imbe7200x4400.c (Copyright (C) 2010 mbelib Author, ISC licence, see COPYRIGHT.mbelib):
 * same algorithm and tables (imbe_tab.h, generated from imbe7200x4400_const.h by tools/imbe_tables.py). Changes:
 * no strtol / string building (bit loops), uint8_t tables, powf(2, n) -> exact powers of two, and the
 * per-block inverse DCTs use a cosine recurrence (one cosf per output instead of one per term). Synthesis is
 * shared with AMBE (voc.c: mbe_spectralAmpEnhance + oscillator banks).
 *
 * Freestanding C99 (host + C674x).
 */
#include "mini_libc.h"
#include "mbelib.h"
#include "imbe.h"
#include "imbe_tab.h"

/* Hamming(15,11) with mbelib's check rows (hammingGenerator = MMDVMHost encode15113_1): syndrome bit (3 - i) =
   parity of (word & row i); a single error at bit j gives the syndrome column of j. mbelib's own decoder flips
   bit (syndrome - 1) instead, which mis-corrects about a third of single errors. Returns 1 if a bit was fixed. */
static const uint16_t ham_rows[4] = { 0x7f08, 0x78e4, 0x66d2, 0x55b1 };
int imbe_hamming1511(const char *in, char *out)
{
    unsigned w = 0, s = 0;
    int i, j, fixed = 0;
    for (j = 14; j >= 0; j--) w = (w << 1) | (unsigned)(in[j] & 1);
    for (i = 0; i < 4; i++) {
        unsigned x = w & ham_rows[i];
        x ^= x >> 8; x ^= x >> 4; x ^= x >> 2; x ^= x >> 1;
        s |= (x & 1u) << (3 - i);
    }
    if (s)
        for (j = 0; j < 15; j++) {
            unsigned c = 0;
            for (i = 0; i < 4; i++) c |= ((ham_rows[i] >> j) & 1u) << (3 - i);
            if (c == s) { w ^= 1u << j; fixed = 1; break; }
        }
    for (j = 0; j < 15; j++) out[j] = (char)((w >> j) & 1);
    return fixed;
}

/* imbe_fr[8][23] as mbelib orders it (c0..c7, bit j of a codeword at [i][j]) -> 88 data bits (imbe_d order).
   Returns the corrected-bit count over all codewords; *errs0 gets c0's (it seeds the scrambler). */
int imbe_ecc(char fr[8][23], char d[88], int *errs0)
{
    char out[23];
    int i, j, k = 0, errs, e0;
    unsigned pr, foo = 0;

    e0 = mbe_golay2312(fr[0], out);
    for (j = 0; j < 23; j++) fr[0][j] = out[j];
    /* scrambler seeded from c0's 12 data bits (mbe_demodulateImbe7200x4400Data) */
    for (j = 22; j >= 11; j--) foo = (foo << 1) | (unsigned)(fr[0][j] & 1);
    pr = (16u * foo) & 0xFFFFu;
    for (i = 1; i < 7; i++) {
        int n = i < 4 ? 23 : 15;
        for (j = n - 1; j >= 0; j--) {
            pr = (173u * pr + 13849u) & 0xFFFFu;
            fr[i][j] ^= (char)(pr >> 15);
        }
    }
    errs = e0;
    for (j = 22; j > 10; j--) d[k++] = fr[0][j];
    for (i = 1; i < 4; i++) {
        errs += mbe_golay2312(fr[i], out);
        for (j = 22; j > 10; j--) d[k++] = out[j];
    }
    for (i = 4; i < 7; i++) {
        errs += imbe_hamming1511(fr[i], out);
        for (j = 14; j >= 4; j--) d[k++] = out[j];
    }
    for (j = 6; j >= 0; j--) d[k++] = fr[7][j];
    if (errs0) *errs0 = e0;
    return errs;
}

/* bits [n-1..0] of row r of bb, MSB first */
static int bits_msb(const char *row, int n)
{
    int v = 0, b;
    for (b = n - 1; b >= 0; b--) v = (v << 1) | (row[b] & 1);
    return v;
}

/* mbe_decodeImbe4400Parms: 0 = ok, 1 = invalid (silence / bad pitch: repeat the last frame) */
int imbe_decode_parms(const char *d, mbe_parms *cur, mbe_parms *prev)
{
    int b0, L, K, L9, i, j, k, l, m, ji;
    int intkl[57];
    char bb[58][12];
    float Cik[7][11], Gm[7], Ri[7], Tl[57], deltal[57], rho, sum77;
    const uint8_t *bo;

    cur->repeat = prev->repeat;
    b0 = 0;
    for (i = 0; i < 6; i++) b0 = (b0 << 1) | d[i];
    b0 = (b0 << 2) | (d[85] << 1) | d[86];
    if (b0 > 207) return 1;                          /* 216..219 silence, others invalid */
    cur->w0 = (4.0f * (float)M_PI) / ((float)b0 + 39.5f);
    L = (int)(0.9254f * (float)(int)(((float)M_PI / cur->w0) + 0.25f));
    if (L > 56 || L < 9) return 1;
    cur->L = L; L9 = L - 9;
    K = L < 37 ? (L + 2) / 3 : 12;
    cur->K = K;

    for (i = 0; i < 58; i++) for (j = 0; j < 12; j++) bb[i][j] = 0;
    bo = imbe_bo[L9][0];
    for (i = 6; i < 85; i++, bo += 2) bb[bo[0]][bo[1]] = d[i];

    /* voicing: one bit per 3 harmonics, from b1's top bit down */
    j = 1; k = K - 1;
    for (i = 1; i <= L; i++) {
        cur->Vl[i] = bb[1][k];
        if (j == 3) { j = 1; if (k > 0) k--; } else j++;
    }

    /* gain G1 (b2), G2..G6 (b3..b7, annex E) */
    Gm[1] = imbe_B2[bits_msb(bb[2], 6)];
    for (i = 2; i < 7; i++) {
        int nb = imbe_ba_bits[L9][i - 2];
        Gm[i] = imbe_ba_step[L9][i - 2] * ((float)bits_msb(bb[i + 1], nb) - (float)(1 << (nb - 1)) + 0.5f);
    }
    /* inverse DCT of G -> R (6 points) */
    for (i = 1; i <= 6; i++) {
        float s = 0.0f;
        for (m = 1; m <= 6; m++)
            s += (m == 1 ? 1.0f : 2.0f) * Gm[m] * m_cosf(((float)M_PI * (float)(m - 1) * ((float)i - 0.5f)) / 6.0f);
        Ri[i] = s;
    }

    /* higher-order DCT coefficients b8..bL+1 */
    m = 8;
    for (i = 1; i <= 6; i++) {
        Cik[i][1] = Ri[i];
        for (k = 2; k <= imbe_ji[L9][i - 1]; k++) {
            int Bm = imbe_hoba[L9][m - 8];
            Cik[i][k] = Bm ? (imbe_quantstep[Bm - 1] * imbe_standdev[k - 2]) *
                                 ((float)bits_msb(bb[m], Bm) - (float)(1 << (Bm - 1)) + 0.5f)
                           : 0.0f;
            m++;
        }
    }
    /* inverse DCT of each block: cos((k-1) th) by the Chebyshev recurrence, th = pi (j - 0.5) / ji */
    l = 1;
    for (i = 1; i <= 6; i++) {
        ji = imbe_ji[L9][i - 1];
        for (j = 1; j <= ji; j++) {
            float th = ((float)M_PI * ((float)j - 0.5f)) / (float)ji, c1 = m_cosf(th), cprev = 1.0f, ccur = c1, s;
            s = Cik[i][1];
            for (k = 2; k <= ji; k++) {
                float cn;
                s += 2.0f * Cik[i][k] * ccur;
                cn = 2.0f * c1 * ccur - cprev; cprev = ccur; ccur = cn;
            }
            Tl[l++] = s;
        }
    }

    /* log2 Ml from the prediction residual and the previous frame (eqs 75-79) */
    rho = cur->L <= 15 ? 0.4f : cur->L <= 24 ? 0.03f * (float)cur->L - 0.05f : 0.7f;
    if (cur->L > prev->L)
        for (l = prev->L + 1; l <= cur->L; l++) { prev->Ml[l] = prev->Ml[prev->L]; prev->log2Ml[l] = prev->log2Ml[prev->L]; }
    sum77 = 0.0f;
    for (l = 1; l <= cur->L; l++) {
        float fl = ((float)prev->L / (float)cur->L) * (float)l;
        intkl[l] = (int)fl;
        deltal[l] = fl - (float)intkl[l];
        sum77 += (1.0f - deltal[l]) * prev->log2Ml[intkl[l]] + deltal[l] * prev->log2Ml[intkl[l] + 1];
    }
    sum77 *= rho / (float)cur->L;
    for (l = 1; l <= cur->L; l++) {
        float c1 = rho * (1.0f - deltal[l]) * prev->log2Ml[intkl[l]];
        float c2 = rho * deltal[l] * prev->log2Ml[intkl[l] + 1];
        cur->log2Ml[l] = Tl[l] + c1 + c2 - sum77;
        cur->Ml[l] = m_powf(2.0f, cur->log2Ml[l]);
    }
    return 0;
}
