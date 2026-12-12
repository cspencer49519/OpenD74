/*
 * TH-D74 DSP hook body (called from entry.S on a private stack).
 *
 * dmr_process(ring, src): runs the DMR receiver on the 24 USB-feeder samples
 * (band B "Detect" when menu 102 = Detect). Decoded AMBE+2 frames go to the
 * real-time vocoder (voc.c); while voice is active the USB stream carries the
 * decoded audio (48 kHz), otherwise the untouched input. Every 2 s three
 * CRC-protected status packets are inserted (1 bit/sample, +/-12000):
 *   preamble 0x5DA17E36 | type:4 burst:4 frame:4 rsv:4 seq:16 | payload 96 | extra 32 | CRC16
 *   type 1 (DMR_DEBUG_FRAMES only) voice frame bits
 *   type 2: voice syncs, voice bursts, avg cycles/block; extra = max cycles/block
 *   type 3: TSC ticks per 1000 blocks, data syncs, frames from RX
 *   type 4: voc frames_in, frames_prepared, underruns; extra = max decode-stage cycles
 *   type 5: voc errs2_sum, frames_silent, private-stack bytes used; extra = max setup-stage cycles
 *   type 6: MAR194, MAR195, L2CFG; extra = L1DCFG<<16 | L1PCFG
 */
#include <stdint.h>
#include "../dmr_rx.h"
#include "../vocoder/voc.h"

#ifdef HOST
static uint32_t read_tsc(void) { static uint32_t t; return t += 1000; }
static void start_tsc(void) {}
#else
static uint32_t read_tsc(void) { uint32_t v; __asm__ volatile ("mvc .s2 TSCL, %0" : "=b"(v)); return v; }
static void start_tsc(void) { uint32_t z = 0; __asm__ volatile ("mvc .s2 %0, TSCL" : : "b"(z)); }
void *memset(void *d, int c, unsigned n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, unsigned n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
#endif

#define PKT_BITS     208
#define PKT_GAP      16
#define QLEN         16
#define AMP          12000
#define STATUS_EVERY 1000           /* blocks = 0.5 s (stats window) */
#define STACK_WORDS  2048           /* 8 KB private stack */
#define STACK_FILL   0xA5C3F00Du

/* private stack (DDR; see link.ld) */
#ifdef HOST
uint32_t dmr_stack[STACK_WORDS];
#else
uint32_t dmr_stack[STACK_WORDS] __attribute__((section(".ddrbss"), aligned(8)));
#endif

static dmr_rx_t rx;
#ifdef DMR_PROBE
void probe_block(void);
void probe_report(uint32_t *sync0, uint32_t *sync1, uint32_t rms16[6]);
#endif
static int inited;
static uint8_t q[QLEN][PKT_BITS / 8];
static int q_head, q_tail, tx_pos = -1;
static uint16_t seq;
static uint32_t cyc_max, cyc_sum, blocks, tsc_mark;
static int16_t outbuf[24];
static int16_t vocbuf[24];          /* decoded voice of the current block */
static volatile int spk_valid;


typedef void (*txpack_t)(void *frame_struct, int pingpong);
#define ORIG_TXPACK ((txpack_t)0x11815120)

/* Replaces the Swi body's call to the stock TX pack (0x11815120). Frame struct
 * +24 = AXR1 left = speaker AF (int32 x24). +28 (modulator DAC) is never touched. */
/* Volume tracking: the stock speaker channel during DMR reception carries the
 * FM-demodulated DMR "buzz" AFTER the radio's digital volume; the Detect input
 * carries the same signal BEFORE it. sqrt(E_af / E_det) is therefore the
 * radio's current volume gain (incl. mute at volume 0 / squelch), and our
 * decoded voice (int16, Detect-like scale) is multiplied by it. */
#ifndef SPK_TRIM
#define SPK_TRIM 0.7f
#endif
static float e_det_blk, e_af = -1.0f, e_det = -1.0f, spk_gain;
static float fsqrt(float x)
{
    union { float f; uint32_t u; } v;
    float y;
    if (x <= 0) return 0;
    v.f = x; v.u = 0x5F3759DFu - (v.u >> 1); y = v.f;
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return x * y;
}

void dmr_txpack(void *frame_struct, int pingpong)
{
    if (spk_valid) {
        int32_t *ch = *(int32_t **)((char *)frame_struct + 24);
        float ea = 0, g;
        int i;
        for (i = 0; i < 24; i++) { float v = (float)(ch[i] >> 8); ea += v * v; }   /* stock AF, 24-bit units */
        if (e_af < 0) { e_af = ea; e_det = e_det_blk; }
        e_af  += 0.005f * (ea - e_af);
        e_det += 0.005f * (e_det_blk - e_det);
        g = e_det > 1.0f ? fsqrt(e_af / e_det) : 0.0f;                         /* (24-bit units) per int16 unit */
        spk_gain = g;
        g *= 256.0f * SPK_TRIM;                                                  /* -> int32 units */
        for (i = 0; i < 24; i++) {
            float v = (float)vocbuf[i] * g;
            if (v > 2147483000.0f) v = 2147483000.0f;
            if (v < -2147483000.0f) v = -2147483000.0f;
            ch[i] = (int32_t)v;
        }
        spk_valid = 0;
    } else {
        e_af = e_det = -1.0f;                                                    /* re-seed at next voice */
    }
#ifndef HOST
    ORIG_TXPACK(frame_struct, pingpong);
#endif
}

static uint16_t crc16(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFF;
    int i, b;
    for (i = 0; i < n; i++) {
        c ^= (uint16_t)(p[i] << 8);
        for (b = 0; b < 8; b++) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void enqueue(int type, int burst, int frame, const uint8_t payload[12], uint32_t extra)
{
    int nt = (q_tail + 1) % QLEN, i;
    uint8_t *p;
    uint16_t c;
    if (nt == q_head) return;
    p = q[q_tail];
    put32(p, 0x5DA17E36u);
    p[4] = (uint8_t)((type << 4) | (burst & 15));
    p[5] = (uint8_t)((frame & 15) << 4);
    p[6] = (uint8_t)(seq >> 8); p[7] = (uint8_t)seq;
    seq++;
    for (i = 0; i < 12; i++) p[8 + i] = payload[i];
    put32(p + 20, extra);
    c = crc16(p + 4, 20);
    p[24] = (uint8_t)(c >> 8); p[25] = (uint8_t)c;
    q_tail = nt;
}

static void put3(uint8_t pl[12], uint32_t a, uint32_t b, uint32_t c) { put32(pl, a); put32(pl + 4, b); put32(pl + 8, c); }

static void on_voice(void *ctx, char fr[4][24], int burst, int frame)
{
    (void)ctx;
#ifdef DMR_DEBUG_FRAMES
    {
        uint8_t pl[12];
        int i;
        for (i = 0; i < 12; i++) pl[i] = 0;
        for (i = 0; i < 96; i++)
            if (((const char *)fr)[i] & 1) pl[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
        enqueue(1, burst, frame, pl, cyc_max);
    }
#else
    (void)burst; (void)frame;
#endif
    voc_push_frame(fr);
}

static uint32_t stack_used(void)
{
    int i;
    for (i = 0; i < STACK_WORDS && dmr_stack[i] == STACK_FILL; i++) ;
    return (uint32_t)(STACK_WORDS - i) * 4u;
}

int16_t *dmr_process(void *ring, int16_t *src)
{
    uint32_t t0, dt;
    int16_t *out = src;
    int i, active;
    (void)ring;

    if (!inited) {
        /* paint the unused part of our stack (we are running near its top) */
        for (i = 0; i < STACK_WORDS - 256; i++) dmr_stack[i] = STACK_FILL;
        start_tsc();
        voc_tsc = read_tsc;
        voc_init();
        dmr_rx_init(&rx, on_voice, 0, 0);
        inited = 1;
    }
    t0 = read_tsc();
    rx.busy = 0;
    dmr_rx_process(&rx, src, 24);
#ifdef DMR_PROBE
    probe_block();
#endif
    active = voc_block(vocbuf, rx.busy);
    dt = read_tsc() - t0;
    if (dt > cyc_max) cyc_max = dt;
    cyc_sum += dt;
    if (active) {
        float ed = 0;
        for (i = 0; i < 24; i++) { float v = (float)src[i]; ed += v * v; outbuf[i] = vocbuf[i]; }
        e_det_blk = ed;
        spk_valid = 1;
        out = outbuf;
    } else {
        spk_valid = 0;
    }

    if (++blocks % STATUS_EVERY == 0) {
        uint32_t k = blocks / STATUS_EVERY;
        uint8_t pl[12];
        if (k % 4 == 0) {
            put3(pl, rx.n_sync_voice, rx.n_voice_bursts, cyc_sum / STATUS_EVERY);
            enqueue(2, 0, 0, pl, cyc_max);
            put3(pl, t0 - tsc_mark, rx.n_sync_data, rx.n_frames);
            enqueue(3, 0, 0, pl, 0);
            put3(pl, voc_stats.frames_in, voc_stats.frames_prepared, voc_stats.underruns);
            enqueue(4, 0, 0, pl, voc_stats.prep_cycles_max);
            put3(pl, voc_stats.errs2_sum, voc_stats.frames_silent, stack_used());
            enqueue(5, 0, 0, pl, voc_stats.setup_cycles_max);
#ifndef HOST
            /* cache configuration: MAR194 (0xC2xxxxxx), MAR195 (0xC3xxxxxx), L2CFG; extra = L1DCFG<<16 | L1PCFG */
            put3(pl, *(volatile uint32_t *)0x01848308u, *(volatile uint32_t *)0x0184830Cu, *(volatile uint32_t *)0x01840000u);
            enqueue(6, 0, 0, pl, (*(volatile uint32_t *)0x01840040u << 16) | (*(volatile uint32_t *)0x01840020u & 0xFFFFu));
#endif
#ifdef DMR_PROBE
            {   /* type 8: probe syncs ch0, ch1 + rms ch0; type 9: rms ch1..ch3; type 10: rms ch4, ch5 */
                uint32_t s0, s1, r[6];
                probe_report(&s0, &s1, r);
                put3(pl, s0, s1, r[0]); enqueue(8, 0, 0, pl, 0);
                put3(pl, r[1], r[2], r[3]); enqueue(9, 0, 0, pl, 0);
                put3(pl, r[4], r[5], 0); enqueue(10, 0, 0, pl, 0);
            }
#endif
            /* type 7: speaker volume tracking: gain*65536, sqrt(E_af), sqrt(E_det) */
            put3(pl, (uint32_t)(spk_gain * 65536.0f), (uint32_t)fsqrt(e_af > 0 ? e_af : 0), (uint32_t)fsqrt(e_det > 0 ? e_det : 0));
            enqueue(7, 0, 0, pl, 0);
        }
        if (k % 4 == 3) tsc_mark = t0;
        cyc_max = 0; cyc_sum = 0;
    }

    /* packet transmitter: overrides the 24 output samples while sending */
    if (tx_pos >= 0 || q_head != q_tail) {
        if (out != outbuf) for (i = 0; i < 24; i++) outbuf[i] = src[i];
        for (i = 0; i < 24; i++) {
            if (tx_pos < 0) {
                if (q_head == q_tail) continue;
                tx_pos = 0;
            }
            if (tx_pos < PKT_BITS) {
                const uint8_t *p = q[q_head];
                outbuf[i] = (p[tx_pos >> 3] & (0x80 >> (tx_pos & 7))) ? AMP : -AMP;
            } else {
                outbuf[i] = 0;
            }
            if (++tx_pos >= PKT_BITS + PKT_GAP) { tx_pos = -1; q_head = (q_head + 1) % QLEN; }
        }
        out = outbuf;
    }
    return out;
}
