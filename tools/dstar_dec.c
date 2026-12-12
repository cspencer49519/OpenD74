/* Decode D-STAR AMBE voice frames (9 bytes each, on-air bit order) to an 8 kHz 16-bit WAV with mbelib.
 *   dstar_dec frames.bin out.wav [msb] [inv]
 * Default bit order: on-air bit i = (byte[i/8] >> (i%8)) & 1 (LSB first, as the TH-D74 DV generator sends).
 * 'msb' = MSB first, 'inv' = invert all bits. Interleave tables dW/dX from DSD (ISC). Prints per-frame errors. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mbelib.h"
static const int dW[72] = {0,0,3,2,1,1,0,0,1,1,0,0,3,2,1,1,3,2,1,1,0,0,3,2,0,0,3,2,1,1,0,0,1,1,0,0,3,2,1,1,3,2,1,1,0,0,3,2,0,0,3,2,1,1,0,0,1,1,0,0,3,2,1,1,3,3,2,1,0,0,3,3};
static const int dX[72] = {10,22,11,9,10,22,11,23,8,20,9,21,10,8,9,21,8,6,7,19,8,20,9,7,6,18,7,5,6,18,7,19,4,16,5,17,6,4,5,17,4,2,3,15,4,16,5,3,2,14,3,1,2,14,3,15,0,12,1,13,2,0,1,13,0,12,10,11,0,12,1,13};

static void wav_hdr(FILE *f, unsigned n)
{
    unsigned b = n * 2, r = 8000, br = 16000, c;
    fwrite("RIFF", 1, 4, f); c = 36 + b; fwrite(&c, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    c = 16; fwrite(&c, 4, 1, f); { short s[2] = { 1, 1 }; fwrite(s, 2, 2, f); }
    fwrite(&r, 4, 1, f); fwrite(&br, 4, 1, f); { short s[2] = { 2, 16 }; fwrite(s, 2, 2, f); }
    fwrite("data", 1, 4, f); fwrite(&b, 4, 1, f);
}

int main(int argc, char **argv)
{
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    int msb = 0, inv = 0, i, n = 0, e1sum = 0, e2sum = 0;
    for (i = 3; i < argc; i++) { if (!strcmp(argv[i], "msb")) msb = 1; if (!strcmp(argv[i], "inv")) inv = 1; }
    unsigned char fb[9];
    mbe_parms cur, prev, prev_e;
    mbe_initMbeParms(&cur, &prev, &prev_e);
    wav_hdr(out, 0);
    while (fread(fb, 1, 9, in) == 9) {
        char fr[4][24], d[49], es[64];
        short pcm[160];
        int e1 = 0, e2 = 0;
        memset(fr, 0, sizeof fr);
        for (i = 0; i < 72; i++) {
            int bit = msb ? (fb[i / 8] >> (7 - i % 8)) & 1 : (fb[i / 8] >> (i % 8)) & 1;
            fr[dW[i]][dX[i]] = (char)(bit ^ inv);
        }
        es[0] = 0;
        mbe_processAmbe3600x2400Frame(pcm, &e1, &e2, es, fr, d, &cur, &prev, &prev_e, 3);
        fwrite(pcm, 2, 160, out);
        if (getenv("PERFRAME")) printf("%d %d\n", e1, e2);
        e1sum += e1; e2sum += e2; n++;
    }
    fseek(out, 0, SEEK_SET); wav_hdr(out, n * 160); fclose(out);
    printf("%d frames, errs %d, errs2 %d (avg %.2f / %.2f per frame)\n", n, e1sum, e2sum, n ? (double)e1sum / n : 0, n ? (double)e2sum / n : 0);
    return 0;
}
