/* Render AMBE+2 49-bit frames (one char per bit, mbelib order) to an 8 kHz WAV with the original mbelib
 * (same decoder as the TH-D74 DMR RX hook).   ambe49_dec frames.bin out.wav
 * An all-zero frame is replaced by the standard DMR silence frame. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "mbelib.h"
static const char sil49[49] = {
    1,1,1,1,1,0,0,0,0,0,0,0, 0,0,0,1,1,0,1,0,1,0,0,1, 1,0,0,1,1,1,1,1,1,0,0, 0,1,1,0,0,1,1,1,0,0,0,0,0,1 };   /* dmr_tx.c */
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
    char d[49], zero[49] = {0};
    mbe_parms c, p, e;
    unsigned n = 0; double ss = 0;
    mbe_initMbeParms(&c, &p, &e);
    wav_hdr(out, 0);
    while (fread(d, 1, 49, in) == 49) {
        short pcm[160]; int e1 = 0, e2 = 0, i; char es[64] = "";
        if (!memcmp(d, zero, 49)) memcpy(d, sil49, 49);
        mbe_processAmbe2450Data(pcm, &e1, &e2, es, d, &c, &p, &e, 3);
        for (i = 0; i < 160; i++) ss += (double)pcm[i] * pcm[i];
        fwrite(pcm, 2, 160, out); n++;
    }
    fseek(out, 0, SEEK_SET); wav_hdr(out, n * 160); fclose(out);
    printf("%u frames, rms %.0f\n", n, n ? sqrt(ss / (n * 160.0)) : 0);
    return 0;
}
