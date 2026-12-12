/* Host test of dmr/vocoder/ambe_xcode.c: TH-D74 ring frames (9 bytes) -> AMBE+2 49-bit frames.
 *   xcode_test frames.bin ambe49.bin [gain]
 * Lost frames (all zero) are skipped. Render with tools/ambe49_dec (old mbelib, as the radio's DMR RX). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ambe_xcode.h"

int main(int argc, char **argv)
{
    FILE *in = fopen(argv[1], "rb"), *fa = fopen(argv[2], "wb");
    unsigned char f9[9];
    unsigned n = 0, nz = 0, nerr = 0;
    xc_init();
    if (argc > 3) xc_set_gain((float)atof(argv[3]));
    while (fread(f9, 1, 9, in) == 9) {
        char d[49];
        int i, z = 1;
        for (i = 0; i < 9; i++) if (f9[i]) z = 0;
        if (z) { nz++; continue; }
        if (xc_frame(f9, d) != XC_VOICE) memset(d, 0, 49);   /* marker: renderer substitutes silence */
        fwrite(d, 1, 49, fa);
        n++;
    }
    fclose(fa);
    { unsigned v, o; xc_stats(&v, &o, &nerr);
      printf("%u frames (%u lost skipped): voice %u, non-voice %u, D-STAR FEC corrections %u\n", n, nz, v, o, nerr); }
    return 0;
}
