/* IMBE encoder checks (dmr/vocoder/imbe_enc.c):
 *   1. FEC: random 88-bit frames -> imbe_fec_encode -> imbe_ecc: 0 corrections, same bits; one flipped bit per
 *      codeword is corrected.
 *   2. Requantization: random valid frames -> decoder model -> imbe_enc -> must give the same 88 bits (the
 *      quantizers are exact inverses of the decoder and the prediction history stays in step).
 *   3. Speech (optional): models.bin from tools/xc_model_dump (the radio's D-STAR mic frames) -> IMBE -> decode;
 *      writes ref.wav (the D-STAR model synthesized directly) and imbe.wav (after IMBE), prints levels and the
 *      log-magnitude error.
 *   ./imbe_enc_test [models.bin ref.wav imbe.wav [gain]]      (exit 0 = checks 1 and 2 pass) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../vocoder/mbelib.h"
#include "../vocoder/imbe.h"
#include "../vocoder/imbe_enc.h"

static uint32_t rs = 12345;
static int rbit(void) { rs = rs * 1103515245u + 12345u; return (rs >> 16) & 1; }

static void wav_hdr(FILE *f, unsigned n)
{
    unsigned b = n * 2, r = 8000, br = 16000, c;
    fwrite("RIFF", 1, 4, f); c = 36 + b; fwrite(&c, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    c = 16; fwrite(&c, 4, 1, f); { short s[2] = { 1, 1 }; fwrite(s, 2, 2, f); }
    fwrite(&r, 4, 1, f); fwrite(&br, 4, 1, f); { short s[2] = { 2, 16 }; fwrite(s, 2, 2, f); }
    fwrite("data", 1, 4, f); fwrite(&b, 4, 1, f);
}

/* random frame with a valid pitch code (b0 <= 207) */
static void rand_frame(char d[88])
{
    int i, b0;
    for (i = 0; i < 88; i++) d[i] = (char)rbit();
    d[87] = 0;
    b0 = 0;
    for (i = 0; i < 6; i++) b0 = (b0 << 1) | d[i];
    b0 = (b0 << 2) | (d[85] << 1) | d[86];
    if (b0 > 207) d[0] = 0;
}

static int check_fec(int n)
{
    int f, bad = 0, i, r, j;
    for (f = 0; f < n; f++) {
        char d[88], d2[88], fr[8][23], fr2[8][23];
        int e0, e;
        for (i = 0; i < 88; i++) d[i] = (char)rbit();
        imbe_fec_encode(d, fr);
        memcpy(fr2, fr, sizeof fr);
        e = imbe_ecc(fr2, d2, &e0);
        if (e != 0 || memcmp(d, d2, 88)) { bad++; continue; }
        /* one error in each codeword c0..c6 (data or parity part) */
        memcpy(fr2, fr, sizeof fr);
        for (r = 0; r < 7; r++) { j = (int)((rs >> 8) % (r < 4 ? 23u : 15u)); rbit(); fr2[r][j] ^= 1; }
        e = imbe_ecc(fr2, d2, &e0);
        if (memcmp(d, d2, 88)) bad++;
    }
    printf("FEC: %d frames, %d bad\n", n, bad);
    return bad;
}

/* Hamming(15,11): every codeword, every single-bit error */
static int check_hamming(void)
{
    int u, j, bad = 0;
    for (u = 0; u < 2048; u++) {
        char d[88] = { 0 }, fr[8][23], in[15], out[15];
        int i;
        for (i = 0; i < 11; i++) d[48 + i] = (char)((u >> (10 - i)) & 1);
        imbe_fec_encode(d, fr);                          /* c4 = fr[4], whitened: undo by re-encoding only c4 */
        {   unsigned blk = (unsigned)u << 4; static const unsigned H[4] = { 0x7f08, 0x78e4, 0x66d2, 0x55b1 };
            for (i = 0; i < 4; i++) { unsigned x = blk & H[i] & 0x7ff0u; x ^= x >> 8; x ^= x >> 4; x ^= x >> 2; x ^= x >> 1;
                                      blk |= (x & 1u) << (3 - i); }
            for (i = 0; i < 15; i++) in[i] = (char)((blk >> i) & 1); }
        if (imbe_hamming1511(in, out) != 0 || memcmp(in, out, 15)) { bad++; continue; }
        for (j = 0; j < 15; j++) {
            char e[15];
            memcpy(e, in, 15); e[j] ^= 1;
            if (imbe_hamming1511(e, out) != 1 || memcmp(in, out, 15)) bad++;
        }
    }
    printf("Hamming(15,11): 2048 codewords x 15 single errors, %d bad\n", bad);
    return bad;
}

static int check_requant(int n)
{
    mbe_parms cur, prev, prev_e;
    imbe_enc_t e;
    int f, bad = 0, bits = 0, skipped = 0, i;
    mbe_initMbeParms(&cur, &prev, &prev_e);
    imbe_enc_init(&e);
    for (f = 0; f < n; f++) {
        char d[88], d2[88];
        int diff = 0;
        float mn = 99.0f;
        rand_frame(d);
        if (imbe_decode_parms(d, &cur, &prev)) { f--; continue; }
        for (i = 1; i <= cur.L; i++) if (cur.log2Ml[i] < mn) mn = cur.log2Ml[i];
        /* random bits can decode to magnitudes below the encoder's floor (log2 -8; speech stays above -5):
           not representable, skipped. The encoder runs on its own history otherwise, so a mismatch after such a
           frame would show; re-sync it to the decoder's to keep frames independent. */
        if (mn < -7.9f) { skipped++; mbe_moveMbeParms(&cur, &prev); e.L = prev.L;
                          for (i = 0; i < 57; i++) e.log2Ml[i] = prev.log2Ml[i];
                          e.log2Ml[57] = e.log2Ml[56]; continue; }
        imbe_enc_frame(&e, cur.w0, cur.L, cur.Vl, cur.Ml, 1.0f, d2);
        for (i = 0; i < 87; i++) diff += d[i] != d2[i];
        if (diff) { bad++; bits += diff; if (bad <= 5) printf("  frame %d: %d bits differ (L %d)\n", f, diff, cur.L); }
        mbe_moveMbeParms(&cur, &prev);
    }
    printf("requantization: %d frames, %d differ (%d bits), %d below the floor skipped\n", n, bad, bits, skipped);
    return bad;
}

typedef struct { float w0; int32_t L; int32_t Vl[57]; float Ml[57]; } rec_t;

static void synth(mbe_parms *cur, mbe_parms *prev, mbe_parms *prev_e, FILE *f, double *e2)
{
    float buf[160];
    short s[160];
    int i;
    mbe_moveMbeParms(cur, prev);
    mbe_spectralAmpEnhance(cur);
    mbe_synthesizeSpeechf(buf, cur, prev_e, 3);
    mbe_moveMbeParms(cur, prev_e);
    mbe_floattoshort(buf, s);
    for (i = 0; i < 160; i++) *e2 += (double)s[i] * s[i];
    fwrite(s, 2, 160, f);
}

static void speech(const char *mf, const char *wref, const char *wimbe, float gain)
{
    FILE *in = fopen(mf, "rb"), *fr = fopen(wref, "wb"), *fi = fopen(wimbe, "wb");
    mbe_parms rc, rp, re, dc, dp, de;
    imbe_enc_t e;
    rec_t r;
    unsigned n = 0;
    double er = 0, ei = 0, lerr = 0, nh = 0, verr = 0;
    if (!in || !fr || !fi) { perror("open"); exit(1); }
    wav_hdr(fr, 0); wav_hdr(fi, 0);
    mbe_initMbeParms(&rc, &rp, &re);
    mbe_initMbeParms(&dc, &dp, &de);
    imbe_enc_init(&e);
    while (fread(&r, sizeof r, 1, in) == 1) {
        char d[88];
        int l;
        if (r.L == 0) continue;
        /* reference: the D-STAR model itself */
        rc.w0 = r.w0; rc.L = r.L;
        for (l = 1; l <= r.L; l++) { rc.Vl[l] = r.Vl[l]; rc.Ml[l] = r.Ml[l]; rc.log2Ml[l] = log2f(r.Ml[l] + 1e-9f); }
        synth(&rc, &rp, &re, fr, &er);
        /* IMBE */
        imbe_enc_frame(&e, r.w0, r.L, r.Vl, r.Ml, gain, d);
        if (imbe_decode_parms(d, &dc, &dp) == 0) {
            for (l = 1; l <= dc.L; l++) {                      /* source sampled at the decoded harmonic */
                int ls = (int)((float)l * dc.w0 / r.w0 + 0.5f);
                if (ls < 1) ls = 1;
                if (ls > r.L) ls = r.L;
                lerr += fabs(dc.log2Ml[l] - log2f(gain * r.Ml[ls] + 1e-9f));
                verr += (dc.Vl[l] != 0) != (r.Vl[ls] != 0);
                nh++;
            }
        }
        synth(&dc, &dp, &de, fi, &ei);
        n++;
    }
    fseek(fr, 0, SEEK_SET); wav_hdr(fr, n * 160); fclose(fr);
    fseek(fi, 0, SEEK_SET); wav_hdr(fi, n * 160); fclose(fi);
    printf("speech: %u frames; RMS ref %.0f, imbe %.0f (%.2f dB); mean |log2 M error| %.3f (%.2f dB); voicing differs %.1f%%\n",
           n, sqrt(er / (n * 160.0)), sqrt(ei / (n * 160.0)), 10 * log10(ei / er), lerr / nh, 6.02 * lerr / nh, 100 * verr / nh);
}

int main(int argc, char **argv)
{
    int bad = check_hamming() + check_fec(20000) + check_requant(20000);
    {
        mbe_parms c, p, pe;
        mbe_initMbeParms(&c, &p, &pe);
        printf("imbe_null decodes: %s, w0 %.4f L %d\n", imbe_decode_parms(imbe_null, &c, &p) ? "invalid" : "ok", c.w0, c.L);
    }
    if (argc >= 4) speech(argv[1], argv[2], argv[3], argc > 4 ? (float)atof(argv[4]) : 1.0f);
    return bad ? 1 : 0;
}
