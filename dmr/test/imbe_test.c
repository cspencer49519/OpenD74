/* IMBE port check: dmr/vocoder/imbe.c (bit loops, cosine recurrence, inline scrambler) against a literal
   transcription of mbelib's algorithm (string/strtol bit reads, one cosf per DCT term, powf, the scrambler as
   an array), both on the generated tables. Hamming(15,11) is imbe_hamming1511 on both sides: the port deliberately
   replaces mbelib's decoder, whose syndrome table mis-corrects single errors (imbe_enc_test checks it). Random frames.   ./imbe_test [N]   (exit 0 = all match) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../vocoder/mbelib.h"
#include "../vocoder/imbe.h"

static int ref_ecc(char fr[8][23], char *d)
{
    char in[23], out[23], tmp[24], *p = d;
    unsigned short pr[115];
    int i, j, k, errs;
    errs = mbe_golay2312(fr[0], out);
    for (j = 0; j < 23; j++) fr[0][j] = out[j];
    for (j = 0, i = 22; i >= 11; i--) tmp[j++] = (char)(fr[0][i] + 48);
    tmp[12] = 0;
    pr[0] = (unsigned short)(16 * strtol(tmp, NULL, 2));
    for (i = 1; i < 115; i++) pr[i] = (unsigned short)((173 * pr[i - 1]) + 13849 - (65536 * (((173 * pr[i - 1]) + 13849) / 65536)));
    for (i = 1; i < 115; i++) pr[i] = pr[i] / 32768;
    k = 1;
    for (i = 1; i < 4; i++) for (j = 22; j >= 0; j--) fr[i][j] ^= (char)pr[k++];
    for (i = 4; i < 7; i++) for (j = 14; j >= 0; j--) fr[i][j] ^= (char)pr[k++];
    for (i = 0; i < 4; i++) {
        if (i > 0) { memcpy(in, fr[i], 23); errs += mbe_golay2312(in, out); for (j = 22; j > 10; j--) *p++ = out[j]; }
        else for (j = 22; j > 10; j--) *p++ = fr[i][j];
    }
    for (i = 4; i < 7; i++) { memcpy(in, fr[i], 15); errs += imbe_hamming1511(in, out); for (j = 14; j >= 4; j--) *p++ = out[j]; }
    for (j = 6; j >= 0; j--) *p++ = fr[7][j];
    return errs;
}

static int ref_parms(char *d, mbe_parms *cur, mbe_parms *prev)
{
    int Bm, ji, b, i, j, k, l, L, K, L9, m, b0, b2, bm, intkl[57];
    float Cik[7][11], rho, flokl[57], deltal[57], Sum77, Tl[57], Gm[7], Ri[7], sum, c1, c2;
    char tmp[13], bb[58][12];
    const uint8_t *bo;
    memset(bb, 0, sizeof bb);
    cur->repeat = prev->repeat;
    tmp[8] = 0;
    for (i = 0; i < 6; i++) tmp[i] = (char)(d[i] + 48);
    tmp[6] = (char)(d[85] + 48); tmp[7] = (char)(d[86] + 48);
    b0 = (int)strtol(tmp, NULL, 2);
    if (b0 > 207) return 1;
    cur->w0 = ((float)(4 * M_PI) / (float)((float)b0 + 39.5));
    L = (int)(0.9254 * (int)((M_PI / cur->w0) + 0.25));
    if (L > 56 || L < 9) return 1;
    cur->L = L; L9 = L - 9;
    K = L < 37 ? (int)((float)(L + 2) / 3.0f) : 12;
    cur->K = K;
    bo = imbe_bo[L9][0];
    for (i = 6; i < 85; i++, bo += 2) bb[bo[0]][bo[1]] = d[i];
    j = 1; k = K - 1;
    for (i = 1; i <= L; i++) { cur->Vl[i] = bb[1][k]; if (j == 3) { j = 1; if (k > 0) k--; else k = 0; } else j++; }
    tmp[6] = 0;
    for (i = 0; i < 6; i++) tmp[i] = (char)(bb[2][5 - i] + 48);
    b2 = (int)strtol(tmp, NULL, 2);
    Gm[1] = imbe_B2[b2];
    for (i = 2; i < 7; i++) {
        int nb = imbe_ba_bits[L9][i - 2];
        tmp[nb] = 0; k = 0;
        for (j = nb - 1; j >= 0; j--) tmp[k++] = (char)(bb[i + 1][j] + 48);
        bm = (int)strtol(tmp, NULL, 2);
        Gm[i] = imbe_ba_step[L9][i - 2] * ((float)bm - powf(2, (float)(nb - 1)) + 0.5f);
    }
    for (i = 1; i <= 6; i++) {
        sum = 0;
        for (m = 1; m <= 6; m++) sum += (float)(m == 1 ? 1 : 2) * Gm[m] * cosf((float)(M_PI * (float)(m - 1) * ((float)i - 0.5)) / 6.0f);
        Ri[i] = sum;
    }
    m = 8;
    for (i = 1; i <= 6; i++) {
        Cik[i][1] = Ri[i];
        for (k = 2; k <= imbe_ji[L9][i - 1]; k++) {
            Bm = imbe_hoba[L9][m - 8];
            for (b = 0; b < Bm; b++) tmp[b] = (char)(bb[m][(Bm - b) - 1] + 48);
            if (Bm == 0) Cik[i][k] = 0;
            else {
                tmp[Bm] = 0; bm = (int)strtol(tmp, NULL, 2);
                Cik[i][k] = (imbe_quantstep[Bm - 1] * imbe_standdev[k - 2]) * (((float)bm - powf(2, (float)(Bm - 1))) + 0.5f);
            }
            m++;
        }
    }
    l = 1;
    for (i = 1; i <= 6; i++) {
        ji = imbe_ji[L9][i - 1];
        for (j = 1; j <= ji; j++) {
            sum = 0;
            for (k = 1; k <= ji; k++)
                sum += (float)(k == 1 ? 1 : 2) * Cik[i][k] * cosf((float)(M_PI * (float)(k - 1) * ((float)j - 0.5)) / (float)ji);
            Tl[l++] = sum;
        }
    }
    rho = cur->L <= 15 ? 0.4f : cur->L <= 24 ? (0.03f * (float)cur->L) - 0.05f : 0.7f;
    if (cur->L > prev->L)
        for (l = prev->L + 1; l <= cur->L; l++) { prev->Ml[l] = prev->Ml[prev->L]; prev->log2Ml[l] = prev->log2Ml[prev->L]; }
    Sum77 = 0;
    for (l = 1; l <= cur->L; l++) {
        flokl[l] = ((float)prev->L / (float)cur->L) * (float)l;
        intkl[l] = (int)flokl[l];
        deltal[l] = flokl[l] - (float)intkl[l];
        Sum77 += ((1.0f - deltal[l]) * prev->log2Ml[intkl[l]]) + (deltal[l] * prev->log2Ml[intkl[l] + 1]);
    }
    Sum77 = (rho / (float)cur->L) * Sum77;
    for (l = 1; l <= cur->L; l++) {
        c1 = rho * (1.0f - deltal[l]) * prev->log2Ml[intkl[l]];
        c2 = rho * deltal[l] * prev->log2Ml[intkl[l] + 1];
        cur->log2Ml[l] = Tl[l] + c1 + c2 - Sum77;
        cur->Ml[l] = powf(2, cur->log2Ml[l]);
    }
    return 0;
}

int main(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 20000, t, i, j, bad_ecc = 0, bad_par = 0, valid = 0;
    mbe_parms rc, rp, rpe, mc, mp, mpe;
    float worst = 0, worst_m = 0;
    srand(1);
    mbe_initMbeParms(&rc, &rp, &rpe); mbe_initMbeParms(&mc, &mp, &mpe);
    for (t = 0; t < n; t++) {
        char f1[8][23], f2[8][23], d1[88], d2[88];
        int e1, e2, e0, r1, r2;
        for (i = 0; i < 8; i++) for (j = 0; j < 23; j++) f1[i][j] = f2[i][j] = (char)(rand() & 1);
        e1 = ref_ecc(f1, d1);
        e2 = imbe_ecc(f2, d2, &e0);
        if (e1 != e2 || memcmp(d1, d2, 88)) bad_ecc++;
        for (i = 0; i < 88; i++) d1[i] = (char)(rand() & 1);
        if (rand() % 8) {                                /* mostly a valid pitch */
            int b0 = rand() % 208;
            for (i = 0; i < 6; i++) d1[i] = (char)((b0 >> (7 - i)) & 1);
            d1[85] = (char)((b0 >> 1) & 1); d1[86] = (char)(b0 & 1);
        }
        memcpy(d2, d1, 88);
        r1 = ref_parms(d1, &rc, &rp);
        r2 = imbe_decode_parms(d2, &mc, &mp);
        if (r1 != r2) { bad_par++; continue; }
        if (r1 == 0) {
            int l;
            valid++;
            if (rc.L != mc.L || rc.K != mc.K || fabsf(rc.w0 - mc.w0) > 1e-5f) { bad_par++; continue; }
            for (l = 1; l <= rc.L; l++) {
                float e = fabsf(rc.log2Ml[l] - mc.log2Ml[l]), em = fabsf(rc.Ml[l] - mc.Ml[l]) / (rc.Ml[l] + 1e-9f);
                if (rc.Vl[l] != mc.Vl[l]) { bad_par++; break; }
                if (e > worst) worst = e;
                if (em > worst_m) worst_m = em;
            }
            mbe_moveMbeParms(&rc, &rp); mbe_moveMbeParms(&mc, &mp);
        }
    }
    printf("frames %d: ecc mismatches %d, parameter mismatches %d (valid %d), worst |log2Ml| diff %.2e, Ml rel %.2e\n",
           n, bad_ecc, bad_par, valid, worst, worst_m);
    return bad_ecc || bad_par || worst > 1e-3f;
}
