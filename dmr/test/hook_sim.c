/* Host simulation of the normal-mode DSP hook:
 *   hook_sim in48k.wav usbout48k.wav speaker48k.wav [band]
 * The input recording is fed as the internal FM-discriminator channel of band
 * B (default) or A (int32 = s16 << 16); the other band gets low-level noise.
 * Writes the USB stream (status packets) and the speaker channel after
 * dmr_txpack (stock AF simulated as the input at a fixed "volume"). */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../vocoder/voc.h"

int16_t *dmr_process(void *ring, int16_t *src);
extern int sim_release;
/* SIM_TXCFG=kind,flco,slot,dst[,CALL]: the ARM's UR-derived TX target (0x80001F80) for simulated DV key-ups */
uint32_t sim_txcfg[8];   /* hook.c (HOST): PTT release seen by the stock DV generator */
void dmr_txpack(void *frame_struct, int pingpong);
void dmr_test_channels(int32_t *a, int32_t *b);
void dmr_txmod_dv_c(void *obj, int16_t *out, void *in);

static void wav_hdr(FILE *f, long n)
{
    uint32_t data = (uint32_t)(n * 2), riff = 36 + data, sr = 48000, br = 96000, s16 = 16;
    uint16_t pcm = 1, ch = 1, ba = 2, bps = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&s16, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&ba, 2, 1, f); fwrite(&bps, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: hook_sim in.wav usb.wav spk.wav [A|B]\n"); return 1; }
    int band = (argc > 4 && argv[4][0] == 'A') ? 0 : 1;
    FILE *in = fopen(argv[1], "rb");
    char id[4]; uint32_t sz;
    fseek(in, 12, SEEK_SET);
    for (;;) {
        if (fread(id, 1, 4, in) != 4 || fread(&sz, 4, 1, in) != 1) return 1;
        if (!memcmp(id, "data", 4)) break;
        fseek(in, sz, SEEK_CUR);
    }
    FILE *usb = fopen(argv[2], "wb"), *spkf = fopen(argv[3], "wb");
    wav_hdr(usb, 0); wav_hdr(spkf, 0);
    static int32_t ch[2][24], spk[24];
    dmr_test_channels(ch[0], ch[1]);
    char fs[64]; memset(fs, 0, sizeof fs); *(int32_t **)(fs + 24) = spk;
    int16_t blk[24], o16[24];
    long n = 0;
    int ring;
    /* SIM_DVTX=start,len[,file]: a DV transmission over blocks [start, start+len) with a fake
       stock D-STAR generator (random bits, 10 samples/bit, +-1000); the modulator input is
       written to file (int16 raw) for comparison with the USB TX dump */
    long dv0 = -1, dvn = 0, nb = 0;
    /* SIM_MIC=file.raw (8 kHz s16): mic for the DV TX, upsampled to 16 kHz floats (+-1) as the TX callback's input */
    static int16_t mic[8000 * 70];
    long nmic = 0, mpos = 0;
    if (getenv("SIM_MIC")) { FILE *mf = fopen(getenv("SIM_MIC"), "rb"); if (mf) { nmic = (long)fread(mic, 2, sizeof mic / 2, mf); fclose(mf); } }
    FILE *dvf = NULL;
    int dvbit = 0, dvph = 0;
    if (getenv("SIM_TXCFG")) {
        unsigned k = 0, fl = 0, sl = 2, d = 0; char call[16] = "";
        sscanf(getenv("SIM_TXCFG"), "%u,%u,%u,%u,%15s", &k, &fl, &sl, &d, call);
        sim_txcfg[0] = 0x54524D44u; sim_txcfg[1] = k | fl << 8 | sl << 16 | (k == 1 && getenv("SIM_TXCC") ? (uint32_t)atoi(getenv("SIM_TXCC")) << 24 | 1u << 28 : 1u << 24); sim_txcfg[2] = d;
        memset(sim_txcfg + 5, ' ', 12); memcpy(sim_txcfg + 5, call, strlen(call) < 12 ? strlen(call) : 12);
        if (getenv("SIM_SRC")) sim_txcfg[3] = (uint32_t)atol(getenv("SIM_SRC"));   /* DMR / NXDN source ID */
        if (getenv("SIM_M17DST")) {   /* M17 (kind 4): destination text after "M17", as the ARM packs it */
            const char *t = getenv("SIM_M17DST");
            sim_txcfg[2] = sim_txcfg[3] = 0;
            for (int i = 0; i < 8 && t[i]; i++) sim_txcfg[2 + i / 4] |= (uint32_t)(uint8_t)t[i] << (8 * (i & 3));
        }
    }
    if (getenv("SIM_DVTX")) {
        char fn[256] = "";
        sscanf(getenv("SIM_DVTX"), "%ld,%ld,%255s", &dv0, &dvn, fn);
        if (fn[0]) dvf = fopen(fn, "wb");
    }
    while (fread(blk, 2, 24, in) == 24) {
        if (nb >= dv0 && nb < dv0 + dvn) {
            sim_release = nb >= dv0 + dvn - (getenv("SIM_REL") ? atol(getenv("SIM_REL")) : 90);
            int16_t tx[24];
            for (int i = 0; i < 24; i++) { if (dvph++ % 10 == 0) dvbit = rand() & 1; tx[i] = dvbit ? 1000 : -1000; }
            if (nmic) {
                float in16[8];
                for (int i = 0; i < 8; i++, mpos++) {      /* 16 kHz: linear interpolation of the 8 kHz file */
                    long j = (mpos / 2) % nmic, j1 = (j + 1) % nmic;
                    in16[i] = ((mpos & 1) ? 0.5f * (mic[j] + mic[j1]) : (float)mic[j]) / 32768.0f;
                }
                dmr_txmod_dv_c(NULL, tx, in16);
            } else dmr_txmod_dv_c(NULL, tx, NULL);
            if (dvf) fwrite(tx, 2, 24, dvf);
        }
        nb++;
        for (int i = 0; i < 24; i++) {
            ch[band][i] = -((int32_t)blk[i] << 16);   /* internal channel is inverted vs Detect */
            {   /* other band: quiet by default; SIM_OTHER=N gives uniform +/-N discriminator noise (open FM squelch) */
                static int other = -1;
                if (other < 0) other = getenv("SIM_OTHER") ? atoi(getenv("SIM_OTHER")) : 200;
                ch[1 - band][i] = ((rand() % (2 * other + 1)) - other) << 16;
            }
            spk[i] = (int32_t)blk[i] * 4000;          /* stock AF at some volume */
        }
        fwrite(dmr_process(&ring, blk), 2, 24, usb);
        dmr_txpack(fs, 0);
        for (int i = 0; i < 24; i++) o16[i] = (int16_t)(spk[i] >> 16);
        fwrite(o16, 2, 24, spkf);
        n += 24;
    }
    wav_hdr(usb, n); wav_hdr(spkf, n); fclose(usb); fclose(spkf);
    if (dvf) fclose(dvf);
    printf("simulated %ld samples on band %c\n", n, band ? 'B' : 'A');
    printf("vocoder: frames in %u, prepared %u, underruns %u, playback starts %u, silent %u\n",
           voc_stats.frames_in, voc_stats.frames_prepared, voc_stats.underruns, voc_stats.starts, voc_stats.frames_silent);
    return 0;
}
