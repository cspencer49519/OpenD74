/* Host tool: TH-D74 D-STAR ring frames (9 bytes, as captured by TX_VTAP) -> the decoded MBE model per frame,
 * through dmr/vocoder/ambe_xcode.c in model-only mode (the P25 TX path).
 *   xc_model_dump frames.bin models.bin
 * models.bin records: float w0, int32 L (0 = not a voice frame), int32 Vl[57], float Ml[57]. Lost frames
 * (all zero) are skipped. Build: see dmr/test/Makefile (target xc_model_dump). */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "ambe_xcode.h"

int main(int argc, char **argv)
{
    FILE *in, *out;
    unsigned char f9[9];
    unsigned n = 0, nv = 0;
    if (argc < 3) { fprintf(stderr, "usage: xc_model_dump frames.bin models.bin\n"); return 2; }
    in = fopen(argv[1], "rb"); out = fopen(argv[2], "wb");
    if (!in || !out) { perror("open"); return 1; }
    xc_init();
    xc_set_model_only(1);
    while (fread(f9, 1, 9, in) == 9) {
        struct { float w0; int32_t L; int32_t Vl[57]; float Ml[57]; } r;
        int i, z = 1, k;
        char d[49];
        for (i = 0; i < 9; i++) if (f9[i]) z = 0;
        if (z) continue;
        memset(&r, 0, sizeof r);
        xc_start(f9);
        while ((k = xc_step(d)) == XC_BUSY) ;
        if (k == XC_MODEL) {
            const xc_model_t *m = xc_model();
            r.w0 = m->w0; r.L = m->L;
            for (i = 0; i <= m->L; i++) { r.Vl[i] = m->Vl[i]; r.Ml[i] = m->Ml[i]; }
            nv++;
        }
        fwrite(&r, sizeof r, 1, out);
        n++;
    }
    fclose(out);
    printf("%u frames, %u voice\n", n, nv);
    return 0;
}
