// SPDX-License-Identifier: GPL-2.0-or-later
/* D-STAR AMBE -> DMR AMBE+2 parameter-domain transcoder (see ambe_xcode.c). Self-contained header:
   does not pull in mbelib-neo (its names clash with the original mbelib used by the DMR RX path). */
#ifndef AMBE_XCODE_H
#define AMBE_XCODE_H

#ifndef XC_DEFAULT_GAIN
#define XC_DEFAULT_GAIN 0.5f     /* magnitude scale D-STAR model -> AMBE+2 encoder input: level match on host 2026-11-25 */
#endif

enum { XC_IDLE = -1, XC_BUSY = 0, XC_VOICE = 1, XC_SILENCE = 2 };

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
#endif
