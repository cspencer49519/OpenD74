/* Channel probe (debug): which internal RX channel carries band B's FM
 * discriminator? Runs sync-only DMR receivers on codec channels ch0/ch1 of the
 * RX frame struct (0x118273F0, int32 x24 per channel) and measures RMS of all
 * six channels. Placed in DDR. */
#include <stdint.h>
#include "../dmr_rx.h"

#define RXF ((int32_t **)0x118273F0)

static dmr_rx_t prx[2];
static int pinit;
static float ch_e[6];
static uint32_t ch_n;

void probe_block(void)
{
    int c, i;
    int16_t s16[24];
    if (!pinit) {
        for (c = 0; c < 2; c++) { dmr_rx_init(&prx[c], 0, 0, 0); prx[c].sync_only = 1; }
        pinit = 1;
    }
    for (c = 0; c < 6; c++) {
        const int32_t *p = RXF[c];
        float e = 0;
        if (!p) continue;
        for (i = 0; i < 24; i++) { float v = (float)(p[i] >> 16); e += v * v; if (c < 2) s16[i] = (int16_t)(p[i] >> 16); }
        ch_e[c] += e;
        if (c < 2) dmr_rx_process(&prx[c], s16, 24);
    }
    ch_n += 24;
}

/* fills: syncs (voice+data) for ch0/ch1, rms*16 of ch0..5 (int16 scale); resets the RMS window */
void probe_report(uint32_t *sync0, uint32_t *sync1, uint32_t rms16[6])
{
    int c;
    *sync0 = prx[0].n_sync_voice + prx[0].n_sync_data;
    *sync1 = prx[1].n_sync_voice + prx[1].n_sync_data;
    for (c = 0; c < 6; c++) {
        float m = ch_n ? ch_e[c] / (float)ch_n : 0, y = m, r = 0;
        /* sqrt via Newton (no libm here) */
        if (m > 0) { int k; r = m > 1 ? m : 1; for (k = 0; k < 30; k++) r = 0.5f * (r + y / r); }
        rms16[c] = (uint32_t)(r * 16.0f);
        ch_e[c] = 0;
    }
    ch_n = 0;
}
