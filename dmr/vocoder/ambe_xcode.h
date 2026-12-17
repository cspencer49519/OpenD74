// SPDX-License-Identifier: GPL-2.0-or-later
/* D-STAR AMBE -> DMR AMBE+2 parameter-domain transcoder (see ambe_xcode.c). Self-contained header:
   does not pull in mbelib-neo (its names clash with the original mbelib used by the DMR RX path). */
#ifndef AMBE_XCODE_H
#define AMBE_XCODE_H

#ifndef XC_DEFAULT_GAIN
/* magnitude scale D-STAR model -> AMBE+2 encoder input. 1.0 = same level: harmonic energy of the decoded AMBE+2 model
   vs the D-STAR model is -0.1..-0.5 dB on recorded key-ups (as TX_P25_GAIN). It was 0.5 until 2026-12-16, which sent
   DMR/YSF/NXDN voice 6 dB low: that match compared two decoders with different PCM output scales. */
#define XC_DEFAULT_GAIN 1.0f
#endif

enum { XC_IDLE = -1, XC_BUSY = 0, XC_VOICE = 1, XC_SILENCE = 2, XC_MODEL = 3 };

/* the decoded D-STAR model (model-only mode: P25 re-quantizes it as IMBE outside the transcoder) */
typedef struct {
    float w0;                       /* radians per sample at 8 kHz */
    int   L;                        /* harmonics 1..L */
    int   Vl[57];
    float Ml[57];
} xc_model_t;

void xc_init(void);
void xc_set_gain(float g);
void xc_stats(unsigned *voice, unsigned *other, unsigned *fec);
int  xc_busy(void);
int  xc_stage(void);                /* stage the next xc_step() runs (1..9), 0 = idle */
/* ring9: 9 bytes as kept in the TH-D74 DV generator ring (bit-reversed, MSB-first on air) */
void xc_start(const unsigned char ring9[9]);
/* one stage per call: XC_BUSY (call again), XC_VOICE (ambe_d[49] filled, mbelib bit order),
   XC_SILENCE (not a voice frame: send DMR silence), XC_IDLE (nothing started) */
int  xc_step(char ambe_d[49]);
/* all stages at once (host tests) */
int  xc_frame(const unsigned char ring9[9], char ambe_d[49]);
/* model-only mode (P25): xc_step() stops after the D-STAR decode and returns XC_MODEL (model in xc_model())
   instead of running the AMBE+2 quantizer; non-voice frames still return XC_SILENCE */
void xc_set_model_only(int on);
const xc_model_t *xc_model(void);
#endif
