/*
 * TH-D74 DSP DMR receiver — normal FM mode, automatic detection, both bands.
 *
 * Entry dmr_process(ring, src) runs once per 0.5 ms block (called via entry.S
 * on a private stack from the USB-feeder call sites, which execute every block
 * in every mode). Inputs are the internal codec channels of the RX frame
 * struct 0x118273F0: ch0 = band A FM discriminator, ch1 = band B (int32 x24).
 *
 *  - one dmr_rx instance per band (B in L2, A in DDR); at most one burst
 *    decode per block across both;
 *  - the vocoder is owned by the band whose (cleanly sliced) voice arrives
 *    first; released 360 ms after its last frame;
 *  - while any band shows DMR syncs (last 360 ms) or voice plays, the speaker
 *    channel carries decoded voice / silence (mutes the DMR buzz), scaled by
 *    the radio's own volume (dmr_txpack: sqrt(E_af/E_det));
 *  - USB audio passes through untouched except for status packets
 *    (DMR_STATUS, default on):
 *   type 2: syncs voice A+B, voice bursts A+B, avg cycles/block; extra = max cycles/block
 *   type 3: TSC ticks per 1000 blocks, data syncs A+B, frames A+B
 *   type 4: voc frames_in, prepared, underruns; extra = max decode-stage cycles
 *   type 5: voc errs2_sum, frames_silent, stack bytes used; extra = max setup-stage cycles
 *   type 7: speaker gain*65536, AF rms, det rms
 *   type 8: band A syncs voice, data, voice bursts; extra = owner+1 | presentA<<4 | presentB<<5
 *   type 9: band B syncs voice, data, voice bursts; extra = flipsA | flipsB<<8 | (polA<0)<<16 | (polB<0)<<17
 *   type 3 extra / type 7 extra: worst YSF decode-stage cycles / 16 (FICH | DCH << 16 / voice | ann_sent << 16)
 *   type 6: YSF syncs A|B<<16, FICH ok A|B<<16, FICH bad A|B<<16; extra = voice frames A+B | flywheel frames A+B <<16
 *   type 1: YSF last source callsign (10 chars) + band + DG-ID; extra = FI | DT<<8 | FN<<16 | (CSD ok count)<<24
 *
 * YSF (System Fusion, V/D mode 2 "DN") runs on the same front end (ysf_rx):
 * extra sync pattern on each band's matched filter, shared vocoder and speaker
 * logic, callsign announcement to the ARM as class 0 / cmd 0x5B.
 */
#ifdef DBG_CLICK   /* debug: speaker gain jumps (open-flag toggles, jumps > 10 %, largest ratio) */
static unsigned dbg_toggles, dbg_jumps; static float dbg_maxratio = 1.0f, dbg_lastg; static int dbg_lastopen = -1;
#endif
#include <stdint.h>
#ifdef HOST
#include <stdio.h>
#include <stdlib.h>
#endif
#include "../dmr_rx.h"
#include "../ysf_rx.h"
#include "../vocoder/voc.h"
#include "../vocoder/agc.h"
#include "../dmr_tx.h"
#include "../ysf_tx.h"
#include "../p25_tx.h"
#include "../vocoder/imbe_enc.h"
#include "../nxdn_rx.h"
#include "../nxdn_tx.h"
#include "../pocsag_rx.h"
#include "../m17_rx.h"
#include "../m17_tx.h"
#include "../p25_rx.h"
#include "../t3.h"
#ifndef NO_M17
#include "../codec2/c2s.h"
#endif

#ifndef DMR_STATUS
#define DMR_STATUS 1
#endif

#ifdef HOST
#define DDRBSS
#define HIRX
#define HISTACK
#define COLD
#define SMALL
static uint32_t read_tsc(void) { static uint32_t t; return t += 1000; }
static void start_tsc(void) {}
static int32_t *host_ch[2];
void dmr_test_channels(int32_t *a, int32_t *b) { host_ch[0] = a; host_ch[1] = b; }
#define CHAN(b) (host_ch[b])
#else
#define DDRBSS __attribute__((section(".ddrbss")))
#define HIRX   __attribute__((section(".hirx")))     /* DDR above the image window, not loaded: zeroed by its init */
#define HISTACK __attribute__((section(".histack"), aligned(8)))   /* link.ld HIFREE: not loaded, not zeroed */
#define COLD   __attribute__((section(".ddrtext"), noinline))
#define SMALL  __attribute__((optimize("Os")))   /* rarely-run code: size over speed (DDR is full) */
static uint32_t read_tsc(void) { uint32_t v; __asm__ volatile ("mvc .s2 TSCL, %0" : "=b"(v)); return v; }
static void start_tsc(void) { uint32_t z = 0; __asm__ volatile ("mvc .s2 %0, TSCL" : : "b"(z)); }
COLD void *memset(void *d, int c, unsigned n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
COLD void *memcpy(void *d, const void *s, unsigned n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
COLD int memcmp(const void *a, const void *b, unsigned n)
{
    const unsigned char *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p - *q;
    return 0;
}
#define CHAN(b) (((int32_t **)0x118273F0)[b])
#endif

#define PKT_BITS     208
#define PKT_GAP      16
#define QLEN         24
#define AMP          12000
#define STATUS_EVERY 1000          /* blocks = 0.5 s */
#define STACK_WORDS  4096                /* 16 KB: transcoder warm-up runs here too */
#define STACK_FILL   0xA5C3F00Du
#define HOLD_BLOCKS  720           /* 360 ms */
#ifndef SPK_TRIM
#define SPK_TRIM     0.7f
#endif
/* SPK_INJECT: our decoded voice goes into the stock mixer's band AF input (entry.S af_gate_a / af_gate_b,
   research/mixer_inject.md), as D-STAR voice does: the stock applies balance, volume and beeps and mixes in the other
   band. 0: the older way, spk_override writes over the finished speaker output (the other band is lost). The host
   build (hook_sim) keeps the older way: it has no stock mixer. */
#ifndef SPK_INJECT
#ifdef HOST
#define SPK_INJECT 0
#else
#define SPK_INJECT 1
#endif
#endif
#if SPK_INJECT
COLD static void inj_update(int gband);
#endif
/* On air the decoded voice is scaled to the stock AF; these keep that loudness near what it was before 2026-12-17, when
   the decoder's level was corrected and lowered (voc.c OUT_GAIN, the 0.5 log2(L) term in ambe3600x2450.c): AMBE+2 was
   26 dB hotter (with clipping, 3 dB given up for clean peaks), IMBE 7 / 2. Codec2 (M17) is unchanged. */
#ifndef SPK_AMBE
#define SPK_AMBE 14.0f
#endif
#define C2_LVL 4.0f                /* Codec2 (M17): its decoder output is 4x lower than before (codec2/c2s.c C2S_OUT_GAIN
                                      0.5 instead of 2, against clipping): the speaker scale makes up for it */
#define C2_AGC_DB 10.88f           /* 20 log10(SPK_AMBE / C2_LVL): how much hotter Codec2's output stays than AMBE+2's
                                      for the same speaker level, so the AGC target follows (agc_offset) */
#define SPK_IMBE 3.5f
#ifndef BURST_OK_ERR
#define BURST_OK_ERR 0.30f         /* max mean squared slicing error for a voice burst to claim the vocoder */
#endif

uint32_t dmr_stack[STACK_WORDS] HISTACK
#ifndef HOST
    __attribute__((aligned(8)))
#endif
    ;

static dmr_rx_t rxB HIRX;          /* DDR (measured: same speed as L2; L2 now hosts vocoder hot code), above the */
static dmr_rx_t rxA HIRX;          /* image window (link.ld HIRX): dmr_rx_init() zeroes them */
static dmr_rx_t *const rxs[2] = { &rxA, &rxB };
/* downlink slot timing per band (TSC of the last TS2 burst's sync end, TSC of the last BS sync with a good TACT) */
#define TSC_PER_SAMPLE 5800.19f           /* 139204600 ticks per 1000 blocks of 24 samples */
#define TSC_PER_SYM    58001.9f
#define TSC_PER_60MS   16704547u           /* 288 symbols */
static uint32_t dl_ts2_tsc[2] DDRBSS, dl_last_tsc[2] DDRBSS, dl_last_ms[2] DDRBSS;
COLD static uint32_t now_ms(void);
/* milliseconds since boot from the TSC (called every block by the RX and TX hooks; TSCL wraps after 15 s) */
static uint32_t clk_tsc DDRBSS, clk_acc DDRBSS, clk_ms DDRBSS;
#ifdef DBG_PERIOD
static void dbg_period(uint32_t t0);
#endif
#ifdef DBG_DMA
static uint32_t dbg_blk_t0;
#endif
COLD static void spk_prefill_tick(void);
COLD static uint32_t now_ms(void)
{
    uint32_t t = read_tsc();
    spk_prefill_tick();
#ifdef DBG_DMA
    dbg_blk_t0 = t;
#endif
#ifdef DBG_PERIOD
    dbg_period(t);        /* here, not in dmr_process: any code there grows L2 (full) */
#endif
    clk_acc += t - clk_tsc; clk_tsc = t;
    clk_ms += clk_acc / 278400u; clk_acc %= 278400u;
    return clk_ms;
}
static int      dl_ok[2] DDRBSS;
/* our own last DMR transmission: the downlink-equivalent TS2 reference it was sent against (kept within 1 s of
   the TSC so it survives TSCL wraps) and the ms of its last block. A hotspot we activated keeps that phase */
static uint32_t own_ts2_tsc DDRBSS, own_end_ms DDRBSS;
static int      own_ok DDRBSS;
#ifdef TX_WAKE_SWEEP
static uint32_t wk_cal_n DDRBSS;
#endif
#ifdef TX_B_SWEEP
static uint32_t b_cal_n DDRBSS;
#endif
#ifdef TX_DL_SWEEP
static uint32_t dl_cal_n DDRBSS;                 /* calibration: downlink-phased key-up n uses (n % 8) x TX_DL_SWEEP symbols */
#endif

static ysf_rx_t ysfA HIRX, ysfB HIRX;     /* link.ld HIRX: zeroed by their init in init_all */
static ysf_rx_t *const ysfs[2] = { &ysfA, &ysfB };

/* NXDN48 (2400 sym/s): own light front end per band (12 kHz matched filter), see nxdn_rx.h */
static nxdn_rx_t nxA HIRX, nxB HIRX;     /* link.ld HIRX: zeroed by their init in init_all */
static nxdn_rx_t *const nxs[2] = { &nxA, &nxB };

/* M17 per band on the 4800 sym/s front end (third extra sync pattern); Codec2 voice through the staged decoder */
static m17_rx_t m17A HIRX, m17B HIRX;     /* link.ld HIRX: zeroed by their init in init_all */
static m17_rx_t *const m17s[2] = { &m17A, &m17B };

/* P25 Phase 1 per band on the 4800 sym/s front end (third extra sync pattern); IMBE voice through the vocoder */
static p25_rx_t p25A HIRX, p25B HIRX;     /* link.ld HIRX: zeroed by their init in init_all */
static p25_rx_t *const p25s[2] = { &p25A, &p25B };
static int aux_ysf = -1, aux_m17 = -1;     /* front-end extra-pattern slots (p25s[b]->aux for P25) */
#ifndef NO_M17
static c2s_t *c2d;
#endif
static int c2_mode;                       /* speaker fed from Codec2 (M17 call) instead of the AMBE vocoder */
static uint32_t c2_cyc_max[10], c2_cyc_sum, c2_cyc_n;  /* Codec2 stage cost: worst per stage kind (c2s.h), mean */
static uint32_t c2_last_block;
/* lost-frame concealment: when the next M17 frame is overdue, the last good Codec2 frame again, at
   most C2_REPEAT frames (60 ms), then silence; never after the stream's end frame */
#define C2_REPEAT 3
static uint8_t c2_prev[8];
static int c2_rep = C2_REPEAT;

COLD static int m17_band(int b, int may_decode)          /* per block: symbol collection + one decode stage */
{
    m17_rx_block(m17s[b]);
    return may_decode && m17_rx_service(m17s[b]);
}

/* POCSAG pager receiver per band; completed pages are queued and sent to the ARM in 16-byte chunks (cmd 0x5E) */
static pocsag_rx_t pgA HIRX, pgB HIRX;     /* link.ld HIRX: zeroed by their init in init_all */
static pocsag_rx_t *const pgs[2] = { &pgA, &pgB };
#define PGQ 4
static struct { pocsag_msg_t m; int band; } pgq[PGQ] DDRBSS;
static int pgq_head, pgq_tail, pg_chunk;
static uint32_t pg_pages, pg_dropped, pg_chunks;
/* debug control word in shared RAM (written with thd74dbg poke): {magic "CTRL", flags};
   bit 0 = NXDN RX off, bit 1 = POCSAG RX off */
#define DBGCTL_ADDR 0x80001FA0u
static int nxdn_on = 1, pocsag_on = 1, m17_on = 1;
/* M17 TX mic source (0 = the TX callback's input, 1 = 0x11827370, 2 = 0x11827390) and gain code (0 = x32768, else
   x32768 * 2^((v - 8) / 2)): debug control word bits 8-9 (0 = default source 1, 1 -> 0, 2 -> 2) and 12-15 */
static int mic_src = 1, mic_gain_code, m17_npre_ovr, m17_nlsf_ovr, m17_nlead_ovr;   /* + M17 preamble frames: bits
                                          16-20, LSF frames: bits 21-25, silent lead-in frames: bits 26-30 (0 = default,
                                          31 = none) */
COLD SMALL static void dbgctl_read(void)
{
#ifndef HOST
    volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint32_t *m = (const volatile uint32_t *)DBGCTL_ADDR;
    int w;
    *l1dibar = DBGCTL_ADDR; *l1diwc = 2;
    for (w = 0; w < 10000 && *l1diwc; w++) ;
    nxdn_on = !(m[0] == 0x4C525443u && (m[1] & 1));
    pocsag_on = !(m[0] == 0x4C525443u && (m[1] & 2));
    m17_on = !(m[0] == 0x4C525443u && (m[1] & 4));
    {
        int v = m[0] == 0x4C525443u ? (int)((m[1] >> 8) & 3) : 0;
        mic_src = v == 0 ? 1 : v == 1 ? 0 : 2;
        mic_gain_code = m[0] == 0x4C525443u ? (int)((m[1] >> 12) & 15) : 0;
        m17_npre_ovr = m[0] == 0x4C525443u ? (int)((m[1] >> 16) & 31) : 0;
        m17_nlsf_ovr = m[0] == 0x4C525443u ? (int)((m[1] >> 21) & 31) : 0;
        m17_nlead_ovr = m[0] == 0x4C525443u ? (int)((m[1] >> 26) & 31) : 0;
    }
#endif
}

/* Per-band receive mode, published by the ARM at RXCFG_ADDR = {magic "RXMD", mode A, mode B} (user's rule,
   2026-12-11: a channel monitors only what it is set for). Band A in DV: from the UR field; FM / analog channels:
   from the memory name prefix ("DMR", "YSF", "NXDN", "M17", "P25"), else FM + pager. No block (older ARM) = RXM_AUTO. */
#define RXCFG_ADDR  0x80001FC0u
#define RXCFG_MAGIC 0x444D5852u           /* "RXMD" */
/* speech AGC on our decoded voice (menu 650 "Voice AGC"): RXCFG[3] bit 7 from the ARM; older ARM firmware: off */
static int agc_on;
static uint32_t rx_tg[2];                  /* DMR RX talkgroup filter per band (RXCFG), 0 = all calls */
static int rx_ts[2];                       /* DMR RX timeslot filter per band (RXCFG): 1, 2; 0 = both */
enum { RXM_AUTO = 0, RXM_DMR, RXM_YSF, RXM_NXDN, RXM_M17, RXM_DSTAR, RXM_FM, RXM_P25, RXM_N };
#define RXM_DIGITAL(m) (((m) >= RXM_DMR && (m) <= RXM_M17) || (m) == RXM_P25)   /* our decoders own the audio */
static uint8_t rxm[2];                    /* current mode per band */
static volatile int dstar_ok[2] = { 1, 1 };   /* stock D-STAR decoder may run on band A / B (read by dstar_dec_a) */
static uint32_t n_dstar_run, n_dstar_skip, n_rxm_change;
uint32_t dstar_frames[2], dstar_cyc_max[2];
extern volatile int term_call;            /* MMDVM terminal playback on band A (hs_tick / term_dec, below) */
COLD int term_dec(void *st, void *out);   /* debug (peek): voice frames out, worst decoder call (cycles) per band */
extern volatile int hot_mode;             /* MMDVM hotspot: band A RF D-STAR to and from the host (hs_tick, below) */
extern volatile int hot_tap;              /* hotspot RX tap on band A (hot_mode unless HS[61] bit 0, debug) */
COLD void hr_voice(const int16_t *s);     /* hotspot RX taps (below) */
COLD void hr_sd(int fr, uint32_t w, int d3);
COLD void hr_event(int ev, const uint8_t *h);
COLD int hot_dec(void *st, void *out, void *p28, void *p32, void *tmp);
extern volatile int trm_busy;             /* MMDVM terminal, our modes: a host-frame decode stage ran this block */
extern uint8_t trm_on, trm_kind;          /* host call of our modes playing on band A / its MMDVM command */
COLD void trm_tick(void);
COLD void trm_pcm_put(void);
#define WANT_DMR(b)  (rxm[b] == RXM_AUTO || rxm[b] == RXM_DMR)
#define WANT_YSF(b)  (rxm[b] == RXM_AUTO || rxm[b] == RXM_YSF)
#define WANT_NXDN(b) (rxm[b] == RXM_AUTO || rxm[b] == RXM_NXDN)
#define WANT_M17(b)  (rxm[b] == RXM_AUTO || rxm[b] == RXM_M17)
#define WANT_PG(b)   (rxm[b] == RXM_AUTO || rxm[b] == RXM_FM)
#define WANT_P25(b)  (rxm[b] == RXM_AUTO || rxm[b] == RXM_P25)
#define WANT_FE(b)   (WANT_DMR(b) || WANT_YSF(b) || WANT_M17(b) || WANT_P25(b))   /* the shared 4800 sym/s front end */
COLD static void band_restart(int b);
COLD static void walk_tick(void);                /* walk the repeater (below) */
COLD static void hs_tick(void);                  /* MMDVM terminal: host D-STAR frames (below) */
COLD static void term_tx_tap(int dv);             /* MMDVM terminal: our D-STAR TX frames -> host (below) */
#define FOFS_ADDR  0x80001FD0u
#define FOFS_MAGIC 0x53464F46u
/* Received DMR downlink's carrier offset, for the ARM's automatic digital TX trim (dmr/arm/trim.c).
   The sync fits' offset alone is dominated by the discriminator's own DC (about -4600 Hz on the test radio), so a
   baseline of that DC is kept from idle noise (no checked CACH for 256 blocks, matched-filter spread in the noise
   range), and the published offset is (sync-fit mean - baseline). Calibration (12/2026): downlink -4196, noise
   baseline -4604 -> +408 Hz; HackRF says ~+506.
   layout (8 words): [0] magic, [1] downlink offset Hz (published only with an established baseline), [2] band,
   [3] sequence, [4] baseline Hz, [5] last idle spread Hz | noise spread Hz << 16, [6] band | baseline samples << 8,
   [7] fit gain x 1000. Sync fits: >= 16 with a parity-checked CACH; 1 symbol unit = 648 Hz (DMR +-1944 Hz outer) */
#define FOFS_BASE_MIN 64                                /* idle samples (8/s) before the baseline is trusted */
#define FOFS_G_NOM    437.0f                            /* fit gain on the test radio (stable +-0.3%) */
static uint32_t fofs_seq, fofs_prev_n[2], fofs_base_n[2], fofs_last_t[2], fofs_rst_t[2], fofs_rej[2];
static float fofs_base[2], fofs_nsd[2];                 /* noise mean and spread, matched-filter units */
COLD static void fofs_wb(void)
{
#ifndef HOST
    volatile uint32_t *l1dwbar = (volatile uint32_t *)0x01844040u, *l1dwwc = (volatile uint32_t *)0x01844044u;
    int w;
    *l1dwbar = FOFS_ADDR; *l1dwwc = 8;                  /* write the 32 B back to shared RAM */
    for (w = 0; w < 10000 && *l1dwwc; w++) ;
#endif
}
static inline __attribute__((always_inline)) float fsqrt(float x);
COLD static int32_t f2i(float v) { return (int32_t)(v < 0 ? v - 0.5f : v + 0.5f); }
COLD static void fofs_publish(void)                 /* (Os and O2: internal compiler error) */
{
    int b;
    for (b = 0; b < 2; b++) {
        dmr_rx_t *r = rxs[b];
#ifdef HOST
        static uint32_t host_fofs[8];               /* the simulator has no shared RAM */
        volatile uint32_t *m = host_fofs;
#else
        volatile uint32_t *m = (volatile uint32_t *)FOFS_ADDR;
#endif
        float k = 648.0f / (r->fofs_g > 0 ? r->fofs_g : FOFS_G_NOM);
        if (r->fofs_n && r->fofs_n < 16 && r->fofs_n == fofs_prev_n[b]) {
            r->fofs_sum = 0; r->fofs_n = 0;             /* a call's last few fits, no more coming: drop them */
        }
        fofs_prev_n[b] = r->fofs_n;
        if (r->fofs_n >= 16) {
            float sym = r->fofs_sum / (float)r->fofs_n;  /* symbol units (1 = 648 Hz) */
            r->fofs_sum = 0; r->fofs_n = 0;
            if (fofs_base_n[b] < FOFS_BASE_MIN || r->fofs_g <= 0) continue;
            m[1] = (uint32_t)f2i((sym - fofs_base[b] / r->fofs_g) * 648.0f);
            m[2] = (uint32_t)b; m[3] = ++fofs_seq;
            m[4] = (uint32_t)f2i(fofs_base[b] * k); m[7] = (uint32_t)f2i(r->fofs_g * 1000.0f);
            m[0] = FOFS_MAGIC;
            fofs_wb();
        } else if (r->fofs_n == 0 && WANT_FE(b)) {
            /* idle: matched-filter mean / spread over the last 240 samples; noise-like spread only (an FM or
               D-STAR signal is narrower, and would pull the mean to its own carrier) */
            float sm = 0, q = 0, mean, sd;
            uint32_t nb = fofs_base_n[b];
            int i;
            /* fresh samples only: 240 new since the last look (a squelched band stops) and 512 past a restart
               (zeroed input history) */
            if (r->t - fofs_last_t[b] < 240u || r->t - fofs_rst_t[b] < 512u) continue;
            fofs_last_t[b] = r->t;
            for (i = 0; i < 240; i++) { float y = DMR_YAT(r, r->t - 1u - (uint32_t)i); sm += y; q += y * y; }
            mean = sm / 240.0f; sd = q / 240.0f - mean * mean; sd = sd > 0 ? fsqrt(sd) : 0;
            if (sd <= 0) continue;
            if ((nb >= 16 && (sd < 0.65f * fofs_nsd[b] || sd > 1.5f * fofs_nsd[b]))
                || (nb >= FOFS_BASE_MIN && (mean - fofs_base[b] > 1.2f * fofs_nsd[b] || fofs_base[b] - mean > 1.2f * fofs_nsd[b]))) {
                if (++fofs_rej[b] >= 48) { fofs_base_n[b] = 0; fofs_rej[b] = 0; }   /* lost: learn again */
                continue;
            }
            fofs_rej[b] = 0;
            nb = nb < 256 ? nb + 1 : 256;               /* running mean, then an EMA over ~256 samples (~30 s) */
            fofs_base[b] += (mean - fofs_base[b]) / (float)nb;
            fofs_nsd[b] += (sd - fofs_nsd[b]) / (float)(nb < 64 ? nb : 64);
            fofs_base_n[b] = nb;
            m[4] = (uint32_t)f2i(fofs_base[b] * k);
            m[5] = ((uint32_t)f2i(sd * k) & 0xFFFFu) | ((uint32_t)f2i(fofs_nsd[b] * k) << 16);
            m[6] = (uint32_t)b | (nb << 8);
            m[0] = FOFS_MAGIC;
            fofs_wb();
        }
    }
}

/* menu 997 = DMR Simplex: a simplex hotspot may send MS syncs or BS syncs. Look for each in turn (384 ms, longer than
   a voice superframe) and stay on the one that hits until 1 s without a sync. Otherwise BS only. */
COLD SMALL static void sync_select(int simplex)
{
    static int ms, idle;
    static uint32_t seen;
    uint32_t n = rxA.n_sync_voice + rxA.n_sync_data + rxB.n_sync_voice + rxB.n_sync_data;
    int want = ms;
    if (n != seen) { seen = n; idle = -5; }
    if (!simplex) want = 0;
    else if (++idle >= 3) { idle = 0; want = !ms; }
    if (want != ms) dmr_rx_ms_sync(ms = want);
}

/* DMR Tier III (t3.c): a band whose channel is marked Tier III (RXCFG mode bit 5) decodes the TSCC's CSBKs on TS1
   and runs the MS state machine; t3_tick (every block) keeps it going. Debug ring t3_log (peek by symbol): the last
   64 good downlink CSBKs {ms, band | lcn << 4, 12 octets incl. CRC}, t3_log_n counts them */
static int t3_want[2], t3_on[2], t3_priv[2];      /* t3_priv: the channel's target is an ID (private call) */
static uint32_t t3_tg[2];
t3_ms_t t3m[2] DDRBSS;
typedef struct { uint32_t ms; uint8_t where, pad[3]; uint8_t b[12]; } t3_rec_t;
t3_rec_t t3_log[64] DDRBSS;
volatile uint32_t t3_log_n DDRBSS;
COLD static uint32_t now_ms(void);
COLD static int ts_of(int band, uint32_t t);
COLD static void on_csbk(void *ctx, int dt, const uint8_t b[12]);
COLD static void t3_heard(uint32_t ms);

#ifdef HOST
extern uint32_t sim_txcfg[8];
#endif
COLD SMALL static void rxmode_read(void)
{
    uint8_t nm[2];
    int b;
#ifndef HOST
    volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint32_t *m = (const volatile uint32_t *)RXCFG_ADDR;
    int w;
    *l1dibar = RXCFG_ADDR - 64u; *l1diwc = 20;     /* and the TX target block before it (menu 997 in its mode word) */
    for (w = 0; w < 10000 && *l1diwc; w++) ;
    sync_select(m[-16] == 0x54524D44u && m[-15] >> 31);
    for (b = 0; b < 2; b++) {                 /* [1], [2]: band mode (bits 0-4) | Tier III (bit 5) | DMR filter timeslot << 6
                                                 (0: both) | filter TG << 8 (0: all calls; Tier III: the channel's TG) */
        nm[b] = m[0] == RXCFG_MAGIC && (m[1 + b] & 0x1Fu) < RXM_N ? (uint8_t)(m[1 + b] & 0x1Fu) : RXM_AUTO;
        rx_tg[b] = m[0] == RXCFG_MAGIC ? m[1 + b] >> 8 : 0;
        rx_ts[b] = m[0] == RXCFG_MAGIC ? (int)(m[1 + b] >> 6 & 3u) : 0;
        t3_want[b] = m[0] == RXCFG_MAGIC && (m[1 + b] & 0x20u) && nm[b] == RXM_DMR;
        if (t3_want[b]) {                                                     /* TS1 is the TSCC; the site grants */
            t3_tg[b] = rx_tg[b]; t3_priv[b] = (int)(m[1 + b] >> 6 & 1u); rx_tg[b] = 0; rx_ts[b] = 2;
        }
    }
    {   /* [3]: DMR colour code per band (0xCC01 << 16 | B << 8 | A); older ARM firmware: none, any is received */
        uint32_t c = m[0] == RXCFG_MAGIC ? m[3] : 0;
        for (b = 0; b < 2; b++) rxs[b]->cc_want = c >> 16 == 0xCC01u ? (int)(c >> (8 * b) & 15u) : -1;
        agc_on = c >> 16 == 0xCC01u && (c >> 7 & 1u);
        if (agc_on) agc_level((int)(c >> 12 & 3u));         /* 0 Low, 1 Normal, 2 High */
    }
#else
    {
        const char *e = getenv("SIM_RXM");    /* "A,B" */
        int a = 0, c = 0;
        sync_select((int)(sim_txcfg[1] >> 31));
        if (e) sscanf(e, "%d,%d", &a, &c);
        for (b = 0; b < 2; b++) rxs[b]->cc_want = getenv("SIM_CC") ? atoi(getenv("SIM_CC")) : -1;
        for (b = 0; b < 2; b++) rx_tg[b] = getenv("SIM_TG") ? (uint32_t)atoi(getenv("SIM_TG")) : 0;
        for (b = 0; b < 2; b++) rx_ts[b] = getenv("SIM_TS") ? atoi(getenv("SIM_TS")) : 0;
        agc_on = getenv("SIM_AGC") && atoi(getenv("SIM_AGC"));
        if (agc_on) agc_level(atoi(getenv("SIM_AGC")) - 1);  /* SIM_AGC 1 Low, 2 Normal, 3 High */
        nm[0] = (uint8_t)(a >= 0 && a < RXM_N ? a : 0); nm[1] = (uint8_t)(c >= 0 && c < RXM_N ? c : 0);
        for (b = 0; b < 2; b++) {
            t3_want[b] = getenv("SIM_T3") && nm[b] == RXM_DMR;
            if (t3_want[b]) { t3_tg[b] = (uint32_t)atoi(getenv("SIM_T3")); rx_tg[b] = 0; rx_ts[b] = 2; }
        }
    }
#endif
    for (b = 0; b < 2; b++)
        if (nm[b] != rxm[b] && !(b == 0 && trm_on)) { rxm[b] = nm[b]; band_restart(b); n_rxm_change++; }
    for (b = 0; b < 2; b++) dstar_ok[b] = !RXM_DIGITAL(rxm[b]);   /* band on a DMR/YSF/NXDN/M17/P25 channel: no D-STAR */
    fofs_publish();
}

static int inited, owner = -1;
static uint32_t blocks, last_frame[2], last_sync[2], nsync_seen[2];
static int burst_ok[2];
/* last verified Link Control per band */
static uint32_t lc_src[2], lc_dst[2], lc_info[2], lc_count[2], lc_block[2];
/* caller-ID announcement to the ARM (DSP->ARM mailbox, class 0, cmd 0x5A) */
static int ann_pending;
static uint8_t ann_payload[16], ann_cmd = 0x5A, ann_len = 12;
static char ann_call[10];
static uint32_t ann_src, ann_dst, ann_last_block, ann_sent, ann_busy, ann_tick;
static int ann_band;
static uint8_t ann_phase;
#define ANN_REPEAT 3000            /* re-announce every 1.5 s while the call is present (display alternates TG / ID) */
static uint8_t ipc_seq_seen;
static uint32_t ipc_quiet;
#define ANN_NEW_CALL_GAP 4000      /* 2 s without LC = new call -> announce again */
#define ANN_END_GAP 2000           /* 1 s without voice or caller-ID data = call ended -> cmd 0x5C */
static int ann_shown;              /* a call announcement reached the ARM and has not been ended */
#define ANN_FORCE 200              /* pending > 100 ms without a quiet stock-IPC gap: send when the mailbox is free */
static uint32_t ann_free_block, ipc_changes;
static int16_t s16[2][24], vocbuf[24], outbuf[24];
static float e_band[2];
static int idle_run[2], skipping[2];

/* band with an M17 call in progress (vocoder owner first), -1 if none: while it lasts, only that band's M17
   decoder and the Codec2 decoder get decode stages (one heavy stage per DSP block in total) and the NXDN front
   ends (own 12 kHz filter, ~14k cycles per block) pause. Both bands keep their 4800 sym/s front ends (DMR / YSF
   / M17 detection) and POCSAG running. */
static int i_m17, m17b_prev = -1;
static uint32_t m17_changes;              /* m17_call_band() transitions (debug) */
COLD static int m17_call_band(void)
{
    int b;
    if (!m17_on) return -1;
    for (i_m17 = 0; i_m17 < 2; i_m17++) {
        b = i_m17 == 0 ? (owner >= 0 ? owner : 0) : (owner >= 0 ? 1 - owner : 1);
        /* in a call and a frame decoded within the last 4 frames (160 ms): a lost end cannot hold the other band */
        if (m17s[b]->in_call && (uint32_t)(rxs[b]->t - m17s[b]->last_ok_t) < 4u * 1920u) return b;
    }
    return -1;
}

COLD static int m17_tx_hold(void);         /* TX section */
COLD static void m17_tx_status(void);
COLD static int m17_call_update(void)
{
    int b, k;
    trm_tick();                                       /* MMDVM terminal: host frames of our modes (below) */
    b = m17_call_band();
    /* DMR sync detection off on a band carrying an M17 call or YSF (good FICH within 200 ms): false DMR syncs on
       their continuous frames trip the DMR auto-polarity check (same-sign syncs 60 ms apart), which inverts the
       band's input and loses the M17 / YSF stream mid-call (seen on the radio 2026-12-11) */
    for (k = 0; k < 2; k++) {
        int off = k == b || (ysfs[k]->n_fich_ok && (uint32_t)(rxs[k]->t - ysfs[k]->last_ok_t) < 9600u) || !WANT_DMR(k);
        if (off && !rxs[k]->dmr_off) rxs[k]->trk = 0;
        rxs[k]->dmr_off = off;
    }
    if (m17b_prev >= 0 && b < 0) {                    /* M17 call over: the paused front ends start afresh */
        nxdn_rx_restart(nxs[0]); nxdn_rx_restart(nxs[1]);
    }
    if (b != m17b_prev) m17_changes++;
    m17b_prev = b;
    return b;
}

/* restart all receivers of a band (after idle skipping) */
COLD SMALL static void band_restart(int b)
{
    dmr_rx_t *r = rxs[b];
    dmr_rx_restart(r); ysf_rx_restart(ysfs[b]); m17_rx_restart(m17s[b]); nxdn_rx_restart(nxs[b]);
    p25_rx_restart(p25s[b]);
    pocsag_rx_restart(pgs[b]); skipping[b] = 0; fofs_rst_t[b] = r->t;
    /* correlate only the sync patterns this channel wants (each costs ~24 MACs per sample) */
    if (aux_ysf >= 0) r->aux_on[aux_ysf] = (uint8_t)WANT_YSF(b);
    if (aux_m17 >= 0) r->aux_on[aux_m17] = (uint8_t)WANT_M17(b);
    if (p25s[b]->aux >= 0) r->aux_on[p25s[b]->aux] = (uint8_t)WANT_P25(b);
}

/* good syncs / headers seen on a band, all modes (presence detection) */
COLD static uint32_t band_syncs(int b)
{
    const dmr_rx_t *r = rxs[b];
    return r->n_sync_voice + r->n_sync_data + ysfs[b]->n_fich_ok + nxs[b]->n_sacch_ok + m17s[b]->n_lich_ok + m17s[b]->n_lsf_ok
         + p25s[b]->n_nid_ok;
}

static int nxdn_band(int b, int may_decode)        /* NXDN front end + one decode stage; 1 = a stage ran */
{
    nxdn_rx_process(nxs[b], s16[b], 24);
    return may_decode && nxdn_rx_service(nxs[b]);
}
static uint32_t n_skipped[2];
#define IDLE_VAR    50.0f      /* squelched/off band: constant DC +/-2 LSB (var ~1) */
#define IDLE_BLOCKS 100        /* 50 ms of flat input before skipping (POCSAG 512 bit/s holds one level for > 10 ms) */

/* speaker */
static volatile int spk_valid;
/* stock audio muted: a band on a DMR/YSF/NXDN/M17-only channel has signal that we are not voicing (its stock
   audio is the raw digital signal: DV "FM auto detect", or FM demod of a DMR/M17 carrier), and no FM/D-STAR
   channel is receiving at the same time (the speaker is one mix of both bands) */
static volatile int spk_mute;
static uint32_t n_mute_on;
static float e_det_blk, e_af = -1.0f, e_det = -1.0f, spk_gain;
static int spk_band;                       /* the band whose voice plays (its detector energy is e_det_blk) */
static float voc_lvl = 1.0f;                     /* on-air speaker scale of the codec playing (spk_override) */

/* DMR TX (dmr_txmod, FM-mode modulator hook): per transmission stats for the status packets */
static uint32_t tx_rel, tx_after, tx_rel_back;
static uint32_t tx_al_mode DDRBSS, tx_al_age DDRBSS, tx_al_n DDRBSS, tx_al_blk DDRBSS;   /* key-up alignment: 0 wake, 1 downlink | dl calib index << 8 | pre syms << 16 */
static uint32_t tx_al_pre DDRBSS;
#ifdef TX_FINDUR
static uint32_t ur_r = 3, ur_a, ur_n, ur_hit[9];
#endif
#ifdef DMR_XCODE
/* transcoder stats; cycles per xc_step() call indexed 1 + its step (1 D-STAR decode, 2..9 AMBE+2 search phases), 4 and 5
   also P25's IMBE stages (P25 runs the decode step only) */
static uint32_t xq_under, xq_drop, xq_frames, xc_cyc_max[10], xc_skip, xc_cyc_sum[10], xc_cyc_n[10];
#endif          /* PTT release block; units | bursts << 16 started after it */
static uint32_t tx_n, tx_blocks, tx_peak, tx_bursts, tx_amp_used, tx_gs, tx_clamped, tx_lim, tx_dmr_peak;
static int tx_setting = -1, tx_dv, tx_pol, tx_dc;

/* status packets */
static uint8_t q[QLEN][PKT_BITS / 8] DDRBSS;
static int q_head, q_tail, tx_pos = -1;
/* enqueue3 only fills packets (q_tail..q_fill); crc_pump seals one per block and moves q_tail. A status batch queues
   ~48 packets in one block, and their CRCs there made that block ~0.15 ms late every 2 s: a click from the speaker
   (2026-12-19: block interval 0.60-0.69 ms after each batch, 0.54 ms otherwise; mic recording clicked every 2 s). */
static int q_fill;
static uint16_t seq;
static uint32_t cyc_max, cyc_sum, tsc_mark;
/* profiling: per-part cycle sums (per status window) and maxima */
static uint32_t pr_sum[4], pr_max[4];
#ifdef DBG_USB_SPK
static int16_t spk_cap[24] DDRBSS;     /* debug: final speaker AF of the last txpack (see spk_capture) */
static uint32_t spk_cap_n DDRBSS, dbg_tp_calls DDRBSS, dbg_tp_zero DDRBSS, dbg_tp_multi DDRBSS, dbg_valid_lost DDRBSS,
                dbg_valid_miss DDRBSS, dbg_was_active DDRBSS;
#endif
#ifdef DBG_PERIOD
/* debug: interval between dmr_process calls (nominal 139205 TSC), per status window: max, min, > 1.5x, > 3x */
static uint32_t dbg_last_t0 DDRBSS, dbg_per_max DDRBSS, dbg_per_min DDRBSS, dbg_late DDRBSS, dbg_late3 DDRBSS;
#endif   /* 0 = rx A, 1 = rx B, 2 = voc_block, 3 = txpack */
/* per-component cost, both bands per block: 0 4800 sym/s front end (filter + sync search), 1 YSF, 2 M17,
   3 NXDN (front end + stage), 4 POCSAG */
#define NCP 5
static uint32_t cp_blk[NCP], cp_sum[NCP], cp_max[NCP];

static inline __attribute__((always_inline)) float fsqrt(float x)
{
    union { float f; uint32_t u; } v;
    float y;
    if (x <= 0) return 0;
    v.f = x; v.u = 0x5F3759DFu - (v.u >> 1); y = v.f;
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return x * y;
}

/* ---------------- cold helpers (DDR) ---------------- */
COLD static uint16_t crc16(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFF;
    int i, b;
    for (i = 0; i < n; i++) {
        c ^= (uint16_t)(p[i] << 8);
        for (b = 0; b < 8; b++) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

COLD static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

COLD static void enqueue3(int type, uint32_t a, uint32_t b, uint32_t c, uint32_t extra)
{
    int nt = (q_fill + 1) % QLEN;
    uint8_t *p;
    if (nt == q_head) return;
    p = q[q_fill];
    put32(p, 0x5DA17E36u);
    p[4] = (uint8_t)(type << 4); p[5] = 0;
    p[6] = (uint8_t)(seq >> 8); p[7] = (uint8_t)seq;
    seq++;
    put32(p + 8, a); put32(p + 12, b); put32(p + 16, c); put32(p + 20, extra);
    q_fill = nt;
}

/* seal the oldest filled packet: CRC, then hand it to the transmitter (every block, from cp_account) */
COLD static void crc_pump(void)
{
    uint8_t *p;
    uint16_t k;
    if (q_tail == q_fill) return;
    p = q[q_tail];
    k = crc16(p + 4, 20);
    p[24] = (uint8_t)(k >> 8); p[25] = (uint8_t)k;
    q_tail = (q_tail + 1) % QLEN;
}

/* end of block: per-component totals (COLD: keeps the L2 hot path small) */
COLD static void stack_scan_step(void);
COLD static void t3_tick(void);
COLD static void t3_tx_tick(void);
COLD static void cp_account(void)
{
    int j;
    for (j = 0; j < NCP; j++) { cp_sum[j] += cp_blk[j]; if (cp_blk[j] > cp_max[j]) cp_max[j] = cp_blk[j]; cp_blk[j] = 0; }
    walk_tick();                                     /* every block (here: keeps the call out of the L2 hot path) */
    t3_tick();
    t3_tx_tick();
    stack_scan_step();
    crc_pump();
    hs_tick();
    trm_pcm_put();
}

#ifdef DBG_PROF
/* debug build (make dsp DSP_DBG=-DDBG_PROF): cycles per block of the parts outside the profile's total:
   0 inj_update, 1 ann_poll, 2 tail after the total (cp_account .. packet bits), 3 head before t0
   (m17_call_update, m17_tx_hold), 4 the whole dmr_process (entry to return) */
static uint32_t prof_entry, prof_sum[5], prof_max[5];
#define PROF_ACC(i, d) do { uint32_t d_ = (d); prof_sum[i] += d_; if (d_ > prof_max[i]) prof_max[i] = d_; } while (0)
#endif

/* stack high-water mark: the lowest word that lost its fill. Swept 16 words per block (cp_account) instead of all
   at once in the status tick: the whole scan read ~1800 words of DDR in one block (60-74k cycles every 2 s,
   measured 2026-12-20) */
static uint32_t su_pos, su_min = STACK_WORDS;          /* initialized data */
COLD static void stack_scan_step(void)
{
    int n;
    for (n = 0; n < 16; n++, su_pos++) {
        if (su_pos >= su_min) { su_pos = 0; return; }  /* nothing lower: start the next sweep */
        if (dmr_stack[su_pos] != STACK_FILL) { su_min = su_pos; su_pos = 0; return; }
    }
}
COLD static uint32_t stack_used(void) { return (STACK_WORDS - su_min) * 4u; }

/* worst YSF decode-stage cycles of both bands, /16, saturated to 16 bits */
COLD static uint32_t ysf_stage16(int st)
{
    uint32_t m = ysfA.stage_cyc_max[st] > ysfB.stage_cyc_max[st] ? ysfA.stage_cyc_max[st] : ysfB.stage_cyc_max[st];
    m >>= 4;
    return m > 0xFFFF ? 0xFFFF : m;
}

COLD SMALL static void status_tick(uint32_t t0, int presA, int presB)
{
    uint32_t k = blocks / STATUS_EVERY;
    if (k % 4 == 0) {
        enqueue3(2, rxA.n_sync_voice + rxB.n_sync_voice, rxA.n_voice_bursts + rxB.n_voice_bursts, cyc_sum / STATUS_EVERY, cyc_max);
        enqueue3(3, t0 - tsc_mark, rxA.n_sync_data + rxB.n_sync_data, rxA.n_frames + rxB.n_frames,
                 ysf_stage16(0) | (ysf_stage16(1) << 16));
        enqueue3(4, voc_stats.frames_in, voc_stats.frames_prepared, voc_stats.underruns, voc_stats.prep_cycles_max);
        enqueue3(5, voc_stats.errs2_sum, voc_stats.frames_silent, stack_used(), voc_stats.setup_cycles_max);
        enqueue3(7, (uint32_t)(spk_gain * 65536.0f), (uint32_t)fsqrt(e_af > 0 ? e_af : 0), (uint32_t)fsqrt(e_det > 0 ? e_det : 0),
                 ysf_stage16(2) | ((ann_sent & 0xFFFF) << 16));
        enqueue3(8, rxA.n_sync_voice, rxA.n_sync_data, rxA.n_voice_bursts,
                 (uint32_t)(owner + 1) | ((uint32_t)presA << 4) | ((uint32_t)presB << 5));
        enqueue3(9, rxB.n_sync_voice, rxB.n_sync_data, rxB.n_voice_bursts,
                 (rxA.n_pol_flips & 0xFF) | ((rxB.n_pol_flips & 0xFF) << 8) | ((uint32_t)(rxA.pol < 0) << 16) | ((uint32_t)(rxB.pol < 0) << 17));
        /* type 10: avg cycles/block rx A, rx B, voc_block; extra = avg txpack
           type 11: max cycles rx A, rx B, voc_block; extra = max txpack
           type 12: worst burst-decode cycles A, B; extra 0 */
#ifdef DBG_USB_SPK
        /* type 0 / 0xA50000F0: txpack calls, blocks with 0 | >1 packs << 16, voice blocks lost | packs without voice << 16 */
        enqueue3(0, 0xA50000F0u, dbg_tp_calls, (dbg_tp_zero & 0xFFFF) | (dbg_tp_multi << 16),
                 (dbg_valid_lost & 0xFFFF) | (dbg_valid_miss << 16));
#endif

#ifdef DBG_CLICK
        {   /* debug: does the speaker gain jump? open-flag toggles, source switches, largest block-to-block ratio */
            enqueue3(0, 0xA50000EBu, dbg_toggles, dbg_jumps, (uint32_t)(dbg_maxratio * 1000.0f));
            dbg_maxratio = 1.0f;
        }
#endif
        if (agc_on) {   /* type 0 / 0xA50000E0..E1: speech AGC (menu 650), see agc_stats() */
            uint32_t w[6];
            agc_stats(w);
            enqueue3(0, 0xA50000E0u, w[0], w[1], w[2]);
            enqueue3(0, 0xA50000E1u, w[3], w[4], w[5]);
        }
        enqueue3(10, pr_sum[0] / STATUS_EVERY, pr_sum[1] / STATUS_EVERY, pr_sum[2] / STATUS_EVERY, pr_sum[3] / STATUS_EVERY);
        /* type 0 / 0xA5000028: mean cycles per block (both bands): front end, YSF, M17
           type 0 / 0xA5000029: mean NXDN, POCSAG, total (all of dmr_process)
           type 0 / 0xA500002A: worst block >> 4, 16 bits each: front end | YSF, M17 | NXDN, POCSAG | total */
        enqueue3(0, 0xA5000028u, cp_sum[0] / STATUS_EVERY, cp_sum[1] / STATUS_EVERY, cp_sum[2] / STATUS_EVERY);
        /* type 0 / 0xA5000030: receive modes: mode A | mode B << 8 | stock D-STAR on << 16 | muted << 17
           | mute onsets (6) << 18 | changes << 24,
           stock D-STAR receiver calls run, skipped */
        enqueue3(0, 0xA5000030u, (uint32_t)rxm[0] | (uint32_t)rxm[1] << 8 | (uint32_t)(dstar_ok[0] | dstar_ok[1] << 1) << 16 | (uint32_t)spk_mute << 17 | (n_mute_on & 0x3F) << 18 | (n_rxm_change & 0xFF) << 24,
                 n_dstar_run, n_dstar_skip);
    }
    /* the batch is spread over the four 0.5 s ticks: in one block it made that block ~0.15 ms late (a click from the
       speaker every 2 s) and overflowed the 24-packet queue */
    if (k % 4 == 1) {
        m17_tx_status();
        /* type 0 / 0xA500002B (band A) / 2C (band B): M17 receiver state: n_str | n_drop << 16, n_lich_bad | n_end << 16,
           n_fly (12) | n_late (8) << 12 | stage (3) << 20 | ready << 23 | active << 24 | in_call << 25 | fly_ok << 26
           | (call band + 1) (2) << 27 | m17 call changes (3) << 29 */
        {
            int bb;
            for (bb = 0; bb < 2; bb++) {
                const m17_rx_t *m = m17s[bb];
                enqueue3(0, 0xA500002Bu + (uint32_t)bb, (m->n_str & 0xFFFF) | m->n_drop << 16, (m->n_lich_bad & 0xFFFF) | m->n_end << 16,
                         (m->n_fly & 0xFFF) | (m->n_late & 0xFF) << 12 | (uint32_t)(m->stage & 7) << 20 | (uint32_t)(m->ready & 1) << 23
                         | (uint32_t)(m->active & 1) << 24 | (uint32_t)(m->in_call & 1) << 25 | (uint32_t)(m->fly_ok & 1) << 26
                         | (uint32_t)((m17b_prev + 1) & 3) << 27 | (m17_changes & 7) << 29);
            }
        }
        enqueue3(0, 0xA5000029u, cp_sum[3] / STATUS_EVERY, cp_sum[4] / STATUS_EVERY, cyc_sum / STATUS_EVERY);
        enqueue3(0, 0xA500002Au, (cp_max[0] >> 4 & 0xFFFF) | (cp_max[1] >> 4) << 16, (cp_max[2] >> 4 & 0xFFFF) | (cp_max[3] >> 4) << 16,
                 (cp_max[4] >> 4 & 0xFFFF) | (cyc_max >> 4) << 16);
        enqueue3(11, pr_max[0], pr_max[1], pr_max[2], pr_max[3]);
        enqueue3(12, rxA.dec_cyc_max, rxB.dec_cyc_max, n_skipped[0], n_skipped[1]);
        /* type 14: last LC band A: src, dst, flco|fid<<8|dt<<16; extra = count | ok/bad in type 15
           type 15: same for band B */
        enqueue3(14, lc_src[0], lc_dst[0], lc_info[0], lc_count[0] | (ann_sent << 16) | (ann_busy << 24));
        /* type 15 extra: LC count B (8 bits) | caller-ID state: pending<<8, shown<<9, cmd-0x5A<<10 (2 bits),
           ipc_quiet (sat. 255)<<16, stock IPC messages in the last 2 s / 16 (sat. 255)<<24 */
        enqueue3(15, lc_src[1], lc_dst[1], lc_info[1],
                 (lc_count[1] & 0xFF) | ((uint32_t)(ann_pending != 0) << 8) | ((uint32_t)(ann_shown != 0) << 9)
                 | ((uint32_t)((ann_cmd - 0x5A) & 3) << 10) | ((ipc_quiet > 255 ? 255u : ipc_quiet) << 16)
                 | (((ipc_changes >> 4) > 255 ? 255u : (ipc_changes >> 4)) << 24));
        ipc_changes = 0;
#ifndef HOST
        {   /* type 0: ARM caller-ID debug record @0x80001F00 (written by dmr/arm/callerid.c) */
            volatile uint32_t *dbg = (volatile uint32_t *)0x80001F00u;
            volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
            int w;
            *l1dibar = 0x80001F00u; *l1diwc = 16;          /* invalidate the 64 B in L1D */
            for (w = 0; w < 10000 && *l1diwc; w++) ;
            if (dbg[0] == 0xC1D0DB60u) {
                enqueue3(0, dbg[1], dbg[2], dbg[3], dbg[4]);
                enqueue3(0, 0xA5000001u, dbg[5], dbg[6], dbg[7]);   /* HW snapshot: GPIO OUT_DATA 0-2 */
                enqueue3(0, 0xA5000002u, dbg[8], dbg[9], dbg[10]);  /* GPIO OUT_DATA 3-4, T2 TCR */
                enqueue3(0, 0xA5000003u, dbg[11], dbg[12], 0);      /* T3 TCR, caller-ID end-message diag */
                enqueue3(0, 0xA500000Fu, dbg[13], dbg[14], dbg[15]); /* ARM AF_DEBUG: speaker-path changes */
            } else enqueue3(0, 0xFFFFFFFFu, dbg[0], 0, 0);
        }
#endif
    }
    if (k % 4 == 2) {
        /* type 0 / 0xA5000020: NXDN syncs A|B<<16, LICH ok A|B<<16, SACCH ok | voice frames << 16 (both bands)
           type 0 / 0xA5000021: last call src | dst << 16, FACCH ok | bad << 16, worst stage cycles >> 4 */
        enqueue3(0, 0xA5000022u, (uint32_t)nxdn_on | (uint32_t)pocsag_on << 1 | (uint32_t)m17_on << 2, 0, 0);
        /* type 0 / 0xA5000024: M17 syncs A|B<<16, LSF ok | LICH ok << 16 (both bands), Codec2 frames in | decoded << 16
           type 0 / 0xA5000025: Codec2 underruns | drops << 16, worst M17 decode stage >> 4, c2_mode */
#ifdef DBG_M17_LSF
        {   /* type 0 / 0xA5000016..17: band B's last LSF: type, meta[14], src[6] (raw bytes, big-endian words) */
            const uint8_t *l = (const uint8_t *)&m17B.lsf;
#define BE4(p) ((uint32_t)(p)[0] << 24 | (uint32_t)(p)[1] << 16 | (uint32_t)(p)[2] << 8 | (p)[3])
            enqueue3(0, 0xA5000016u, (uint32_t)l[12] << 24 | (uint32_t)l[13] << 16 | (uint32_t)l[14] << 8 | l[15],
                     BE4(l + 16), BE4(l + 20));
            enqueue3(0, 0xA5000017u, BE4(l + 24), (uint32_t)l[28] << 24 | (uint32_t)l[29] << 16 | (uint32_t)l[6] << 8 | l[7],
                     BE4(l + 8));
#undef BE4
        }
#endif
        enqueue3(0, 0xA5000024u, (m17A.n_sync & 0xFFFF) | (m17B.n_sync << 16),
                 ((m17A.n_lsf_ok + m17B.n_lsf_ok) & 0xFFFF) | ((m17A.n_lich_ok + m17B.n_lich_ok) << 16),
#ifndef NO_M17
                 c2d ? (c2s_stat(c2d, 0) & 0xFFFF) | (c2s_stat(c2d, 1) << 16) : 0xFFFFFFFFu);
        enqueue3(0, 0xA5000025u, c2d ? (c2s_stat(c2d, 2) & 0xFFFF) | (c2s_stat(c2d, 3) << 16) : 0,
#else
                 0);
        enqueue3(0, 0xA5000025u, 0,
#endif
                 (m17A.dec_cyc_max > m17B.dec_cyc_max ? m17A.dec_cyc_max : m17B.dec_cyc_max) >> 4, (uint32_t)c2_mode);
        /* type 0 / 0xA5000026 / 27: Codec2 worst cycles per stage kind (c2s_stage_kind) >> 4, 16 bits each:
           kinds 0|1, 2|3, 4|5; then 6|7, 8|9, mean | (stages run & 0xFFFF) */
        enqueue3(0, 0xA5000026u, (c2_cyc_max[0] >> 4 & 0xFFFF) | (c2_cyc_max[1] >> 4) << 16,
                 (c2_cyc_max[2] >> 4 & 0xFFFF) | (c2_cyc_max[3] >> 4) << 16, (c2_cyc_max[4] >> 4 & 0xFFFF) | (c2_cyc_max[5] >> 4) << 16);
        enqueue3(0, 0xA5000027u, (c2_cyc_max[6] >> 4 & 0xFFFF) | (c2_cyc_max[7] >> 4) << 16,
                 (c2_cyc_max[8] >> 4 & 0xFFFF) | (c2_cyc_max[9] >> 4) << 16,
                 ((c2_cyc_n ? c2_cyc_sum / c2_cyc_n : 0) >> 4 & 0xFFFF) | (c2_cyc_n & 0xFFFF) << 16);
        /* type 0 / 0xA5000023: POCSAG syncs (all rates) A | B << 16, codewords | uncorrectable << 16 (both bands),
           pages decoded | dropped (queue full) << 16 | chunks sent << 24 */
        {
            uint32_t sa = 0, sb = 0, cw = 0, bad = 0; int k;
            for (k = 0; k < POCSAG_NRATES; k++) {
                sa += pgA.sl[k].n_sync; sb += pgB.sl[k].n_sync;
                cw += pgA.sl[k].n_cw + pgB.sl[k].n_cw; bad += pgA.sl[k].n_bad + pgB.sl[k].n_bad;
            }
            enqueue3(0, 0xA5000023u, (sa & 0xFFFF) | sb << 16, (cw & 0xFFFF) | bad << 16,
                     (pg_pages & 0xFFFF) | (pg_dropped & 0xFF) << 16 | (pg_chunks & 0xFF) << 24);
        }
        enqueue3(0, 0xA5000020u, (nxA.n_sync & 0xFFFF) | (nxB.n_sync << 16), (nxA.n_lich_ok & 0xFFFF) | (nxB.n_lich_ok << 16),
                 ((nxA.n_sacch_ok + nxB.n_sacch_ok) & 0xFFFF) | ((nxA.n_vframes + nxB.n_vframes) << 16));
        {
            nxdn_rx_t *nl = nxB.n_hdr + nxB.n_late > 0 ? &nxB : &nxA;
            uint32_t m = (nxA.dec_cyc_max > nxB.dec_cyc_max ? nxA.dec_cyc_max : nxB.dec_cyc_max) >> 4;
            enqueue3(0, 0xA5000021u, (nl->src & 0xFFFF) | (nl->dst << 16),
                     ((nxA.n_facch_ok + nxB.n_facch_ok) & 0xFFFF) | ((nxA.n_facch_bad + nxB.n_facch_bad) << 16), m);
        }
        enqueue3(6, ysfA.n_sync | (ysfB.n_sync << 16), ysfA.n_fich_ok | (ysfB.n_fich_ok << 16),
                 ysfA.n_fich_bad | (ysfB.n_fich_bad << 16),
                 ((ysfA.n_vframes + ysfB.n_vframes) & 0xFFFF) | ((ysfA.n_fly + ysfB.n_fly) << 16));
        {
            ysf_rx_t *yl = ysfB.have_src ? &ysfB : &ysfA;
            if (yl->have_src) {
                const uint8_t *c = (const uint8_t *)yl->src;
                enqueue3(1, ((uint32_t)c[0] << 24) | ((uint32_t)c[1] << 16) | ((uint32_t)c[2] << 8) | c[3],
                         ((uint32_t)c[4] << 24) | ((uint32_t)c[5] << 16) | ((uint32_t)c[6] << 8) | c[7],
                         ((uint32_t)c[8] << 24) | ((uint32_t)c[9] << 16) | ((uint32_t)(yl == &ysfB) << 8) | (uint32_t)yl->dgid,
                         (uint32_t)yl->fi | ((uint32_t)yl->dt << 8) | ((uint32_t)yl->fn << 16) | ((yl->n_csd_ok & 0xFF) << 24));
            }
        }
    }
    if (k % 4 == 3) {
        /* type 0 / 0xA5000004: DMR TX: transmissions seen | sweep setting << 16, blocks in the last TX,
           peak |stock FM modulator sample| in the last TX, DMR bursts sent in the last TX */
        enqueue3(0, 0xA5000004u, tx_n | ((uint32_t)(tx_setting & 0xFF) << 16) | ((uint32_t)tx_dv << 24) | ((uint32_t)(tx_pol < 0) << 25),
                 (tx_blocks & 0xFFFF) | ((tx_amp_used >> 2) << 16), (tx_peak & 0xFFFF) | (tx_bursts << 16));
        /* type 0 / 0xA5000005: modulator gain stage 0x11826870 (u16 shift | s16 gain << 16) seen in the last TX,
           DMR samples clamped (wrap-around guard), clamp limit | peak DMR sample << 16 */
        enqueue3(0, 0xA5000005u, tx_gs, tx_clamped, ((uint32_t)tx_dc & 0xFFFF) | (tx_dmr_peak << 16));
        /* type 0 / 0xA5000006: PTT release seen (stock DV flag) at block tx_rel of tx_blocks; 30 ms units and
           bursts started after the release (terminators need 2 units) */
        enqueue3(0, 0xA5000006u, tx_rel, tx_blocks, tx_after);
        /* type 0 / 0xA5000010: slot placement of the last key-up: mode (0 wake, 1 downlink) | calib index << 8 |
           pre symbols << 16; downlink age (TSC ticks); downlink TACTs ok | bad << 16 (band A) */
        enqueue3(0, 0xA5000010u, tx_al_mode | tx_al_pre << 16, tx_al_age, (rxA.n_cach_ok & 0xFFFF) | rxA.n_cach_bad << 16);
        enqueue3(0, 0xA5000011u, tx_al_blk, 0, 0);   /* ms since boot at the last DMR start */
#ifdef TX_FINDUR
        enqueue3(0, 0xA500000Cu, ur_hit[0], ur_hit[1], ur_hit[2]);
        enqueue3(0, 0xA500000Du, ur_hit[3], ur_hit[4], ur_hit[5]);
        enqueue3(0, 0xA500000Eu, ur_hit[6], ur_hit[7], ur_hit[8] | (ur_n << 28));
#endif
#ifdef DMR_XCODE
        /* type 0 / 0xA5000007: transcoder worst cycles per xc_step() call, steps 1..6 (>>4, 16 bits each; 0xA500000A 7..9)
           type 0 / 0xA5000008: frames into the FIFO, FIFO underruns, oldest-frame drops | pipeline-busy skips << 16 */
        enqueue3(0, 0xA5000007u, ((xc_cyc_max[1] >> 4) << 16) | ((xc_cyc_max[2] >> 4) & 0xFFFF),
                 ((xc_cyc_max[3] >> 4) << 16) | ((xc_cyc_max[4] >> 4) & 0xFFFF), ((xc_cyc_max[5] >> 4) << 16) | ((xc_cyc_max[6] >> 4) & 0xFFFF));
        enqueue3(0, 0xA500000Au, ((xc_cyc_max[7] >> 4) << 16) | ((xc_cyc_max[8] >> 4) & 0xFFFF), (xc_cyc_max[9] >> 4) << 16, 0);
        enqueue3(0, 0xA5000008u, xq_frames, xq_under, (xq_drop & 0xFFFF) | (xc_skip << 16));
        {   /* type 0 / 0xA5000009: transcoder average cycles per step call, steps 1..6 (>>4; 0xA500000B 7..9) */
            uint32_t a[10]; int k;
            for (k = 0; k < 10; k++) a[k] = xc_cyc_n[k] ? (xc_cyc_sum[k] / xc_cyc_n[k]) >> 4 : 0;
            enqueue3(0, 0xA5000009u, (a[1] << 16) | (a[2] & 0xFFFF), (a[3] << 16) | (a[4] & 0xFFFF), (a[5] << 16) | (a[6] & 0xFFFF));
            enqueue3(0, 0xA500000Bu, (a[7] << 16) | (a[8] & 0xFFFF), a[9] << 16, 0);
        }
#endif
        enqueue3(13, voc_stats.stage_max[0], voc_stats.stage_max[1], voc_stats.stage_max[2], voc_stats.setup_cycles_max);
    }
    if (k % 4 == 3) tsc_mark = t0;
#ifdef DBG_PROF
    /* type 0 / 0xA5000040: mean cycles inj_update, ann_poll, tail; 0xA5000041: their max;
       0xA5000042: head mean, head max, whole dmr_process max (this 0.5 s window) */
    enqueue3(0, 0xA5000040u, prof_sum[0] / STATUS_EVERY, prof_sum[1] / STATUS_EVERY, prof_sum[2] / STATUS_EVERY);
    enqueue3(0, 0xA5000041u, prof_max[0], prof_max[1], prof_max[2]);
    enqueue3(0, 0xA5000042u, prof_sum[3] / STATUS_EVERY, prof_max[3], prof_max[4]);
    { int j; for (j = 0; j < 5; j++) prof_sum[j] = prof_max[j] = 0; }
#endif
    cyc_max = 0; cyc_sum = 0;
    { int j; for (j = 0; j < 4; j++) { pr_sum[j] = 0; pr_max[j] = 0; } for (j = 0; j < NCP; j++) cp_sum[j] = cp_max[j] = 0; }
}

/* DMR timeslot lock: on a repeater's downlink the two slots' bursts lie 30 ms apart on a 60 ms grid. The vocoder
   follows one slot, the first heard, until it has been quiet for HOLD_BLOCKS; the other slot's voice and LCs are
   dropped meanwhile (both at once played as one stream, 30 ms of each in turn). Terminal-mode bursts carry no time:
   no lock there */
#define SLOT_GRID 2880             /* 60 ms in samples */
#define SLOT_TOL  400              /* timing spread of one slot's bursts, well inside the 1440 to the other */
static uint32_t vb_t[2], sl_t[2], sl_block[2];
static int vb_new[2], vb_drop[2], vb_tm[2], sl_on[2];

COLD static int same_slot(uint32_t a, uint32_t b)
{
    int32_t d = (int32_t)(a - b) % SLOT_GRID;
    if (d < 0) d += SLOT_GRID;
    return d <= SLOT_TOL || d >= SLOT_GRID - SLOT_TOL;
}

COLD static int slot_other(int band, uint32_t t)    /* 1: t lies on the other slot than the one locked */
{
    return sl_on[band] && blocks - sl_block[band] <= HOLD_BLOCKS && !same_slot(t, sl_t[band]);
}

/* DMR talkgroup filter (menu 651 "TG Filter", the band's UR call a group call "TGnnn"; 0 = monitor: all calls):
   each slot's last LC (header, embedded or terminator), kept while that slot is active; a voice burst plays only when
   its slot carries a group call to that TG (a late entry stays muted until the embedded LC, <= 720 ms) */
typedef struct { uint32_t t, blk, dst; int flco; } slot_lc_t;
static slot_lc_t slot_lc[2][2];

COLD static slot_lc_t *slot_lc_find(int band, uint32_t t)
{
    int i;
    for (i = 0; i < 2; i++) {
        slot_lc_t *r = &slot_lc[band][i];
        if (r->blk && blocks - r->blk <= HOLD_BLOCKS && same_slot(t, r->t)) return r;
    }
    return 0;
}

COLD static void slot_lc_put(int band, uint32_t t, int flco, uint32_t dst)
{
    slot_lc_t *r = slot_lc_find(band, t);
    if (!r) r = slot_lc[band][0].blk - slot_lc[band][1].blk > 0x7FFFFFFFu ? &slot_lc[band][0] : &slot_lc[band][1];
    r->t = t; r->blk = blocks ? blocks : 1; r->dst = dst; r->flco = flco;
}

/* timeslot filter: a burst's slot from the repeater's CACH (the last parity-checked TACT, tc 1 = TS2, on the same
   grid); without a recent one (simplex hotspot, no CACH) the slot is unknown and the filter passes */
/* timeslot (1 / 2) of the burst at sample time t from the CACH, 0 = not known */
COLD static int ts_of(int band, uint32_t t)
{
    const dmr_rx_t *r = rxs[band & 1];
    if (!r->n_cach_ok || t - r->cach_ts > 96000u) return 0;
    return same_slot(t, r->cach_ts) ? (r->cach_tc ? 2 : 1) : (r->cach_tc ? 1 : 2);
}
COLD static int ts_pass(int band, uint32_t t)
{
    const dmr_rx_t *r = rxs[band & 1];
    int ts;
    if (!rx_ts[band] || !r->n_cach_ok || t - r->cach_ts > 96000u) return 1;      /* 2 s */
    ts = same_slot(t, r->cach_ts) ? (r->cach_tc ? 2 : 1) : (r->cach_tc ? 1 : 2);
    return ts == rx_ts[band];
}

COLD static int tg_pass(int band, uint32_t t)        /* 1: a burst at t may play */
{
    slot_lc_t *r;
    if (!ts_pass(band, t)) return 0;
    if (t3_on[band & 1]) return t3m[band & 1].state == T3_PAYLOAD;   /* Tier III: only a call the MS follows (its TG,
                                                                  an all-call, a call to or from it); TS2 carries the
                                                                  site's other calls too */
    if (!rx_tg[band]) return 1;
    if (!(r = slot_lc_find(band, t))) return 0;
    r->t = t; r->blk = blocks ? blocks : 1;          /* the call goes on: keep its LC */
    return r->flco == 0 && r->dst == rx_tg[band];
}

COLD static void on_event(void *ctx, int kind, uint32_t t, float a, float g, float err)
{
    int band = (int)(intptr_t)ctx;
    (void)a; (void)g;
    if (kind == DMR_EV_VOICE_BURST) {
        burst_ok[band] = err < BURST_OK_ERR; vb_t[band] = t; vb_new[band] = 1;
        if (t3_on[band & 1] && ts_of(band, t) == 2) t3_ms_voice(&t3m[band & 1], now_ms());
    }
}

COLD static void on_lc(void *ctx, int dt, int flco, int fid, uint32_t dst, uint32_t src)
{
    int band = (int)(intptr_t)ctx;
#ifdef HOST
    if (getenv("SIM_LC")) fprintf(stderr, "LC blk %u band %d dt %d flco %d src %u dst %u t %u%s\n", blocks, band, dt, flco,
                                  src, dst, rxs[band & 1]->lc_ts, slot_other(band, rxs[band & 1]->lc_ts) ? " (other slot)" : "");
#endif
    if (t3_on[band] && ts_of(band, rxs[band & 1]->lc_ts) == 2) t3_ms_lc(&t3m[band], dt, flco, dst, src, now_ms());
    if (t3_on[band] && t3m[band].state != T3_PAYLOAD) return;          /* Tier III: not a call we follow: not shown */
    slot_lc_put(band, rxs[band & 1]->lc_ts, flco, dst);
    if (slot_other(band, rxs[band & 1]->lc_ts)) return;
    if (rx_tg[band] && (flco != 0 || dst != rx_tg[band])) return;     /* another TG: neither played nor shown */
    if (!ts_pass(band, rxs[band & 1]->lc_ts)) return;                  /* the other timeslot: the same */
    lc_src[band] = src; lc_dst[band] = dst;
    lc_info[band] = (uint32_t)(flco & 0x3F) | ((uint32_t)(fid & 0xFF) << 8) | ((uint32_t)dt << 16);
    lc_count[band]++;
    if (src != ann_src || dst != ann_dst || (blocks - ann_last_block) > ANN_NEW_CALL_GAP) {
        ann_payload[0] = (uint8_t)(src >> 16); ann_payload[1] = (uint8_t)(src >> 8); ann_payload[2] = (uint8_t)src;
        ann_payload[3] = (uint8_t)(dst >> 16); ann_payload[4] = (uint8_t)(dst >> 8); ann_payload[5] = (uint8_t)dst;
        ann_payload[6] = (uint8_t)(flco & 0x3F); ann_payload[7] = (uint8_t)band;
        ann_payload[8] = (uint8_t)fid; ann_payload[9] = (uint8_t)dt; ann_payload[10] = 0;
        ann_payload[11] = (uint8_t)ts_of(band, rxs[band & 1]->lc_ts);   /* timeslot, 0 = unknown */
        ann_src = src; ann_dst = dst;
        ann_cmd = 0x5A;
        ann_band = band; ann_phase = 0; ann_tick = blocks;
        ann_pending = 1;
    }
    ann_last_block = blocks;
    lc_block[band] = blocks;
}

/* a good CSBK on a Tier III band: its slot from the CACH (TS1 = the TSCC, lcn 0; TS2 = the payload channel, lcn 1) */
COLD static void on_csbk(void *ctx, int dt, const uint8_t b[12])
{
    int band = (int)(intptr_t)ctx & 1, ts = ts_of(band, rxs[band]->lc_ts), i;
    uint32_t ms = now_ms();
    t3_rec_t *r = &t3_log[t3_log_n & 63u];
    (void)dt;
    r->ms = ms; r->where = (uint8_t)(band | ts << 4);
    for (i = 0; i < 12; i++) r->b[i] = b[i];
    t3_log_n++;
#ifdef HOST
    if (getenv("SIM_LC")) fprintf(stderr, "CSBK blk %u band %d ts %d op %d\n", blocks, band, ts, b[0] & 0x3F);
#endif
    t3_heard(ms);
    if (!t3_on[band] || !ts) return;                 /* slot unknown: no CACH yet */
    t3_ms_rx(&t3m[band], b, ts - 1, ms);
}

#ifndef HOST
/* Send one class-0 / cmd-0x5A message through the stock DSP->ARM mailbox
 * (0x80000080 header, 0x80000084 payload), reusing the stock L1D writeback
 * (0x1181fe00) and send routine (0x1181fde0: sequence byte, valid bit, CHIPSIG).
 * Called from the same Swi as all stock senders, only when the stock sequence
 * counter has been quiet for >= 2 blocks and the mailbox valid bit is clear. */
typedef void (*vfn_t)(void);
/* DSP->ARM mailbox, class 0, private command (< 0x80: ignored by stock); payload <= 16 bytes (the ARM copies it
   into a 20-byte message incl. the 4-byte header). Returns 0 if the ARM has not consumed the previous message. */
COLD static int mb_send(uint8_t cmd, const uint8_t *payload, int len)
{
    volatile uint8_t *mb = (volatile uint8_t *)0x80000080u;
    volatile uint32_t *l1dwibar = (volatile uint32_t *)0x01844030u, *l1dwiwc = (volatile uint32_t *)0x01844034u;
    uint8_t b0;
    int i;
    /* writeback-invalidate the mailbox's 64 bytes only, so mb[0] is read fresh. The global L1D writeback-invalidate
       used before cost ~28k cycles in the announcing block, every 1.5 s of a call (measured 2026-12-20) */
    *l1dwibar = 0x80000080u; *l1dwiwc = 16;
    for (i = 0; i < 10000 && *l1dwiwc; i++) ;
    b0 = mb[0];
    if (b0 & 0x80u) return 0;                        /* ARM has not consumed the last message */
    for (i = 0; i < len; i++) mb[4 + i] = payload[i];
    mb[0] = (uint8_t)(b0 & 0x70u);                   /* class 0, valid clear */
    mb[1] = cmd;
    mb[3] = (uint8_t)len;                            /* payload length */
    /* the mailbox's 64 bytes back to shared RAM (the stock's 0x1181fe00 writes back the whole L1D: ~25k cycles) */
    *(volatile uint32_t *)0x01844040u = 0x80000080u; *(volatile uint32_t *)0x01844044u = 16;   /* L1DWBAR / L1DWWC */
    for (i = 0; i < 10000 && *(volatile uint32_t *)0x01844044u; i++) ;
    ((vfn_t)0x1181fde0u)();                          /* stock: seq, valid bit, CHIPSIG -> ARM */
    return 1;
}

COLD static void ann_send(void)
{
    if (!mb_send(ann_cmd, ann_payload, ann_len)) { ann_busy++; return; }
    ann_len = 12;
    ann_pending = 0;
    ann_sent++;
    ann_shown = ann_cmd != 0x5C;
}

/* per block: wait until the stock IPC sender has been quiet for 1 ms, then
 * send a pending announcement; repeat it every 1.5 s while the call lasts */
/* next 16-byte chunk of the oldest queued page:
   [0] chunk index | 0x80 last; [1] band | rate << 1 | numeric << 3 | func << 4 | bad codewords << 6;
   chunk 0: [2..4] RIC (big-endian), [5] text length, [6..15] text 0..9; chunk k: [2..15] text 10 + 14 (k - 1).. */
static uint32_t pg_tick;
COLD static void pg_send(void)
{
    const pocsag_msg_t *m = &pgq[pgq_head].m;
    uint8_t c[16];
    int i, from, last, len = m->len;
    for (i = 0; i < 16; i++) c[i] = 0;
    c[1] = (uint8_t)((pgq[pgq_head].band & 1) | (m->rate & 3) << 1 | (m->numeric & 1) << 3 | (m->func & 3) << 4
                     | (m->bad ? 1 : 0) << 6);
    if (pg_chunk == 0) {
        c[2] = (uint8_t)(m->ric >> 16); c[3] = (uint8_t)(m->ric >> 8); c[4] = (uint8_t)m->ric; c[5] = (uint8_t)len;
        for (i = 0; i < 10 && i < len; i++) c[6 + i] = (uint8_t)m->text[i];
        last = len <= 10;
    } else {
        from = 10 + 14 * (pg_chunk - 1);
        for (i = 0; i < 14 && from + i < len; i++) c[2 + i] = (uint8_t)m->text[from + i];
        last = from + 14 >= len;
    }
    c[0] = (uint8_t)(pg_chunk | (last ? 0x80 : 0));
    pg_tick = blocks;
    if (!mb_send(0x5E, c, 16)) return;
    pg_chunks++;
    if (last) { pg_chunk = 0; pgq_head = (pgq_head + 1) % PGQ; } else pg_chunk++;
}

COLD static void ann_poll(int present)
{
    uint8_t sq = *(volatile uint8_t *)0x8000CA60u;
    if (sq != ipc_seq_seen) { ipc_seq_seen = sq; ipc_quiet = 0; ipc_changes++; } else if (ipc_quiet < 1000000) ipc_quiet++;
    if (!ann_pending) ann_free_block = blocks;
    if (!ann_pending && ann_cmd == 0x5A && ann_src && present && (blocks - ann_tick) >= ANN_REPEAT) {
        ann_payload[10] = ++ann_phase;
        ann_tick = blocks;
        ann_pending = 1;
    }
    if (!ann_pending && ann_shown && (blocks - ann_last_block) > ANN_END_GAP
        && (blocks - last_frame[ann_band]) > ANN_END_GAP) {
        int i;
        for (i = 0; i < 12; i++) ann_payload[i] = 0;
        for (i = 0; i < 10; i++) ann_call[i] = 0;
        ann_payload[0] = (uint8_t)ann_band;
        ann_cmd = 0x5C;                              /* call ended: ARM erases the pop-up */
        ann_src = 0; ann_dst = 0;                    /* the same caller re-announces */
        ann_pending = 1;
    }
    if (ann_pending && (ipc_quiet >= 2 || (blocks - ann_free_block) > ANN_FORCE)) ann_send();
    else if (!ann_pending && pgq_head != pgq_tail && (ipc_quiet >= 2 || (blocks - pg_tick) > ANN_FORCE)) pg_send();
}
#endif

COLD static void on_voice(void *ctx, char fr[4][24], int burst, int frame)
{
    int band = (int)(intptr_t)ctx;
    (void)burst;
    if (frame == 0) {                         /* the burst's slot and call, from its event (terminal mode: none) */
        vb_tm[band] = vb_new[band];
        vb_drop[band] = vb_new[band] && (slot_other(band, vb_t[band]) || !tg_pass(band, vb_t[band]));
        vb_new[band] = 0;
    }
    if (vb_drop[band]) return;
    if (owner < 0) {
        if (!burst_ok[band]) return;          /* noise-triggered decode: don't claim */
        owner = band;
    }
    if (band != owner) return;
    if (frame == 0 && vb_tm[band]) { sl_on[band] = 1; sl_t[band] = vb_t[band]; }
    sl_block[band] = blocks;
    last_frame[band] = blocks;
    voc_push_frame(fr);
}

/* YSF: 49-bit voice parameters; same vocoder ownership rule as DMR */
COLD static void on_ysf_voice(void *ctx, const char d[49], int errs)
{
    int band = (int)(intptr_t)ctx;
    if (owner < 0) {
        if (errs) return;
        owner = band;
    }
    if (band != owner) return;
    last_frame[band] = blocks;
    voc_push_params(d, errs);
}

/* YSF callsign -> ARM display (cmd 0x5B: 10-char callsign, band, DG-ID, FICH DT: 0/2 V/D (DN), 3 VW) */
COLD static void on_ysf_call(void *ctx, int kind, const char *src, const char *dst, int dgid)
{
    int band = (int)(intptr_t)ctx, i, same = 1;
    (void)dst;
    if (!src || kind == 2) { ann_last_block = blocks; return; }
    for (i = 0; i < 10; i++) if (ann_call[i] != src[i]) same = 0;
    if (!same || ann_cmd != 0x5B || (blocks - ann_last_block) > ANN_NEW_CALL_GAP) {
        for (i = 0; i < 10; i++) { ann_call[i] = src[i]; ann_payload[i] = (uint8_t)src[i]; }
        ann_payload[10] = (uint8_t)band; ann_payload[11] = (uint8_t)dgid;
        ann_payload[12] = (uint8_t)ysfs[band & 1]->dt;
        ann_cmd = 0x5B; ann_len = 13;
        ann_src = 0; ann_dst = 0;
        ann_band = band; ann_tick = blocks;
        ann_pending = 1;
    }
    ann_last_block = blocks;
}

/* M17 call: speaker from the staged Codec2 decoder (one stage per block when no other decode stage ran) */
COLD static int c2_speaker(int busy)
{
#ifndef NO_M17
    int active;
    if (!c2d) { c2_mode = 0; return 0; }
    if (!busy) {
        int st = c2s_stage(c2d);
        uint32_t t = read_tsc();
        if (c2s_step(c2d)) {
            t = read_tsc() - t;
            int kd = c2s_stage_kind(st);
            if (kd >= 0 && kd < 10 && t > c2_cyc_max[kd]) c2_cyc_max[kd] = t;
            c2_cyc_sum += t; c2_cyc_n++;
        }
    }
    /* frames come in pairs every 40 ms (80 blocks): the pair is lost when none came for 100 blocks; one repeat per
       20 ms after that */
    if (c2_rep < C2_REPEAT && blocks - c2_last_block >= 100u + 40u * (uint32_t)c2_rep) { c2s_push(c2d, c2_prev); c2_rep++; }
    active = c2s_render48(c2d, vocbuf, 24);
    if (!c2s_busy(c2d) && blocks - c2_last_block > HOLD_BLOCKS) c2_mode = 0;
    return active;
#else
    (void)busy; c2_mode = 0; return 0;
#endif
}

/* P25: IMBE frames (88 data bits after FEC); same vocoder ownership rule as YSF */
COLD static void on_p25_voice(void *ctx, const char d[88], int errs)
{
    int band = (int)(intptr_t)ctx;
    if (owner < 0) {
        if (errs > 5) return;
        owner = band;
    }
    if (band != owner) return;
    last_frame[band] = blocks;
    voc_push_imbe(d, errs);
}

/* YSF VW: IMBE frames as P25's */
COLD static void on_ysf_imbe(void *ctx, const char d[88], int errs) { on_p25_voice(ctx, d, errs); }

/* P25 Link Control -> ARM display (cmd 0x59: src[3] dst[3] (big-endian), LCF, band, NAC[2]) */
COLD static void on_p25_call(void *ctx, int kind, int lcf, uint32_t src, uint32_t dst, int nac)
{
    int band = (int)(intptr_t)ctx, i;
    if (kind == 2) { ann_last_block = blocks; return; }
    if (ann_cmd != 0x59 || src != ann_src || dst != ann_dst || (blocks - ann_last_block) > ANN_NEW_CALL_GAP) {
        for (i = 0; i < 12; i++) ann_payload[i] = 0;
        ann_payload[0] = (uint8_t)(src >> 16); ann_payload[1] = (uint8_t)(src >> 8); ann_payload[2] = (uint8_t)src;
        ann_payload[3] = (uint8_t)(dst >> 16); ann_payload[4] = (uint8_t)(dst >> 8); ann_payload[5] = (uint8_t)dst;
        ann_payload[6] = (uint8_t)lcf; ann_payload[7] = (uint8_t)band;
        ann_payload[8] = (uint8_t)(nac >> 8); ann_payload[9] = (uint8_t)nac;
        ann_cmd = 0x59;
        ann_src = src; ann_dst = dst;
        ann_band = band; ann_tick = blocks;
        ann_pending = 1;
    }
    ann_last_block = blocks;
}

/* M17: Codec2 3200 frames to the staged decoder; the vocoder-ownership rule picks the band */
COLD static void on_m17_voice(void *ctx, const uint8_t c2[8])
{
    int band = (int)(intptr_t)ctx;
    if (owner < 0) owner = band;
    if (band != owner) return;
    last_frame[band] = blocks;
#ifndef NO_M17
    if (!c2d) return;
    if (!c2_mode) { c2s_reset(c2d); c2_mode = 1; }
    c2_last_block = blocks;
    c2s_push(c2d, c2);
    { int i; for (i = 0; i < 8; i++) c2_prev[i] = c2[i]; }
    c2_rep = 0;
#endif
}

/* M17 call -> ARM display (cmd 0x5F, 16 bytes: src[6] dst[6] (base-40, big-endian), band, type hi, type lo, kind) */
COLD static void on_m17_call(void *ctx, int kind, const char *src, const char *dst, uint16_t type)
{
    m17_rx_t *m = m17s[(int)(intptr_t)ctx & 1];
    int band = (int)(intptr_t)ctx, i;
    (void)src; (void)dst;
    if (kind == 2) { ann_last_block = blocks; c2_rep = C2_REPEAT; return; }   /* stream end: nothing to conceal */
    for (i = 0; i < 6; i++) { ann_payload[i] = m->lsf.src[i]; ann_payload[6 + i] = m->lsf.dst[i]; }
    ann_payload[12] = (uint8_t)band; ann_payload[13] = (uint8_t)(type >> 8); ann_payload[14] = (uint8_t)type;
    ann_payload[15] = (uint8_t)kind;
    ann_cmd = 0x5F; ann_len = 16;
    ann_src = 0; ann_dst = 0;
    ann_band = band; ann_tick = blocks;
    ann_pending = 1;
    ann_last_block = blocks;
}

/* NXDN: 72-bit AMBE+2 frames (same as DMR), same vocoder ownership rule */
COLD static void on_nxdn_voice(void *ctx, char fr[4][24])
{
    int band = (int)(intptr_t)ctx;
    if (owner < 0) owner = band;                  /* only frames with a valid LICH + SACCH (or on the frame grid) */
    if (band != owner) return;
    last_frame[band] = blocks;
    voc_push_frame(fr);
}

/* NXDN call -> ARM display (cmd 0x5D: src[2] dst[2] (big-endian), group, band, RAN, kind) */
COLD static void on_nxdn_call(void *ctx, int kind, unsigned src, unsigned dst, int grp, int ran)
{
    int band = (int)(intptr_t)ctx, i;
    if (kind == 2) { ann_last_block = blocks; return; }
    if (ann_cmd != 0x5D || src != ann_src || dst != ann_dst || (blocks - ann_last_block) > ANN_NEW_CALL_GAP) {
        for (i = 0; i < 12; i++) ann_payload[i] = 0;
        ann_payload[0] = (uint8_t)(src >> 8); ann_payload[1] = (uint8_t)src;
        ann_payload[2] = (uint8_t)(dst >> 8); ann_payload[3] = (uint8_t)dst;
        ann_payload[4] = (uint8_t)grp; ann_payload[5] = (uint8_t)band; ann_payload[6] = (uint8_t)ran; ann_payload[7] = (uint8_t)kind;
        ann_cmd = 0x5D;
        ann_src = src; ann_dst = dst;
        ann_band = band; ann_tick = blocks;
        ann_pending = 1;
    }
    ann_last_block = blocks;
}

COLD static void on_page(void *ctx, const pocsag_msg_t *m)
{
    int nt = (pgq_tail + 1) % PGQ;
#ifdef HOST
    {   extern int printf(const char *, ...);
        printf("  [hook] page band %d rate %d RIC %u: \"%s\"\n", (int)(intptr_t)ctx, m->rate, m->ric, m->text);
        pgq_head = pgq_tail;                         /* no ARM in the simulation: drain */
    }
#endif
    if (nt == pgq_head) { pg_dropped++; return; }
    pgq[pgq_tail].m = *m; pgq[pgq_tail].band = (int)(intptr_t)ctx;
    pgq_tail = nt;
    pg_pages++;
}

static void beep_reset(void);
COLD SMALL static void init_all(void)
{
    int i;
    for (i = 0; i < STACK_WORDS - 256; i++) dmr_stack[i] = STACK_FILL;
    start_tsc();
    dl_ok[0] = dl_ok[1] = 0; clk_tsc = 0; clk_acc = 0; clk_ms = 0;
    beep_reset();
    own_ts2_tsc = 0; own_end_ms = 0; own_ok = 0;
#ifdef TX_WAKE_SWEEP
    wk_cal_n = 0;
#endif
    tx_al_mode = tx_al_age = tx_al_n = tx_al_blk = tx_al_pre = 0;
#ifdef TX_B_SWEEP
    b_cal_n = 0;
#endif
#ifdef TX_DL_SWEEP
    dl_cal_n = 0;
#endif
    voc_tsc = read_tsc;
    voc_init();
    dmr_rx_init(&rxA, on_voice, on_event, (void *)(intptr_t)0);
    dmr_rx_init(&rxB, on_voice, on_event, (void *)(intptr_t)1);
    rxA.tsc = read_tsc; rxB.tsc = read_tsc;
    rxA.lc_cb = on_lc; rxB.lc_cb = on_lc;
    aux_ysf = ysf_rx_init(&ysfA, &rxA, on_ysf_voice, on_ysf_call, (void *)(intptr_t)0);
    ysf_rx_init(&ysfB, &rxB, on_ysf_voice, on_ysf_call, (void *)(intptr_t)1);
    ysfA.imbe_cb = ysfB.imbe_cb = on_ysf_imbe;
    aux_m17 = m17_rx_init(&m17A, &rxA, on_m17_voice, on_m17_call, (void *)(intptr_t)0);
    m17_rx_init(&m17B, &rxB, on_m17_voice, on_m17_call, (void *)(intptr_t)1);
    p25_rx_init(&p25A, &rxA, on_p25_voice, on_p25_call, (void *)(intptr_t)0);
    p25_rx_init(&p25B, &rxB, on_p25_voice, on_p25_call, (void *)(intptr_t)1);
    m17A.tsc = read_tsc; m17B.tsc = read_tsc;
#ifndef NO_M17
    c2d = c2s_create();
#endif
    ysfA.tsc = read_tsc; ysfB.tsc = read_tsc;
    nxdn_rx_init(&nxA, on_nxdn_voice, on_nxdn_call, (void *)(intptr_t)0);
    nxdn_rx_init(&nxB, on_nxdn_voice, on_nxdn_call, (void *)(intptr_t)1);
    nxA.tsc = read_tsc; nxB.tsc = read_tsc;
    pocsag_rx_init(&pgA, on_page, (void *)(intptr_t)0);
    pocsag_rx_init(&pgB, on_page, (void *)(intptr_t)1);
    pgq_head = pgq_tail = 0; pg_chunk = 0;
    rxB.pol = -1.0f;                              /* measured: band B internal channel inverted (UHF) */
    inited = 1;
}

/* the stock mixer: volume byte (set by the ARM from the knob) and per-band AF open flags */
#ifdef HOST
static uint8_t host_mix[3] = { 127, 1, 1 };     /* hook_sim: volume byte, AF open A / B */
#define VOL_BYTE   (host_mix[0])
#define AF_OPEN(b) (host_mix[1 + (b)])
#else
#define VOL_BYTE   (*(volatile uint8_t *)0x1182088Cu)
#define AF_OPEN(b) (*(volatile uint8_t *)(0x1182088Du + (b)))   /* stock mixer: 0 = that band's AF is zeroed */
#endif

/* ---------------- stock beeps on digital channels ----------------
   The stock mixer plays its beeps (key beeps, TOT, APRS, the walk's talk-permit, voice guidance) in place of the AF:
   while its tone flag is set the speaker channel is the beep alone (STOCK_TONE_ON, research/beep_mix_dstar.md), and
   dmr_txpack leaves it untouched. beep_quiet: blocks left in which the stock AF still carries a beep, so the voice
   level (e_af in spk_override) is not tracked from it; or every key beep made the voice louder for about a second */
static uint32_t beep_quiet DDRBSS, beep_frozen DDRBSS;
#define BEEP_QUIET 400                            /* 200 ms after the beep */
#define BEEP_FREEZE_MAX 2000                      /* never freeze longer than 1 s at a stretch */
/* from init_all: the DDR (b)ss is not zeroed at boot, and a stale beep_quiet froze the voice level at 0 */
COLD static void vol_reset(void);
COLD static void beep_reset(void) { beep_quiet = 0; beep_frozen = 0; vol_reset(); }

/* ---------------- hot path (L2) ---------------- */

COLD static void mute_update(void *frame_struct)
{
    int dig_on = 0, other_on = term_call != 0, m, b;
    for (b = 0; b < 2; b++) {
        if (idle_run[b] >= IDLE_BLOCKS) continue;                    /* squelched */
        if (RXM_DIGITAL(rxm[b])) dig_on = 1; else other_on = 1;   /* TODO: an FM band with its squelch closed still
                                                counts (noise at the input), so in dual band the digital band's signal
                                                plays until our decoder takes over; AF_OPEN(b) muted band A entirely */
    }
    m = dig_on && !other_on;
    if (m && !spk_mute) n_mute_on++;
    spk_mute = m;
    if (m) {
        int32_t *ch = *(int32_t **)((char *)frame_struct + 24);
        for (b = 0; b < 24; b++) ch[b] = 0;
    }
}

/* Replaces the Swi body's call to the stock TX pack (0x11815120).
 * Frame struct +24 = speaker AF (int32 x24). +28 (modulator DAC) never touched. */
typedef void (*txpack_t)(void *frame_struct, int pingpong);

/* Speaker hand-over to the McASP TX DMA. The stock pack 0x11815120 copies the frame struct's four channels into the
   DMA buffer, 16 B per sample (word 0 = speaker, *(frame struct + 24)): half 0 at 0x118286F0, half 1 at 0x11828870,
   24 samples each; EDMA3 CC0 PaRAM set 1 reads it into McASP0. It runs after dmr_process, and under decode load it
   came up to ~470 us after the block start: then the DMA was already reading that half (0.2% of the blocks, ~4 per
   second during speech, up to 13 in 0.5 s), and the first 1-6 samples played were 1 ms old: clicks and click bursts
   (2026-12-19, dbg_dma3: measured; the DSP's own output was clean). Now the speaker samples go out one block late:
   pack_out swaps the block's final samples for the previous block's, and spk_prefill writes those into the next half
   at the start of the next block, before any heavy work. The stock pack then writes the same samples again, so a
   late pack no longer changes what plays. Costs 0.5 ms of latency. */
#ifdef DBG_DMA
static uint32_t dbg_pf_skip;
#endif
static int32_t spk_dly[24] DDRBSS;
static int spk_last_pp DDRBSS, spk_dly_ok DDRBSS;
#define SPK_HALF(h) ((volatile int32_t *)((h) ? 0x11828870u : 0x118286F0u))
COLD static void pack_out(void *frame_struct, int pingpong)
{
    int32_t *ch = *(int32_t **)((char *)frame_struct + 24);
    int i;
    for (i = 0; i < 24; i++) { int32_t t = ch[i]; ch[i] = spk_dly[i]; spk_dly[i] = t; }
    spk_last_pp = pingpong != 0;
    spk_dly_ok = 1;
#if defined(DBG_DMA) && !defined(HOST)
    /* debug: is the pack late? Stock pack 0x11815120 fills half 0 = 0x118286F0..0x11828870 or half 1 =
       0x11828870..0x118289F0 (24 samples x 16 B); the McASP TX DMA (EDMA3 PaRAM set 1 SRC) must not be inside the
       half being packed. Per status window (type 0 / 0xA50000D0): late packs, worst lateness (samples already read),
       packs; 0xA50000D1: TSC from dmr_process start to this pack, min / max */
    {
        static uint32_t late DDRBSS, worst DDRBSS, n DDRBSS, dmin DDRBSS, dmax DDRBSS, bad DDRBSS;
        uint32_t src = ((volatile const uint32_t *)0x01C04000u)[9], lo = pingpong ? 0x11828870u : 0x118286F0u;
        uint32_t d = read_tsc() - dbg_blk_t0;
        if (src >= lo && src < lo + 384u) {
            late++; if ((src - lo) / 16u + 1u > worst) worst = (src - lo) / 16u + 1u;
            if (((volatile int32_t *)lo)[0] != ch[0]) bad++;   /* late and not prefilled: a click */
        }
        if (n == 0 || d < dmin) dmin = d;
        if (d > dmax) dmax = d;
        n++;
        if (blocks % STATUS_EVERY == 250) {
            enqueue3(0, 0xA50000D0u, late, worst, n);
            enqueue3(0, 0xA50000D1u, dmin, dmax, dbg_pf_skip);
            enqueue3(0, 0xA50000D2u, bad, 0, 0);
            late = worst = n = bad = 0; dmax = 0;
        }
    }
#endif
#ifndef HOST
    ((txpack_t)0x11815120)(frame_struct, pingpong);
#endif
}
COLD static void spk_prefill(void);
COLD static void spk_prefill_tick(void)
{
    static uint32_t last DDRBSS;
    if (blocks == last) return;          /* now_ms also runs from the TX hooks and mid-block */
    last = blocks;
    spk_prefill();
}
/* block start (from now_ms): the kept samples into the half this block will pack, unless the DMA is already in it */
COLD static void spk_prefill(void)
{
#ifndef HOST
    int h = !spk_last_pp, i;
    uint32_t base = h ? 0x11828870u : 0x118286F0u, src = ((volatile const uint32_t *)0x01C04000u)[9];
    volatile int32_t *d = SPK_HALF(h);
    if (!spk_dly_ok) return;
    if (src >= base && src < base + 384u) {
#ifdef DBG_DMA
        dbg_pf_skip++;
#endif
        return;
    }
    for (i = 0; i < 24; i++) d[i * 4] = spk_dly[i];
#endif
}
#ifdef DBG_USB_SPK
#ifndef SPK_CAP_SHIFT
#define SPK_CAP_SHIFT 12
#endif
/* debug build: USB audio carries the final speaker AF (frame +24, after override, mute and beeps) instead of the
   stock input, one block late; and the hand-over dmr_process -> dmr_txpack is counted (status 0 / 0xA50000F0) */
COLD static void spk_capture(void *frame_struct, int had_valid, int pingpong)
{
    const int32_t *ch = *(int32_t **)((char *)frame_struct + 24);
    int i;
    (void)pingpong;
    for (i = 0; i < 24; i++) {                        /* top 20 bits, +24 dB: quiet passages keep their detail */
        int32_t v = ch[i] >> SPK_CAP_SHIFT;
        spk_cap[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    spk_cap_n++; dbg_tp_calls++;
    if (!had_valid && dbg_was_active) dbg_valid_miss++;   /* voice playing, but no block from dmr_process for this pack */
}
#endif
/* The voice level follows the radio's volume through the stock AF energy, which needs that band's stock AF open. In DR
   mode the stock firmware keeps it shut for signals it does not take as D-STAR or FM (YSF: silent). So the volume is also
   read directly: the stock mixer's volume byte (0x1182088C, 0..192, set by the ARM from the knob), and the gain
   measured while the AF is open is learned per volume value; with the AF shut that is used, or until learned a curve
   from measurements (2026-12-20: 6 -> 0.08, 7 -> 0.093, 73 -> 49, 127 -> 395, 192 -> 600, log-linear between). */
static float vol_learn[193] DDRBSS;
static uint32_t spk_run DDRBSS;
            /* blocks of this call with the AF open (e_af settles in ~1 s) */
float m_expf(float x);
COLD static void vol_reset(void) { int i; for (i = 0; i < 193; i++) vol_learn[i] = 0.0f; }
COLD static float vol_gain(int v)
{
    static const uint8_t pv[6] = { 0, 6, 7, 73, 127, 192 };
    static const float pl[6] = { -6.0f, -1.097f, -1.032f, 1.690f, 2.597f, 2.778f };   /* log10 gain */
    int k;
    if (v > 192) v = 192;
    if (vol_learn[v] > 0.0f) return vol_learn[v];
    if (v <= 0) return 0.0f;
    for (k = 1; k < 5 && v > pv[k]; k++) ;
    return m_expf(2.302585f * (pl[k - 1] + (pl[k] - pl[k - 1]) * (float)(v - pv[k - 1]) / (float)(pv[k] - pv[k - 1])));
}

/* Stock beeps (research/beep_mix_dstar.md): while its tone generator runs, and 20 ms after (counter 0x11826A56), the
   stock mixer sets this flag and the speaker channel is the beep alone, AF muted (D-STAR and FM alike), at the menu's beep
   volume. dmr_txpack then leaves the channel as it is, so our modes beep exactly as D-STAR does. */
#ifdef HOST
#define STOCK_TONE_ON 0
#else
#define STOCK_TONE_ON (*(volatile uint8_t *)0x11826A55u)
#endif

/* decoded voice (or silence) in place of the stock AF, scaled to its level. Returns 1 if the stock channel was
   overwritten */
COLD static int spk_override(void *frame_struct)
{
    if (trm_on || (term_call && trm_kind)) return 0;   /* host call of our modes: its audio goes through term_dec */
    {
        int32_t *ch = *(int32_t **)((char *)frame_struct + 24);
        float ea = 0, g;
        int i;
        for (i = 0; i < 24; i++) { float v = (float)(ch[i] >> 8); ea += v * v; }
        int open = AF_OPEN(spk_band & 1) != 0, v = VOL_BYTE;
        if (e_af < 0) { e_af = open ? ea : 0.0f; e_det = e_det_blk; agc_reset(); spk_run = 0; }   /* new call */
        spk_run = open ? spk_run + 1 : 0;
        if (agc_on) {                        /* speech AGC (menu 650), before the volume / AF scaling */
            agc_offset(voc_lvl == SPK_AMBE ? 0.0f : C2_AGC_DB);
            agc_block(vocbuf);
        }
        if (open && (!beep_quiet || beep_frozen > BEEP_FREEZE_MAX || e_af <= 0.0f)) e_af += 0.005f * (ea - e_af);
        e_det += 0.005f * (e_det_blk - e_det);
        g = e_det > 1.0f ? fsqrt(e_af / e_det) : 0.0f;
        if (v > 192) v = 192;
        if (open && g > 0.0f && !beep_quiet && spk_run > 4000)          /* 2 s open, no beep: learn */
            vol_learn[v] = vol_learn[v] > 0.0f ? vol_learn[v] + 0.01f * (g - vol_learn[v]) : g;
        if (!open) g = vol_gain(v);
#ifdef DBG_CLICK
        if (dbg_lastopen >= 0 && open != dbg_lastopen) dbg_toggles++;
        dbg_lastopen = open;
        if (dbg_lastg > 0.0f && g > 0.0f) {
            float r = g > dbg_lastg ? g / dbg_lastg : dbg_lastg / g;
            if (r > dbg_maxratio) dbg_maxratio = r;
            if (r > 1.1f) dbg_jumps++;
        }
        dbg_lastg = g;
#endif
        spk_gain = g;
        g *= 256.0f * SPK_TRIM * voc_lvl;
        {
            for (i = 0; i < 24; i++) {
                float v = (float)vocbuf[i] * g;
                if (v > 2147483000.0f) v = 2147483000.0f;
                if (v < -2147483000.0f) v = -2147483000.0f;
                ch[i] = (int32_t)v;
            }
            spk_valid = 0;
            return 1;
        }
    }
}

void dmr_txpack(void *frame_struct, int pingpong)
{
    uint32_t tp = read_tsc(), dtp;
    int erased = 0;
#if SPK_INJECT
    spk_valid = 0;                                      /* the voice went into the mixer's band input (inj_update) */
#else
    if (STOCK_TONE_ON == 1) spk_valid = 0;              /* the stock speaker channel is its beep alone: keep it, the
                                                          voice decoded meanwhile is dropped, as the stock does */
    else if (spk_valid) erased = spk_override(frame_struct);
    else {
        e_af = e_det = -1.0f;
        mute_update(frame_struct);
        erased = spk_mute;
    }
#endif
    if (STOCK_TONE_ON == 1) beep_quiet = BEEP_QUIET;
    else if (beep_quiet) beep_quiet = beep_quiet > BEEP_QUIET ? 0 : beep_quiet - 1;
    beep_frozen = beep_quiet ? beep_frozen + 1 : 0;
#ifdef DBG_USB_SPK
    spk_capture(frame_struct, erased, pingpong);
#endif
    dtp = read_tsc() - tp; pr_sum[3] += dtp; if (dtp > pr_max[3]) pr_max[3] = dtp;
    pack_out(frame_struct, pingpong);
}

/* Replaces the D-STAR frame decoder call inside the stock receiver 0x1180b9e0 (callp @ 0x1180bb34:
   0x118077e0(obj+4760, sp+104, obj+28, obj+32, sp+8), made only in DV mode; returns 1 when a voice frame is out).
   It runs per band: band A's object 0x11821170, band B's 0x11823C38 (state +4760). The stock DSP has a D-STAR
   receiver and an AMBE decoder context per band and mixes both bands' voice (research/dual_dstar.md), so with the
   ARM letting both bands into DV the radio hears D-STAR on A and B at once, as the TH-D75 does. A band on one of
   our digital modes skips just the decoder, which keeps the demodulator and the AF path alive (our decoded voice is
   scaled to that AF). */
typedef int (*dstar_dec_t)(void *, void *, void *, void *, void *);
int dstar_dec_a(void *st, void *out, void *p28, void *p32, void *tmp)   /* CALLP target from stock code: must stay in L2 */
{
    int b = (uintptr_t)st == 0x11823C38u + 4760u;
    if (!b && (term_call | hot_tap)) return hot_dec(st, out, p28, p32, tmp);   /* MMDVM terminal / hotspot */
    if (dstar_ok[b]) {
        n_dstar_run++;
#ifndef HOST
        {
            uint32_t t = read_tsc();
            int r = ((dstar_dec_t)0x118077e0u)(st, out, p28, p32, tmp);
            t = read_tsc() - t;
            if (t > dstar_cyc_max[b]) dstar_cyc_max[b] = t;
            if (r == 1) dstar_frames[b]++;
            return r;
        }
#endif
    } else n_dstar_skip++;
    (void)out; (void)p28; (void)p32; (void)tmp;
    return 0;
}


/* MMDVM hotspot RX: the stock receiver's single call sites for the RF header (CRC OK, A4 kind 0), end pattern (A1)
   and signal loss (A2) come here; band 0 = A. The events join our ordered queue to the host. CALLP targets must be
   in L2 (+-4 MB), which is full: the L2 entries are 4-instruction jumps (B0 is a scratch register, B3 still holds
   the caller's return address) to the C code in DDR. */
#ifndef HOST
#define L2_JUMP(name, target) \
    __asm__("    .text\n    .global " #name "\n" #name ":\n" \
            "    mvkl .s2 " #target ", b0\n    mvkh .s2 " #target ", b0\n    b .s2 b0\n    nop 5\n")
L2_JUMP(hr_hdr_w, hr_hdr_c);
L2_JUMP(hr_end_w, hr_end_c);
L2_JUMP(hr_loss_w, hr_loss_c);
#endif
COLD SMALL void hr_hdr_c(int kind, const uint8_t *h, int len, int band)
{
    if (!band && hot_mode) hr_event(1, h);
    ((void (*)(int, const void *, int, int))0x11812A00u)(kind, h, len, band);
}
COLD SMALL void hr_end_c(int band)
{
    if (!band && hot_mode) hr_event(2, 0);
    ((void (*)(int))0x1181CBE0u)(band);
}
COLD SMALL void hr_loss_c(int band)
{
    if (!band && hot_mode) hr_event(4, 0);
    ((void (*)(int))0x1181CB80u)(band);
}
/* MMDVM hotspot RX tap (research/hotspot_dsp.md §3), band A, every block: around the stock frame decoder, catch each
   new voice frame (frame-ready u32 D+3640, cleared here first: the bit SM does not run every block; soft bits at
   *(D+3608)) and each completed slow-data word (per-superframe store D+0x8BC, index D[1718], 0 = sync) */
COLD int hot_dec(void *st, void *out, void *p28, void *p32, void *tmp)
{
    uint8_t *D = (uint8_t *)st + 200;
    uint8_t on = D[1713], n = D[1715], fr = D[1718];
    volatile uint32_t *sw = (volatile uint32_t *)(D + 0x8BC + 84 * D[1729] + 4 * fr);
    int r;
    if (term_call) return term_dec(st, out);            /* terminal playback replaces band A's receiver */
    if (!dstar_ok[0]) { n_dstar_skip++; return 0; }
    *(volatile uint32_t *)(D + 3640) = 0;
    n_dstar_run++;
    r = ((dstar_dec_t)0x118077e0u)(st, out, p28, p32, tmp);
    if (r == 1) dstar_frames[0]++;
    if (*(volatile uint32_t *)(D + 3640) == 1) hr_voice(*(const int16_t **)(D + 3608));
    if (on && D[1715] < n) hr_sd(fr, *sw, D[3]);
    return r;
}

COLD static void dump_pump(void);
#ifdef TX_TAIL
COLD static void tail_pump(void);
#endif
#ifdef TX_WATCH
COLD static void watch_pump(void);
#endif

#ifdef DBG_PERIOD
/* per new block (blocks changed since the last call: now_ms also runs from the TX hooks) */
__attribute__((noinline)) COLD static void dbg_period(uint32_t t0)
{
    static uint32_t last_blk DDRBSS;
    if (blocks == last_blk) return;
    last_blk = blocks;
    if (dbg_last_t0) {
        uint32_t per = t0 - dbg_last_t0;
        if (per > dbg_per_max) dbg_per_max = per;
        if (per < dbg_per_min) dbg_per_min = per;
        if (per > 208800u) dbg_late++;
        if (per > 417600u) dbg_late3++;
    }
    dbg_last_t0 = t0;
    if (blocks % STATUS_EVERY == 0) {
        /* type 0 / 0xA50000F1: block interval max, min, late (>1.5x) | very late (>3x) << 16 */
        enqueue3(0, 0xA50000F1u, dbg_per_max, dbg_per_min, (dbg_late & 0xFFFF) | (dbg_late3 << 16));
        dbg_per_max = 0; dbg_per_min = 0xFFFFFFFFu; dbg_late = dbg_late3 = 0;
    }
}
#endif
int16_t *dmr_process(void *ring, int16_t *src)
{
    uint32_t t0, dt;
    int16_t *out = src;
    int i, b, first, busy = 0, pres[2], active, gband = -1;
    int m17b, hold;
    (void)ring;

#ifdef DBG_PROF
    prof_entry = read_tsc();
#endif
    if (!inited) init_all();
    m17b = m17_call_update();                         /* (also runs the MMDVM terminal host-frame stage, trm_tick:
                                                         L2 has no room to make the bands yield to it; see cyc_max) */
    hold = m17_tx_hold();
    t0 = read_tsc();
#ifdef DBG_PROF
    PROF_ACC(3, t0 - prof_entry);
#endif
    blocks++;
    now_ms();

    /* band channels -> int16 + energy */
    for (b = 0; b < 2; b++) {
        const int32_t *p = CHAN(b);
        float e = 0;
        if (!p) { for (i = 0; i < 24; i++) s16[b][i] = 0; e_band[b] = 0; continue; }
        /* polarity differs per band / frequency range: dmr_rx detects it (rx->pol) */
        {
            float sm = 0, var;
            for (i = 0; i < 24; i++) { int16_t v = (int16_t)(p[i] >> 16); s16[b][i] = v; e += (float)v * (float)v; sm += (float)v; }
            var = (e - sm * sm * (1.0f / 24.0f)) * (1.0f / 24.0f);
            if (var < IDLE_VAR) { if (idle_run[b] < 1000000) idle_run[b]++; } else idle_run[b] = 0;
        }
        e_band[b] = e;
    }
    /* run both receivers; owner first; one burst decode per block in total */
    first = owner >= 0 ? owner : 1;
    for (i = 0; i < 2; i++) {
        dmr_rx_t *r;
        b = i == 0 ? first : 1 - first;
        r = rxs[b];
        r->busy = 0;
        if ((idle_run[b] >= IDLE_BLOCKS && owner != b) || hold                /* squelched / off, our M17 TX on air, */
            || (!WANT_FE(b) && !WANT_NXDN(b) && !WANT_PG(b))) {                /* or nothing of ours on this channel */
            skipping[b] = 1; n_skipped[b]++;
            pres[b] = (blocks - last_sync[b]) < HOLD_BLOCKS && nsync_seen[b] != 0;
            continue;
        }
        if (skipping[b]) band_restart(b);
        r->allow_decode = !busy && m17b < 0;
        {
            uint32_t tp = read_tsc(), dtp, tc = tp, tn;
            if (WANT_FE(b)) dmr_rx_process(r, s16[b], 24);
            if (r->cach_new) {
                uint32_t ts = t0 - (uint32_t)((float)(r->t - r->cach_ts) * TSC_PER_SAMPLE);
                r->cach_new = 0;
                dl_last_tsc[b] = ts; dl_last_ms[b] = now_ms(); dl_ts2_tsc[b] = r->cach_tc ? ts : ts + TSC_PER_60MS / 2u; dl_ok[b] = 1;
            }
            tn = read_tsc(); cp_blk[0] += tn - tc; tc = tn;
            if (WANT_YSF(b)) {
                ysf_rx_block(ysfs[b]);
                if (!busy && !r->busy && m17b < 0 && ysf_rx_service(ysfs[b])) r->busy = 1;
            }
            if (WANT_P25(b)) {
                p25_rx_block(p25s[b]);
                if (!busy && !r->busy && m17b < 0 && p25_rx_service(p25s[b])) r->busy = 1;
            }
            tn = read_tsc(); cp_blk[1] += tn - tc; tc = tn;
            if (m17_on && WANT_M17(b) && m17_band(b, !busy && !r->busy && (m17b < 0 || m17b == b))) r->busy = 1;
            tn = read_tsc(); cp_blk[2] += tn - tc; tc = tn;
            if (m17b < 0 && nxdn_on && WANT_NXDN(b) && nxdn_band(b, !busy && !r->busy)) r->busy = 1;
            tn = read_tsc(); cp_blk[3] += tn - tc; tc = tn;
            if (pocsag_on && WANT_PG(b)) pocsag_rx_process(pgs[b], s16[b], 24);     /* pages also during M17 calls */
            tn = read_tsc(); cp_blk[4] += tn - tc; tc = tn;
            dtp = read_tsc() - tp; pr_sum[b] += dtp; if (dtp > pr_max[b]) pr_max[b] = dtp;
        }
        busy |= r->busy;
        if (band_syncs(b) != nsync_seen[b]) {
            nsync_seen[b] = band_syncs(b);
            last_sync[b] = blocks;
        }
        pres[b] = (blocks - last_sync[b]) < HOLD_BLOCKS && nsync_seen[b] != 0;
    }
    if (owner >= 0 && (blocks - last_frame[owner]) > HOLD_BLOCKS) owner = -1;

    {
        uint32_t tp = read_tsc(), dtp;
        voc_lvl = c2_mode ? C2_LVL : SPK_AMBE;  /* IMBE (P25) plays through xombe at AMBE+2's level */
        if (c2_mode) active = c2_speaker(busy);
        else active = voc_block(vocbuf, busy);
        dtp = read_tsc() - tp; pr_sum[2] += dtp; if (dtp > pr_max[2]) pr_max[2] = dtp;
    }

    /* speaker: decoded voice (or silence) while DMR is present or playing */
#ifdef DBG_USB_SPK
    if (spk_valid && dbg_was_active) dbg_valid_lost++;   /* last block's voice was never packed */
    dbg_was_active = active;
#endif
    if (pres[0] || pres[1] || active) {
        if (!active) for (i = 0; i < 24; i++) vocbuf[i] = 0;
        gband = owner >= 0 ? owner : (pres[1] ? 1 : 0);
        e_det_blk = e_band[gband];
        spk_band = gband;
        spk_valid = 1;
    } else {
        spk_valid = 0;
    }
#ifdef DBG_PROF
    { uint32_t tq = read_tsc();
#endif
#if SPK_INJECT
    inj_update(gband);
#endif
#ifdef DBG_PROF
    PROF_ACC(0, read_tsc() - tq); tq = read_tsc();
#endif
#ifndef HOST
    ann_poll(pres[ann_band]);
#endif
#ifdef DBG_PROF
    PROF_ACC(1, read_tsc() - tq); }
#endif

    dt = read_tsc() - t0;
    if (dt > cyc_max) cyc_max = dt;
    cyc_sum += dt;
    cp_account();
    if (DMR_STATUS && blocks % STATUS_EVERY == 0) status_tick(t0, pres[0], pres[1]);
    if (blocks % STATUS_EVERY == 500) dbgctl_read();
    if ((blocks & 255) == 128) rxmode_read();      /* ~130 ms after a channel change */
    if (DMR_STATUS) dump_pump();
#ifdef TX_TAIL
    if (DMR_STATUS) tail_pump();
#endif
#ifdef TX_WATCH
    if (DMR_STATUS) watch_pump();
#endif

#ifdef DMR_TAP_BAND
    /* debug: USB carries the internal discriminator channel of band DMR_TAP_BAND */
    for (i = 0; i < 24; i++) outbuf[i] = s16[DMR_TAP_BAND][i];
    out = outbuf;
#endif
#ifdef DBG_USB_SPK
    for (i = 0; i < 24; i++) outbuf[i] = spk_cap[i];
    if (spk_cap_n == 0) dbg_tp_zero++; else if (spk_cap_n > 1) dbg_tp_multi++;
    spk_cap_n = 0;
    out = outbuf;
#endif
    /* status packet transmitter (USB only) */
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
#ifdef DBG_PROF
    {   /* tail: after dt (cp_account, status, rxmode_read, dump_pump, packet bits); whole: entry to here */
        uint32_t te = read_tsc();
        PROF_ACC(2, te - t0 - dt);
        PROF_ACC(4, te - prof_entry);
    }
#endif
    return out;
}

/* ---------------- DMR transmit (FM mode) ----------------
 * entry.S dmr_txmod replaces the TX dispatcher's call to the analog FM chain
 * 0x118067c0 (site 0x1180bd8c, runs only while transmitting in FM mode) and
 * calls dmr_txmod_c on a private stack. The stock chain still runs (keeps its
 * state); then, for a DMR transmission, its 24 output samples are replaced by
 * the DMR baseband (the dispatcher negates them into the modulator buffer
 * 0x118273C0, gain/shift 0x11826870, no filtering after).
 *
 * Test build: the first TX_SWEEP transmissions after power-on are DMR (group
 * call TX_DST from TX_SRC, CC 1, both slots, 0.6 s buzz / 0.6 s silence
 * pattern), stepping through amplitude/polarity settings; later
 * transmissions are plain FM (only the stock peak level is measured).
 */
#ifndef TX_SRC
#define TX_SRC   0u                        /* no default: the radio's own DMR ID (menu 993), else no DMR */
#endif
#ifndef TX_DST
#define TX_DST   9990u
#endif
#ifndef TX_FLCO
#define TX_FLCO  0                        /* 0 = group call, 3 = unit-to-unit (private) call */
#endif
#ifndef TX_SWEEP
#define TX_SWEEP 8
#endif
#ifndef TX_MODES
#define TX_MODES 2                        /* bit 0 = FM, bit 1 = DV transmissions become DMR */
#endif
#ifndef TX_WAKE
#define TX_WAKE 40                        /* wake-up CSBKs (x dup 2 x 30 ms = 2.4 s): spans a full hotspot mode scan */
#endif
#ifndef TX_NHDR
#define TX_NHDR 10                        /* voice LC headers: a duplex hotspot hears us patchily while it transmits */
#endif
#ifndef TX_DUP
#define TX_DUP 1                          /* 1 = one slot (whichever the hotspot's phase gives), 2 = both slots */
#endif
#ifndef TX_SHIFT_SYMS
#define TX_SHIFT_SYMS (tx_slot == 1 ? 234 : 108)                 /* dup 1: symbols of carrier between the wake-up and the header (see dmr_tx.h).
                                             Calibrated 2026-12-13 (TX_SHIFT_SWEEP=36, MMDVM_HS Dual Hat v1.6.5, MMDVMHost 20240210, Pi Zero W):
                                             0 none, 36 TS2 marginal, 72 none, 108 TS2, 144/180 none, 216 TS1, 252 TS1.
                                             (Dec 2026 on v1.6.1: TS2 0-72, TS1 180-252.) Blind timing: depends on the hotspot's latency */
#endif
#ifdef TX_SHIFT_SWEEP                     /* calibration: key-up n uses (n-1) % 8 x TX_SHIFT_SWEEP symbols */
#define TX_SHIFT_OF(s) ((s) * TX_SHIFT_SWEEP)
#else
#define TX_SHIFT_OF(s) TX_SHIFT_SYMS
#endif
#ifndef TX_IDLE_FILL
#define TX_IDLE_FILL 1                    /* DMR Simplex: the 30 ms between our bursts carries DMR Idle bursts (our CC)
                                             instead of bare carrier, which an openSPOT3 decodes as random colour codes
                                             (issue #15). The TH-D74 can't key its PA per burst as a DMO MS does */
#endif
#ifndef TX_SLOT
#define TX_SLOT 2                         /* timeslot for the call (default; the UR field can choose, see txcfg) */
#endif
static int tx_slot = TX_SLOT;

/* DMR TX target chosen on the radio: the ARM (dmr/arm/ui.c) parses the PTT band's UR call ("TG91", "PC9990",
   "P3166650/1", ...) and publishes it in free shared RAM; read at each DV key-up. UR not a DMR target -> the
   key-up stays stock D-STAR. No block (older ARM firmware) -> the compile-time TX_DST / TX_FLCO / TX_SLOT. */
#define TXCFG_ADDR  0x80001F80u
#define TXCFG_MAGIC 0x54524D44u           /* "DMRT" */
typedef struct { uint32_t magic, mode, dst, src, seq; char call[12]; } txcfg_t;   /* mode bit 31: menu 997
                                             "DMR Hotspot" = Simplex (no walk) */
                                          /* mode: kind | flco << 8 | slot << 16 | cc << 24; kind 0 D-STAR, 1 DMR,
                                             2 YSF (dst = DG-ID); call = MY callsign (8, space padded) */
static txcfg_t txcfg;

/* Tier III: switch the MS on / off with the channel, keep its ID and TG current, run its timers. Receive only so
   far: nothing is sent (t3_ms_poll is not called) */
COLD static int txcfg_read(void);
#ifndef HOST
COLD static int mb_send(uint8_t cmd, const uint8_t *payload, int len);
#endif
/* the status the ARM shows after a Tier III channel's label (ui.c t3_msg): sent on a change, class 0 cmd 0x68 */
static uint8_t t3_st_sent[2] DDRBSS;
COLD static void t3_status(int b, uint32_t ms)
{
    const t3_ms_t *m = &t3m[b];
    uint8_t st, p[2];
    if (!t3_on[b]) st = 0;
    else if (!m->have_aloha || ms - m->aloha_ms > 3000u) st = 1;
    else if (m->state == T3_PAYLOAD) st = 4;
    else if (m->reg) st = 3;
    else if (m->cur == T3_DO_NONE && (m->result == T3_RES_FAIL || m->result == T3_RES_NOANSWER)) st = 5;
    else st = 2;
    if (st == t3_st_sent[b] && (st || !t3_want[b])) return;
    p[0] = (uint8_t)b; p[1] = st;
#ifndef HOST
    if (mb_send(0x68, p, 2)) t3_st_sent[b] = st;
#else
    t3_st_sent[b] = st;
#endif
}
/* write DSP data back from L1D to memory, so the ARM (display, debug peeks) sees it */
COLD static void l1d_wb(const volatile void *p, uint32_t bytes)
{
#ifndef HOST
    volatile uint32_t *l1dwbar = (volatile uint32_t *)0x01844040u, *l1dwwc = (volatile uint32_t *)0x01844044u;
    int w;
    *l1dwbar = (uint32_t)(uintptr_t)p; *l1dwwc = (bytes + 3u) / 4u;
    for (w = 0; w < 10000 && *l1dwwc; w++) ;
#else
    (void)p; (void)bytes;
#endif
}
static uint32_t t3_blk DDRBSS;
COLD static void t3_wb_more(void);
COLD SMALL static void t3_tick(void)
{
    int b;
    uint32_t ms = now_ms();
    if (!t3_want[0] && !t3_want[1] && !t3_on[0] && !t3_on[1] && !t3_st_sent[0] && !t3_st_sent[1]) return;
    t3_blk++;
    if (t3_blk % 2000u == 1u) txcfg_read();        /* our DMR ID (TXCFG is otherwise read only at key-up) */
    if (t3_blk % 200u == 0u) { l1d_wb(t3m, sizeof t3m); l1d_wb(t3_log, sizeof t3_log); l1d_wb(&t3_log_n, 4); t3_wb_more(); }
    for (b = 0; b < 2; b++) {
        /* our ID: TXCFG's source (menu 993, or the Tier III channel's own "ID..." word) when TXCFG is this band's
           channel; a band that is not the PTT band keeps the ID it has */
        uint32_t id = txcfg.src & 0xFFFFFFu;
        if (t3_on[b] && !(txcfg.dst == t3_tg[b] && (((txcfg.mode >> 8) & 0xFF) == 3) == t3_priv[b])) id = t3m[b].id;
        if (t3_want[b] && (!t3_on[b] || t3m[b].id != id)) {
            t3_ms_init(&t3m[b], id, t3_tg[b], read_tsc());
            rxs[b]->csbk_cb = on_csbk;
            t3_on[b] = 1;
        } else if (!t3_want[b] && t3_on[b]) {
            rxs[b]->csbk_cb = 0;
            t3_on[b] = 0;
        }
        if (t3_on[b]) {
            t3_ms_set_target(&t3m[b], t3_tg[b], t3_priv[b], ms);
            t3_ms_tick(&t3m[b], ms);
        }
        if (t3_blk % 200u == 100u) t3_status(b, ms);
    }
}
COLD static int txcfg_read(void)
{
#ifndef HOST
    volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint32_t *m = (const volatile uint32_t *)TXCFG_ADDR;
    int w;
    *l1dibar = TXCFG_ADDR; *l1diwc = 16;          /* invalidate the 64 B in L1D */
    for (w = 0; w < 10000 && *l1diwc; w++) ;
    txcfg.magic = m[0]; txcfg.mode = m[1]; txcfg.dst = m[2]; txcfg.src = m[3]; txcfg.seq = m[4];
    for (w = 0; w < 12; w++) txcfg.call[w] = ((const volatile char *)(m + 5))[w];
#else
    {   /* host simulation: hook_sim fills sim_txcfg (SIM_TXCFG) */
        extern uint32_t sim_txcfg[8];
        int w;
        txcfg.magic = sim_txcfg[0]; txcfg.mode = sim_txcfg[1]; txcfg.dst = sim_txcfg[2]; txcfg.src = sim_txcfg[3]; txcfg.seq = sim_txcfg[4];
        for (w = 0; w < 12; w++) txcfg.call[w] = ((const char *)(sim_txcfg + 5))[w];
    }
#endif
    return txcfg.magic == TXCFG_MAGIC;
}
#ifndef TX_DL_OFS
#define TX_DL_OFS 216                     /* symbols: our TS2 burst start after the downlink TS2 sync end (mod 288);
                                             calibrated (cal2): 180-252 -> TS2, 36-108 -> TS1, 0 / 144 slot edges */
#endif
#ifndef TX_B_MS
#define TX_B_MS 6000                      /* downlink heard within this: hotspot still in DMR mode, not scanning */
#endif
#ifndef TX_B_WAKE
#define TX_B_WAKE TX_WAKE                 /* wake-up CSBKs then. A short one fails: MMDVMHost's DMR ModeHang (10 s
                                             after the last call) is not restarted by the wake-up CSBK, so the hotspot
                                             can drop to idle just after activating; a full wake-up re-activates it */
#endif
#ifndef TX_B_SHIFT
#define TX_B_SHIFT 36                     /* cal3: 0 -> TS2, 216 -> TS1, same as from idle */
#endif
#ifndef TX_DL_LIVE_MS
#define TX_DL_LIVE_MS 300                 /* downlink heard this recently at DMR start = hotspot still transmitting */
#endif
#ifndef TX_HOLD_MAX
#define TX_HOLD_MAX 600u                  /* blocks (300 ms): longest hold of the stock end flag */
#endif
#define TX_GAP_CYC 2800000u               /* 20 ms at 139.2 MHz without a call = new transmission */
#ifdef TX_CAL
static const float tx_amp_tab[8] = { 7000, 7000, 7000, 7000, 7000, 7000, 7000, 7000 };
#else
static const float tx_amp_tab[8] = { 2000, 2000, 2900, 2900, 4000, 4000, 5500, 5500 };
#endif
static dmr_tx_t dtx DDRBSS;

/* YSF TX (UR "YSF"/"YSFnn"): V/D mode 2, same transcoded voice as DMR, no slot timing */
#ifndef TX_YSF_NHDR
#define TX_YSF_NHDR 10                    /* header frames (100 ms each): let a mode-scanning hotspot catch the call */
#endif
#ifndef TX_YSF_NTERM
#define TX_YSF_NTERM 1                    /* terminator frames (the stock end flag is held at most TX_HOLD_MAX) */
#endif
#ifndef TX_YSF_DEV
#define TX_YSF_DEV (2700.0f / 1944.0f)    /* YSF outer symbol +-2700 Hz (inner +-900, MMDVM_HS ADF7021 "+1 symb
                                             900 Hz" with matching slicer thresholds) vs DMR +-1944 Hz */
#endif
#ifndef TX_YSF_GAIN_DB
#define TX_YSF_GAIN_DB (-12.0f)           /* below DMR: YSF radios play the same AMBE+2 frame louder. Measured 2026-12-20
                                             (xombe decode, active speech level, same speaker): a Yaesu radio's own DN
                                             -32.7 dBFS, our YSF at -9 dB -30.2 dBFS at the hotspot -> -12 dB */
#endif
static ysf_tx_t ytx DDRBSS;

/* NXDN TX (UR "NXnnn" / "NXPCnnn"): NXDN48 conventional, same transcoded AMBE+2 voice as DMR */
#ifndef TX_NXDN_NPRE
#define TX_NXDN_NPRE 120                  /* preamble symbols (50 ms) */
#endif
#ifndef TX_NXDN_NHDR
#define TX_NXDN_NHDR 10                    /* header frames (80 ms each): a mode-scanning hotspot needs time to lock */
#endif
#ifndef TX_NXDN_NTERM
#define TX_NXDN_NTERM 2
#endif
#ifndef TX_NXDN_DEV
#define TX_NXDN_DEV (1050.0f / 1944.0f * 1050.0f / 1150.0f)   /* NXDN48 outer +-1050 Hz (inner +-350) vs DMR +-1944 Hz;
                                          HackRF: the plain ratio gave 1150 Hz on air (2026-12-11) */
#endif
static nxdn_tx_t ntx DDRBSS;

/* M17 TX (UR "M17..."): Codec2 3200 from the 16 kHz mic stream, encoded during the key-up (c2s encoder) */
#ifndef TX_M17_NPRE
#define TX_M17_NPRE 5                     /* preamble frames (40 ms each): time for a mode-scanning hotspot */
#endif
#ifndef TX_M17_DEV
#define TX_M17_DEV (2400.0f / 1944.0f)    /* M17 outer symbol +-2400 Hz vs DMR +-1944 Hz */
#endif
#ifndef TX_M17_NLSF
#define TX_M17_NLSF 1                     /* LSF frames (repeats: see m17_tx.h n_lsf) */
#endif
#ifndef TX_M17_NLEAD
#define TX_M17_NLEAD 8                    /* silent stream frames before the voice (m17_tx.h n_lead): the hotspot
                                             (MMDVMHost) often loses the LSF and joins by late entry (2026-12-11) */
#endif
#define TX_HOLD_MAX_M17 2400u             /* blocks (1.2 s): after PTT release the queued speech drains first */
static int m17_drain;                     /* PTT released: no new mic audio; stop once the encoder queue is empty */
static m17_tx_t mtx DDRBSS;

/* P25 TX (UR "P25nnn"): preamble, HDU, LDU1/LDU2, TDUs; the voice is the stock D-STAR encoder's model
   re-quantized as IMBE (vocoder/imbe_enc.c), group call from the DMR ID, NAC 0x293 (MMDVMHost default) */
#ifndef TX_P25_NPRE
#define TX_P25_NPRE 240                   /* preamble symbols (50 ms, as MMDVM's default TX delay) */
#endif
#ifndef TX_P25_NTERM
#define TX_P25_NTERM 2
#endif
#ifndef TX_P25_DEV
#define TX_P25_DEV (1800.0f / 1944.0f)    /* C4FM outer symbol +-1800 Hz vs DMR +-1944 Hz */
#endif
#ifndef TX_P25_GAIN
#define TX_P25_GAIN 1.0f                  /* D-STAR model -> IMBE magnitudes (host, mic captures: level -0.2 dB) */
#endif
static p25_tx_t ptx DDRBSS;
static const float *tx_in;                /* dmr_txmod_dv_c's 16 kHz input (candidate mic source) */
static uint32_t m17e_cyc_max[6];          /* encoder stage cost: dft, nlp, refine, voicing, lsps, pack */
static uint32_t mic_pk[3];                /* peak |x| x 32768 per candidate source: tx in, 0x11827370, 0x11827390 */

static int tx_kind = 1;                   /* this key-up: 1 DMR, 2 YSF, 3 NXDN, 4 M17, 5 P25 */
COLD static void tx_stop_cur(void)
{
    if (tx_kind == 2) ysf_tx_stop(&ytx); else if (tx_kind == 3) nxdn_tx_stop(&ntx);
    else if (tx_kind == 5) p25_tx_stop(&ptx);
    else if (tx_kind == 4) m17_drain = 1;     /* queued speech first (m17_tx_voice stops when it runs dry) */
    else dmr_tx_stop(&dtx);
}
COLD static int tx_cur_idle(void)
{
    return tx_kind == 2 ? ytx.phase == YSF_TX_IDLE : tx_kind == 3 ? ntx.phase == NXDN_TX_IDLE
         : tx_kind == 4 ? mtx.phase == M17_TX_IDLE : tx_kind == 5 ? ptx.phase == P25_TX_IDLE : dtx.phase == DMR_TX_IDLE;
}
COLD static int tx_cur_done(void)
{
    return tx_kind == 2 ? ytx.phase == YSF_TX_DONE : tx_kind == 3 ? ntx.phase == NXDN_TX_DONE
         : tx_kind == 4 ? mtx.phase == M17_TX_DONE : tx_kind == 5 ? ptx.phase == P25_TX_DONE : dtx.phase == DMR_TX_DONE;
}
COLD static int tx_cur_finished(void)          /* last frame / burst fully sent */
{
    if (tx_kind == 2) return ytx.phase == YSF_TX_DONE && !ytx.live;
    if (tx_kind == 3) return ntx.phase == NXDN_TX_DONE && !ntx.live;
    if (tx_kind == 4) return mtx.phase == M17_TX_DONE && !mtx.live;
    if (tx_kind == 5) return ptx.phase == P25_TX_DONE && !ptx.live;
    return dtx.phase == DMR_TX_DONE && !dtx.unit_live;
}

/* Slot placement. A duplex hotspot defines its slots from its own transmit timing; the TH-D74 cannot hear it
   while transmitting, so (1) if the downlink was heard just before key-up (hotspot still transmitting), our
   bursts are phased against that downlink's TS2 bursts and the wake-up is skipped; (2) otherwise the wake-up
   CSBKs start the hotspot's slot clock a fixed delay after the one it decodes, and the bursts after the
   wake-up are shifted by shift_syms (calibrated against an MMDVM_HS Dual Hat on Pi-Star, see dmr_tx.h). */
#ifndef TX_OWN_MS
#define TX_OWN_MS 1000                    /* our own DMR TX ended this recently with no downlink heard since: the
                                             D74 had no time to re-sync, assume the hotspot is still transmitting */
#endif
#ifdef TX_WAKE_SWEEP                      /* calibration: wake-up key-up n uses wk_tab[n % 4] CSBKs */
static const int wk_tab[4] = { 40, 8, 40, 16 };
#endif
/* Walk the repeater (DMR, one PTT press), as commercial radios do: when no downlink was heard just before the
   key-up, send a short wake-up (BS_Dwn_Act CSBKs), have the ARM drop the transmitter back to receive while PTT is
   still held, listen for the hotspot's downlink, then have the ARM key again (talk-permit beep) and send the call
   phased against that downlink. No answer: wake again, up to WALK_TRIES times, then the ARM gives the deny beep
   and ends the transmission. ARM side: dmr/arm/walk.c (DSP->ARM cmd 0x60 {op}, ARM status at WALK_ADDR). */
#ifndef WALK
#ifdef HOST
#define WALK 0
#else
#define WALK 1
#endif
#endif
#ifndef WALK_WAKE
#define WALK_WAKE 6                       /* wake-up CSBKs (60 ms each) per attempt */
#endif
#ifndef WALK_LISTEN_MS
#define WALK_LISTEN_MS 1000               /* listen for the downlink after the drop; the Dual Hat answered within 40 ms */
#endif
#ifndef WALK_TRIES
#define WALK_TRIES 6
#endif
#define WALK_REQ_MS  20                   /* requests to the ARM repeat at this interval until they take effect */
#define WALK_KEY_MS  1500                 /* re-key not seen by then: give up */
#define WALK_ADDR    0x80001FF0u          /* ARM status: magic, rel | dv_sub << 8 | ptt << 16 | sm1 << 24, ... */
#define WALK_MAGIC   0x4B4C4157u
enum { W_OFF, W_WAKE, W_DROP, W_LISTEN, W_PERMIT, W_KEY, W_REWAKE, W_FAIL, W_TALK,
       W_T3AUTO, W_T3REQ, W_T3WAIT, W_T3REKEY };     /* Tier III (t3_tx_tick): an unprompted burst; PTT's request burst,
                                                        then waiting for the grant with PTT held; a re-key to resend */
#ifndef WALK_BEEP_MS
#define WALK_BEEP_MS 200                  /* talk-permit beep (request -> amp on ~30 ms -> 50 ms tone) before the
                                             re-key: TX on cancels it */
#endif
enum { WOP_POLL, WOP_DROP, WOP_KEY, WOP_PERMIT, WOP_FAIL, WOP_KICK, WOP_TALK, WOP_T3KEY, WOP_T3DROP };
static int walk_st DDRBSS, walk_try DDRBSS, walk_b DDRBSS;
static uint32_t walk_t0 DDRBSS, walk_req DDRBSS, walk_n[7] DDRBSS;

/* pre_syms that put our first burst on slot TX_SLOT, given a downlink TS2 reference */
COLD static void tx_phase(uint32_t ref, uint32_t now)
{
    int32_t ofs = TX_DL_OFS + (tx_slot == 1 ? 144 : 0), d;
#ifdef TX_DL_SWEEP
    ofs += (int32_t)(dl_cal_n % 8u) * TX_DL_SWEEP;
    tx_al_n = dl_cal_n++;
#endif
    d = (int32_t)(ref + (uint32_t)((float)ofs * TSC_PER_SYM) - now) % (int32_t)TSC_PER_60MS;
    if (d < 0) d += (int32_t)TSC_PER_60MS;
    dtx.pre_syms = (int)((float)d * (1.0f / TSC_PER_SYM)) % 288;
    dtx.n_wake = 0;
    tx_al_pre = (uint32_t)dtx.pre_syms;
}
#if WALK
/* Tier III key-ups (t3.c; ARM walk.c ops 7 / 8). The band of a DMR group call key-up to a Tier III channel's TG */
static int t3_txb DDRBSS, t3_auto DDRBSS, t3_pdu_kind DDRBSS;   /* t3_auto: 1 = key asked of the ARM, 2 = on air */
static uint8_t t3_pdu[10] DDRBSS;
static uint32_t t3_req_ms DDRBSS, t3_wait_ms DDRBSS;
uint32_t t3_tx_n[8] DDRBSS;                     /* debug: auto keys asked, auto sent, auto missed, PTT requests sent,
                                                   grants -> talk, hang talk, denied, failed */
/* turnaround: the ARM's drop request goes t3_tune[0] ms before the burst's end (0 = T3_DROP_LEAD), so the radio is
   back on receive for the site's answer (C_ACKD 6 slots = 180 ms after our slot's start). t3_tune is written by the
   debug port (ZW) and re-read every second; t3_tm: the last 8 key-ups {render start, burst end, first drop request,
   TX end, first CSBK after, lead} in ms */
#ifndef T3_DROP_LEAD
#define T3_DROP_LEAD 1000                 /* ms before the burst's end: at once (the release is held until it is out) */
#endif
/* the stock key-up cannot end before its D-STAR header is out (~233 ms after our render starts, measured
   2027-01-01): the CSBK goes in the last TSCC slot ending by then, so the radio unkeys right after it */
#ifndef T3_BURST_END
#define T3_BURST_END 200
#endif
volatile int32_t t3_tune[16] DDRBSS __attribute__((aligned(64)));   /* one whole L1D line: it is invalidated */
uint32_t t3_tm[8][6] DDRBSS;
static uint32_t t3_tmi DDRBSS, t3_end_ms DDRBSS, t3_drop_ms DDRBSS;
static int t3_wait_rx DDRBSS;
COLD static int32_t t3_lead(void) { return t3_tune[0] ? t3_tune[0] : T3_DROP_LEAD; }
COLD static void t3_mark(uint32_t ms)              /* a CSBK key-up renders from now: its burst ends after pre + 144 symbols */
{
    uint32_t *r = t3_tm[++t3_tmi & 7u];
    int32_t end = t3_tune[1] ? t3_tune[1] : T3_BURST_END;
    if (dtx.pdu)                                     /* later frames: as close to the stock's earliest TX end as fits */
        while ((int32_t)((dtx.pre_syms + 288 + DMR_TX_UNIT_SYMS) * 5 / 24) <= end) dtx.pre_syms += 288;
    t3_end_ms = ms + (uint32_t)(dtx.pre_syms + DMR_TX_UNIT_SYMS) * 5u / 24u;
    t3_drop_ms = 0;
    r[0] = ms; r[1] = t3_end_ms; r[2] = r[3] = r[4] = 0; r[5] = (uint32_t)t3_lead();
}
COLD static int t3_band_tx(void)
{
    int b;
    uint32_t flco = (txcfg.mode >> 8) & 0xFF;
    if ((txcfg.mode & 0xFF) != 1 || (flco != 0 && flco != 3)) return -1;
    for (b = 0; b < 2; b++) if (t3_on[b] && t3_tg[b] == txcfg.dst && t3_priv[b] == (flco == 3)) return b;
    return -1;
}
/* a private call's caller ends it with P_MAINT DISCON (N_Maint = 4) after the terminators: the site frees the channel
   at once, for the reply (BrandMeister's parrot answers ~1 s after the call, and waits at most 2 s for the channel) */
static uint8_t t3_maint_pdu[10] DDRBSS;
COLD static void t3_call_tail(int b)
{
    if (!t3_priv[b]) return;
    t3_maint(t3_maint_pdu, 0, T3_TSI, t3m[b].id);
    dtx.tail = t3_maint_pdu; dtx.n_tail = 4;
}
COLD static int walk_user_holds(void);
/* a key-up on a Tier III channel: returns 1 when it set up dtx (no walk, no wake-up) */
COLD SMALL static int t3_keyup(uint32_t now, uint32_t ms)
{
    int b = t3_band_tx(), r;
    if (b < 0) return 0;
    dtx.n_wake = 0; dtx.pdu = 0; dtx.csbk_only = 0; dtx.tail = 0; dtx.n_tail = 0;
    t3_txb = b; tx_al_mode = 6;
    if (t3m[b].id) dtx.src = t3m[b].id;                      /* the registered ID (the channel's own, or menu 993) */
    if (walk_st == W_KEY) {                                  /* the grant came: our call on TS2 */
        tx_slot = 2; tx_phase(dl_ts2_tsc[b], now); walk_st = W_TALK; t3_tx_n[4]++; t3_call_tail(b);
        return 1;
    }
    if (t3_auto == 1 && walk_user_holds()) t3_auto = 0;     /* the user pressed PTT first: their key-up (the pending
                                                                burst goes out in it, then the call request) */
    if (t3_auto == 1) {                                      /* the burst we asked the ARM to key for */
        tx_slot = t3_pdu_kind == T3_TX_PAYLOAD ? 2 : 1; tx_phase(dl_ts2_tsc[b], now);
        dtx.pdu = t3_pdu; dtx.n_wake = 1; dtx.csbk_only = 1; dtx.n_term = 0;
        t3_auto = 2; walk_st = W_T3AUTO; t3_mark(ms);
        return 1;
    }
    if (walk_st != W_T3REKEY) {                              /* the user's PTT */
        r = t3_ms_ptt(&t3m[b], ms);
        if (r != T3_PTT_WAIT && t3_pdu_kind) { t3_ms_unsent(&t3m[b], ms); t3_pdu_kind = 0; }   /* a pending burst: later */
        if (r == T3_PTT_TALK) { tx_slot = 2; tx_phase(dl_ts2_tsc[b], now); walk_st = W_TALK; t3_tx_n[5]++; t3_call_tail(b); return 1; }
        if (r == T3_PTT_DENY) { dtx.csbk_only = 1; dtx.n_term = 0; walk_st = W_FAIL; t3_tx_n[6]++; return 1; }
        t3_wait_ms = ms;
    }
    /* send what the MS wants now (the call request, or a registration first), or nothing and wait */
    if (!t3_pdu_kind) t3_pdu_kind = t3_ms_poll(&t3m[b], ms, t3_pdu);
    if (t3_pdu_kind) {
        tx_slot = t3_pdu_kind == T3_TX_PAYLOAD ? 2 : 1; tx_phase(dl_ts2_tsc[b], now);
        dtx.pdu = t3_pdu; dtx.n_wake = 1; t3_tx_n[3]++;
    }
    t3_mark(ms);
    dtx.csbk_only = 1; dtx.n_term = 0; walk_st = W_T3REQ;   /* no terminators if cut short */
    return 1;
}
#endif
COLD SMALL static void tx_align(void)
{
    uint32_t now = read_tsc(), ms = now_ms();
#if WALK
    if (t3_keyup(now, ms)) { tx_al_blk = ms; own_ok = 0; return; }
#endif
    int b = (dl_ok[1] && (!dl_ok[0] || (int32_t)(dl_last_ms[1] - dl_last_ms[0]) > 0)) ? 1 : 0;
    uint32_t age = ms - dl_last_ms[b];
    int heard_since_own = own_ok && dl_ok[b] && (int32_t)(dl_last_ms[b] - own_end_ms) > 0;
    tx_al_mode = 0; tx_al_pre = 0; tx_al_age = dl_ok[b] ? age : 0xFFFFFFFFu; dtx.pre_syms = 0; tx_al_blk = ms; tx_al_n = 0;
    if (dl_ok[b] && age < TX_DL_LIVE_MS) {
        /* (1) hotspot still transmitting: phase against its TS2 bursts, no wake-up */
        tx_phase(dl_ts2_tsc[b], now);
        tx_al_mode = 1;
    } else if (own_ok && !heard_since_own && ms - own_end_ms < TX_OWN_MS) {
        /* (3) quick re-key after our own call: the hotspot we activated keeps our phase */
        tx_phase(own_ts2_tsc, now);
        tx_al_mode = 3; tx_al_age = ms - own_end_ms;
    } else if (dl_ok[b] && age < TX_B_MS) {
        /* (2) hotspot idle but still in DMR mode (TXHang < ModeHang): full wake-up, its own shift */
        int sh = tx_slot == 1 ? TX_B_SHIFT + 180 : TX_B_SHIFT;
#ifdef TX_B_SWEEP
        sh = (int)(b_cal_n % 8u) * TX_B_SWEEP;
        tx_al_n = b_cal_n++;
#endif
        dtx.n_wake = TX_B_WAKE; dtx.shift_syms = sh % 288;
        tx_al_pre = (uint32_t)dtx.shift_syms;
        tx_al_mode = 2;
    }
    /* (0) otherwise: full wake-up (outlasts a multi-mode scan), shift_syms from the key-up settings */
#if WALK
    if (walk_st == W_KEY) {
        /* our re-key after the downlink answered the walk: phase against it */
        tx_phase(dl_ts2_tsc[walk_b], now);
        tx_al_mode = 5; walk_st = W_TALK;                         /* the ARM watches the release (WOP_TALK) */
    } else if (dtx.n_wake && !(txcfg.mode >> 31)) {
        /* a wake-up is due: walk instead (short wake-up, then the ARM drops us to receive). Menu 997 "DMR Hotspot"
           = Simplex: the blind wake-up below (a simplex hotspot never answers) */
        if (walk_st != W_REWAKE) walk_try = 0;
        walk_try++;
        dtx.n_wake = 1000; dtx.shift_syms = 0; walk_st = W_WAKE;
        tx_al_mode = 4;
    } else if (walk_st != W_OFF) walk_st = W_OFF;
#endif
#ifdef TX_WAKE_SWEEP
    if (dtx.n_wake) { dtx.n_wake = wk_tab[wk_cal_n % 4u]; tx_al_n = wk_cal_n++; }
#endif
    if (!tx_al_pre && dtx.n_wake) tx_al_pre = (uint32_t)dtx.shift_syms;
    tx_al_mode |= (tx_al_n & 0xF) << 4 | (uint32_t)(dtx.n_wake & 0xFF) << 8;   /* status word: mode | calib << 4 | wake << 8 | pre << 16 */
#if WALK
    if (walk_st == W_WAKE) { own_ok = 0; return; }   /* a wake-up only: no call phase to remember */
#endif
    /* the first header starts pre + n_wake x 288 + shift symbols from now; back out the downlink TS2 reference
       that this burst position corresponds to, for a quick re-key (3) */
    {
        uint32_t syms = (uint32_t)dtx.pre_syms + (uint32_t)dtx.n_wake * 288u + (dtx.n_wake && dtx.dup == 1 ? (uint32_t)dtx.shift_syms : 0u);
        int32_t ofs = TX_DL_OFS + (tx_slot == 1 ? 144 : 0);
        own_ts2_tsc = now + (uint32_t)((float)((int32_t)(syms % 288u) - ofs + 288) * TSC_PER_SYM);
        own_end_ms = ms; own_ok = 1;
    }
}
uint32_t dmr_txstack[4096] HISTACK  /* 16 KB: the transcoder keeps ~1.5 KB model structs on the stack */
#ifndef HOST
    __attribute__((aligned(8)))
#endif
    ;
static uint32_t tx_last_tsc, tx_vf, tx_rel_units, tx_rel_bursts;
#ifdef HOST
int sim_release;
#endif
static int tx_on;
typedef void (*fm_chain_t)(void *obj, int16_t *out, void *in, int flag);

#if WALK
static uint32_t walk_arm[4] DDRBSS;
COLD SMALL static void walk_read(void)
{
    volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint32_t *m = (const volatile uint32_t *)WALK_ADDR;
    int w;
    *l1dibar = WALK_ADDR; *l1diwc = 4;
    for (w = 0; w < 10000 && *l1diwc; w++) ;
    for (w = 0; w < 4; w++) walk_arm[w] = m[w];
}
COLD SMALL static int walk_send(int op)
{
    uint8_t p[4];
    p[0] = (uint8_t)op; p[1] = (uint8_t)walk_st; p[2] = (uint8_t)walk_try; p[3] = (uint8_t)walk_b;
    if (!mb_send(0x60, p, 4)) return 0;
    walk_n[op]++;
    return 1;
}
/* the user has let go of PTT: the ARM's flag */
COLD static int walk_released(void)
{
    return walk_arm[0] == WALK_MAGIC && (walk_arm[1] & 0xFFu);
}
/* the user holds the PTT button now (fresh read of the ARM's status) */
COLD static int walk_user_holds(void)
{
    walk_read();
    return walk_arm[0] == WALK_MAGIC && !(walk_arm[1] & 0xFFu);
}
/* every block (from cp_account); no jump tables: they would land in the (full) L2 rodata */
COLD __attribute__((optimize("Os", "no-jump-tables"))) static void walk_tick(void)
{
    uint32_t ms;
    if (walk_st == W_OFF || walk_st == W_WAKE || walk_st >= W_T3AUTO) return;
    ms = now_ms();
    if (read_tsc() - tx_last_tsc < TX_GAP_CYC) {                 /* transmitting */
        /* wake-up sent (flagged by tx_common): ask the ARM to drop to receive. Sent from here, not from the TX
           callback (the mailbox is not used from there) */
        if (walk_st == W_DROP && !tx_rel && ms - walk_req >= WALK_REQ_MS) { walk_req = ms; walk_send(WOP_DROP); }
        if (walk_st == W_TALK && !tx_rel && ms - walk_req >= 50u) { walk_req = ms; walk_send(WOP_TALK); }
        if (walk_st == W_FAIL && ms - walk_req >= WALK_REQ_MS) {          /* refused while keyed (Tier III): the ARM
                                                                             releases and gives the deny beep */
            walk_req = ms;
            if (walk_send(WOP_FAIL)) walk_st = W_OFF;
        }
        return;
    }
    if (walk_st == W_TALK) { walk_st = W_OFF; return; }          /* our call has ended */
    if (ms - walk_req < WALK_REQ_MS) return;
    walk_req = ms;
    walk_read();
    if (walk_released()) { walk_st = W_OFF; return; }
    if (walk_st == W_DROP) {                                     /* transmitter is off: listen */
        walk_st = W_LISTEN; walk_t0 = ms;
    } else if (walk_st == W_LISTEN) {
        int b;
        for (b = 0; b < 2; b++)
            if (dl_ok[b] && (int32_t)(dl_last_ms[b] - walk_t0) > 0) { walk_b = b; break; }
        if (b < 2) { walk_st = W_PERMIT; walk_t0 = ms; walk_send(WOP_PERMIT); }   /* ARM: talk-permit beep */
        else if (ms - walk_t0 > WALK_LISTEN_MS) {
            walk_t0 = ms;
            if (walk_try < WALK_TRIES) walk_st = W_REWAKE;
            else walk_st = W_FAIL;                               /* ARM: deny beep */
        }
    } else if (walk_st == W_PERMIT) {
        if (ms - walk_t0 >= WALK_BEEP_MS) { walk_st = W_KEY; walk_t0 = ms; }
    } else if (walk_st == W_KEY || walk_st == W_REWAKE) {        /* tx_align takes it from here */
        if (ms - walk_t0 > WALK_KEY_MS) walk_st = W_OFF;
        else walk_send(WOP_KEY);
    } else if (walk_st == W_FAIL) {
        if (walk_send(WOP_FAIL)) walk_st = W_OFF;
    }
}
/* Tier III transmissions, every block (from cp_account, after walk_tick) */
COLD __attribute__((optimize("Os", "no-jump-tables"))) static void t3_tx_tick(void)
{
    uint32_t ms;
    int txing, b;
    if (!t3_on[0] && !t3_on[1] && walk_st < W_T3AUTO && !t3_auto) return;
    ms = now_ms();
    txing = read_tsc() - tx_last_tsc < TX_GAP_CYC;
    if (walk_st == W_T3AUTO || walk_st == W_T3REQ) {
        uint32_t *r = t3_tm[t3_tmi & 7u];
        if (txing) {
            /* drop t3_lead ms before the burst's end (the ARM and the stock TX end take that long), or once done */
            if (!tx_cur_finished() && (int32_t)(ms - t3_end_ms) < -t3_lead()) return;
            if (dtx.pdu && (tx_cur_finished() || (int32_t)(ms - t3_end_ms) >= 0)) {   /* the burst is out */
                t3_ms_sent(&t3m[t3_txb & 1], ms);
                dtx.pdu = 0; t3_pdu_kind = 0;
                if (walk_st == W_T3AUTO) t3_tx_n[1]++;
            }
            if (ms - walk_req >= WALK_REQ_MS) {
                walk_req = ms;
                if (!r[2]) r[2] = ms;
                if (walk_st == W_T3AUTO && !dtx.pdu && walk_user_holds()) {
                    /* the user pressed PTT during our burst: it is their key-up now, as a PTT request */
                    int rr = t3_ms_ptt(&t3m[t3_txb & 1], ms);
                    t3_auto = 0; t3_wait_ms = ms;
                    walk_st = rr == T3_PTT_DENY ? W_FAIL : W_T3REQ;
                    return;
                }
                walk_send(walk_st == W_T3AUTO ? WOP_T3DROP : WOP_DROP);
            }
            return;
        }
        if (dtx.pdu) { t3_ms_sent(&t3m[t3_txb & 1], ms); dtx.pdu = 0; t3_pdu_kind = 0; if (walk_st == W_T3AUTO) t3_tx_n[1]++; }
        r[3] = ms; t3_wait_rx = 1;
        if (walk_st == W_T3AUTO) { walk_st = W_OFF; t3_auto = 0; }
        else { walk_st = W_T3WAIT; }
        return;
    }
    if (walk_st == W_T3WAIT || walk_st == W_T3REKEY) {       /* PTT held, receiving: wait for the grant */
        t3_ms_t *m = &t3m[t3_txb & 1];
        if (ms - walk_req < WALK_REQ_MS) return;
        walk_req = ms;
        walk_read();
        if (walk_released()) {
            if (t3_pdu_kind) t3_ms_unsent(m, ms);             /* a burst waiting for the re-key: the MS sends it later */
            t3_ms_ptt_up(m); walk_st = W_OFF; t3_pdu_kind = 0;
            return;
        }
        if (walk_st == W_T3REKEY) {
            if (txing) return;                                /* tx_align takes it */
            if (ms - walk_t0 > WALK_KEY_MS) { walk_st = W_T3WAIT; return; }
            walk_send(WOP_KEY);
            return;
        }
        if (t3_ms_talk(m)) { walk_st = W_PERMIT; walk_t0 = ms; walk_send(WOP_PERMIT); return; }
        if ((m->cur == T3_DO_NONE && !m->due_group && !m->due_reg) || ms - t3_wait_ms > 35000u) {
            walk_st = W_FAIL; t3_tx_n[7]++; return;               /* refused, no answer, or gave up */
        }
        if (!t3_pdu_kind) t3_pdu_kind = t3_ms_poll(m, ms, t3_pdu);
        if (t3_pdu_kind) { walk_st = W_T3REKEY; walk_t0 = ms; walk_send(WOP_KEY); }
        return;
    }
    if (walk_st != W_OFF || txing) return;
    /* nothing on air: a burst the MS wants to send by itself (registration, an answer to the site) */
    if (t3_auto == 1) {
        if (ms - t3_req_ms > 1500u) {                         /* the ARM did not key (PTT band, busy, refused) */
            t3_ms_unsent(&t3m[t3_txb & 1], ms); t3_auto = 0; t3_pdu_kind = 0; t3_tx_n[2]++;
        } else if (ms - walk_req >= WALK_REQ_MS) {
            uint8_t p[4];
            walk_req = ms;
            p[0] = WOP_T3KEY; p[1] = (uint8_t)walk_st; p[2] = 0; p[3] = (uint8_t)t3_txb;
            mb_send(0x60, p, 4);
        }
        return;
    }
    if (ms - walk_req < WALK_REQ_MS) return;
    for (b = 0; b < 2; b++) {
        if (!t3_on[b]) continue;
        t3_pdu_kind = t3_ms_poll(&t3m[b], ms, t3_pdu);
        if (t3_pdu_kind) { t3_txb = b; t3_auto = 1; t3_req_ms = ms; walk_req = 0; t3_tx_n[0]++; break; }
    }
}
COLD static void t3_heard(uint32_t ms) { if (t3_wait_rx) { t3_tm[t3_tmi & 7u][4] = ms; t3_wait_rx = 0; } }
COLD static void t3_wb_more(void)
{
#ifndef HOST
    volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
    int w;
#endif
    l1d_wb(t3_tx_n, sizeof t3_tx_n); l1d_wb(t3_tm, sizeof t3_tm);
#ifndef HOST
    *l1dibar = (uint32_t)(uintptr_t)t3_tune; *l1diwc = 16;  /* the debug port's tuning values */
    for (w = 0; w < 10000 && *l1diwc; w++) ;
#endif
}
#else
COLD static void walk_tick(void) {}
COLD static void t3_tx_tick(void) {}
COLD static void t3_wb_more(void) {}
COLD static void t3_heard(uint32_t ms) { (void)ms; }
#endif

/* MMDVM terminal mode (dmr/arm/mmdvm.c): host D-STAR voice frames for band A. The ARM writes a ring at HS_ADDR
   {magic, seq, active, wr, eot, 6 x 9-byte AMBE in MMDVM byte order}; the DSP only reads it (cache invalidate) and
   reports its read count with class 0 cmd 0x61 {seq, rd}, which makes the ARM refill. Playback: one frame per
   20 ms after a 60 ms prebuffer. */
#ifndef HOST
#define HS_ADDR  0x80001F40u
#define HS_MAGIC 0x53484D4Du
static uint8_t hs_seq_seen DDRBSS, hs_rd DDRBSS, hs_active DDRBSS;
static uint32_t hs_req_ms DDRBSS, hs_play_ms DDRBSS, hs_poll DDRBSS;
uint32_t hs_stat[6] DDRBSS;            /* debug (peek): calls, frames, underruns, requests, ends, checksum */
static uint8_t hs_frame[9] DDRBSS;
static const uint8_t ambe_null[9] = { 0x9E, 0x8D, 0x32, 0x88, 0x26, 0x1A, 0x3F, 0x61, 0xE8 };

/* Playback through band A's stock D-STAR receive path (research/dstar_rx_play.md): the stock DVSI decoder gets our
   frames as 72 soft bits (10 = 1, 3 = 0, MSB first per MMDVM byte), one decode post per 20 ms through 0x1181FE80;
   the stock output tail and the receiver mix them into band A at the band's volume. Signalling as the stock
   receiver: stream reset, A0 (frame sync), A4 kind 0 (RF header -> caller pop-up, speaker on), A1 at the end. */
#define VOC_POST   ((int (*)(void *, int16_t *, int, int, int, int, int))0x1181FE80u)
#define S16TOF     ((void (*)(float *, const int16_t *, int))0x1181C8C0u)
#define UPS2       ((void (*)(float *, const float *, int, int))0x118193A0u)
#define IFILT      ((void (*)(void *, float *, const float *))0x1181A940u)
#define GAINF      ((void (*)(float *, const float *, float, int))0x1181AA40u)
#define DS_RESET   ((void (*)(void *))0x11812E00u)               /* stream reset (D = st + 200) */
#define EV_SYNC    ((void (*)(int, int))0x1181B000u)              /* A0 {v}, band */
#define EV_DATA    ((void (*)(int, const void *, int, int))0x11812A00u)   /* A4 kind, src, len, band */
#define EV_END     ((void (*)(int))0x1181CBE0u)                   /* A1, band */
volatile int term_call DDRBSS;                    /* 0 idle, 1 playing, 2 ending (A1 pending) */
static int16_t t_soft[9][72] DDRBSS;             /* the vocoder task reads these after the Swi: a ring */
static uint32_t t_tmpl[7] DDRBSS;
static uint16_t t_res DDRBSS;
static int t_w DDRBSS, t_pend DDRBSS, t_new DDRBSS, t_sig DDRBSS;
static uint8_t t_hdr[41] DDRBSS;
static uint32_t t_end_ms DDRBSS;
uint32_t term_stat[6] DDRBSS;                    /* debug: calls, posts, A0, A4, A1, underrun nulls */

COLD static void hs_deliver(const uint8_t f[9])
{
    int i;
    for (i = 0; i < 9; i++) hs_stat[5] = hs_stat[5] * 31u + f[i];
    for (i = 0; i < 72; i++) t_soft[t_w][i] = (int16_t)(((f[i >> 3] >> (7 - (i & 7))) & 1) ? 10 : 3);
    t_pend = 1;
}

COLD static void trm_pcm_get(int16_t pcm[4]);
/* our vocoder vs the stock D-STAR decoder on band A. Fed the same speech the two match at 1.0, but real DMR/YSF speech
   decodes 10..14 dB below real D-STAR speech (parrot key-ups 2026-12-16/17: about -33 vs -20 dBFS): make up 11 dB here,
   in float, after the int16 stage. trm_meter reads before this gain. */
#define TRM_LEVEL 3.5f
/* debug level meter, the 8 kHz PCM going into band A's output tail: [src][0] sum of squares over active 20 ms
   windows (window mean square > 100^2, about -50 dBFS), [1] samples in them, [2] peak |x|; src 0 = D-STAR (stock
   decoder), 1 = our modes. Zero it with a poke between tests; tools read it by symbol. */
float trm_meter[2][3] DDRBSS;
static float tm_e DDRBSS;
static int tm_n DDRBSS;
COLD SMALL static void trm_meter_add(const int16_t pcm[4], int src)
{
    int i;
    for (i = 0; i < 4; i++) {
        float v = (float)pcm[i], m = v < 0 ? -v : v;
        tm_e += v * v;
        if (m > trm_meter[src][2]) trm_meter[src][2] = m;
    }
    if ((tm_n += 4) >= 160) {
        if (tm_e > 160.0f * 10000.0f) { trm_meter[src][0] += tm_e; trm_meter[src][1] += 160.0f; }
        tm_e = 0; tm_n = 0;
    }
}
COLD int term_dec(void *st, void *out)
{
    int16_t pcm[4];
    float a[24], b[24];
    if (t_new) {                                  /* call start: decoder reset, then frame sync */
        DS_RESET((char *)st + 200);
        EV_SYNC(0, 0); term_stat[2]++;
        t_sig = trm_kind ? 2 : 1;                 /* our modes: no D-STAR header (our own caller pop-up) */
    } else if (t_sig == 1) {                      /* next block: the host header as the RF header */
        volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
        const volatile uint8_t *h = (const volatile uint8_t *)0x80000C10u;
        int i;
        *l1dibar = 0x80000C10u; *l1diwc = 11;
        for (i = 0; i < 10000 && *l1diwc; i++) ;
        for (i = 0; i < 41; i++) t_hdr[i] = h[i];
        EV_DATA(0, t_hdr, 41, 0); term_stat[3]++;
        t_sig = 2;
    } else if (term_call == 2 && (int32_t)(now_ms() - t_end_ms) >= 0) {   /* played out: end of call */
        EV_END(0); term_stat[4]++;
        term_call = 0;
    }
    if (trm_kind) trm_pcm_get(pcm);               /* our modes: our vocoder's 8 kHz output */
    else {
        t_tmpl[0] = (uint32_t)t_soft[t_w]; t_tmpl[4] = 0x80000000u; t_tmpl[5] = (uint32_t)&t_res;
        VOC_POST(t_tmpl, pcm, t_new, t_pend, 1, 0, 0);
        if (t_pend) { t_pend = 0; t_w = (t_w + 1) % 9; term_stat[1]++; }
    }
    t_new = 0;
    trm_meter_add(pcm, trm_kind != 0);
    S16TOF(a, pcm, 4);
    UPS2(b, a, 2, 4);
    IFILT((char *)st + 5648, a, b);
    GAINF((float *)out, a, trm_kind ? 0.70794f * TRM_LEVEL : 0.70794f, 8);
    return 1;
}
#if SPK_INJECT
/* the mixer's band AF input for the next block (entry.S af_gate_a / af_gate_b): on a band set to one of our modes the
   stock AF (FM demodulator) never plays; our voice goes in the way term_dec feeds the stock D-STAR output (8 kHz ->
   16 kHz float, the stock interpolation filter, the stock D-STAR scale), with the band's idle D-STAR decoder filter
   state (st + 5648, st = receiver object + 4760; the stock decoder is not called on such a band, dstar_dec_a).
   TRM_LEVEL lifts AMBE+2 to D-STAR loudness; voc_lvl / SPK_AMBE keeps Codec2 (M17) at its level relative to it. */
typedef struct { volatile uint32_t state[2]; float buf[2][8]; uint32_t save[6]; } af_inj_t;
extern af_inj_t af_inj;
#ifndef INJ_TRIM
#define INJ_TRIM 1.0f
#endif
#ifndef INJ_FLOOR
#define INJ_FLOOR (3.0e-5f / 2147483648.0f)   /* noise floor: +-3e-5 of full scale (about -90 dBFS) */
#endif
COLD static void inj_update(int gband)
{
    static int was_valid = 1;                  /* initialized data: .bss is not cleared on the DSP */
    int b, i;
    if (spk_valid && !was_valid) agc_reset();     /* new call: the AGC starts fresh (as spk_override did) */
    was_valid = spk_valid;
    static uint32_t dz = 0x2545F491u;
    for (b = 0; b < 2; b++) {
        uint32_t st = 0;
        if (RXM_DIGITAL(rxm[b]) && !(b == 0 && (trm_on || term_call || hot_tap))) {
            /* our mode: the band plays our voice, or silence (no 4FSK "pip"), never exact digital zero while the stock
               has the AF open: the speaker path crackled each time the output dropped to exact zero in quiet passages
               and at the start / end of overs (the stock D-STAR decoder never outputs exact zero). A noise floor at
               -90 dBFS (below the band FM idle noise) keeps it from dropping there. */
            for (i = 0; i < 8; i++) { dz = dz * 1664525u + 1013904223u; af_inj.buf[b][i] = (float)(int32_t)dz * INJ_FLOOR; }
            st = 2;
            if (spk_valid && gband == b) {
                int16_t pcm[4];
                float a[24], c[24], k = 0.70794f * TRM_LEVEL * INJ_TRIM * voc_lvl * (1.0f / SPK_AMBE);
                if (agc_on) {                     /* speech AGC (menu 650), its target at this codec's level */
                    agc_offset(voc_lvl == SPK_AMBE ? 0.0f : C2_AGC_DB);
                    agc_block(vocbuf);
                }
                pcm[0] = vocbuf[5]; pcm[1] = vocbuf[11]; pcm[2] = vocbuf[17]; pcm[3] = vocbuf[23];
                S16TOF(a, pcm, 4);
                UPS2(c, a, 2, 4);
                IFILT((void *)(b ? 0x118264E0u : 0x11823A18u), a, c);
                for (i = 0; i < 8; i++) af_inj.buf[b][i] += a[i] * k;
            }
        }
        af_inj.state[b] = st;
    }
}
#endif
/* class 0 cmd 0x61 {seq, rd, end, underruns (sat.), checksum u32 LE}: refill request and status for the ARM */
COLD static int hs_req(uint32_t ms, int end)
{
    uint8_t p[8];
    uint32_t c = hs_stat[5], u = hs_stat[2];
    p[0] = hs_seq_seen; p[1] = hs_rd; p[2] = (uint8_t)end; p[3] = (uint8_t)(u > 255 ? 255 : u);
    p[4] = (uint8_t)c; p[5] = (uint8_t)(c >> 8); p[6] = (uint8_t)(c >> 16); p[7] = (uint8_t)(c >> 24);
    if (!mb_send(0x61, p, 8)) return 0;
    hs_req_ms = ms; hs_stat[3]++;
    return 1;
}
/* Terminal mode, mic -> host: each D-STAR frame the stock DV generator starts (ring read index change) is queued here
   from the TX callback; hs_tick sends it to the ARM (class 0 cmd 0x62 {flags: 1 first / 2 last, 9 AMBE bytes in MMDVM
   order, 3 slow-data bytes}), which forwards it to the host as DSTAR_HEADER / DATA / EOT. Only while the ARM has
   terminal mode on (HS byte 62). Slow data: sync on superframe frame 0, scrambled filler otherwise. */
static uint8_t t_mode DDRBSS, t_tx DDRBSS, t_txq[4][13] DDRBSS, t_txq_w DDRBSS, t_txq_r DDRBSS;
static int t_tx_last_r DDRBSS;
uint32_t term_tx_stat[3] DDRBSS;                 /* debug: frames tapped, sent, dropped */
COLD static uint8_t brev8(uint8_t b)
{
    b = (uint8_t)((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = (uint8_t)((b & 0xCC) >> 2 | (b & 0x33) << 2);
    return (uint8_t)((b & 0xAA) >> 1 | (b & 0x55) << 1);
}
COLD static void term_tx_tap(int dv)
{
    int r, i;
    uint8_t *q;
    if (t_mode != 1 || !dv || tx_on) { t_tx_last_r = -1; return; }   /* terminal mode only (2 = hotspot: mic goes on
                                                   air), D-STAR key-ups only (our modes: term_our_tap) */
    r = *(volatile uint8_t *)0x1182808C;
    if (t_tx_last_r >= 0 && r != t_tx_last_r && r < 6) {
        const volatile uint8_t *f = (const volatile uint8_t *)0x1182808E + 9 * r;
        int fn = *(volatile uint16_t *)0x11827792;      /* frame number in the superframe (obj+30) */
        term_tx_stat[0]++;
        if ((uint8_t)(t_txq_w - t_txq_r) >= 4) { term_tx_stat[2]++; t_tx_last_r = r; return; }
        q = t_txq[t_txq_w & 3];
        q[0] = t_tx ? 0 : 1;                          /* first frame of this transmission */
        for (i = 0; i < 9; i++) q[1 + i] = brev8(f[i]);
        if (fn == 0) { q[10] = 0x55; q[11] = 0x2D; q[12] = 0x16; }
        else { q[10] = 0x16; q[11] = 0x29; q[12] = 0xF5; }
        t_txq_w++;
        t_tx = 1;
    }
    t_tx_last_r = r;
}
/* Terminal mode, our modes (research/term_modes_tx.md): every frame our framer builds during an RF-off key-up goes to
   the host as the MMDVM frame an MMDVM_HS receiver would deliver (control byte + raw channel bytes), in chunks: class 0
   cmd 0x65 {cmd, len, 14 bytes}, cmd 0x66 {offset, 15 bytes}; len 0 = LOST marker (ARM: mmdvm.c mmdvm_frame_start /
   _more). P25 data units are queued without status symbols, which go in as the chunks are sent. */
#define TF_N 4
#define TX_TERM_NHDR 2
typedef struct { uint8_t cmd, ctl, len, p25; uint8_t d[216]; } tf_t;   /* len: payload incl. the control byte */
static tf_t tfq[TF_N] DDRBSS;
static uint8_t tfq_w DDRBSS, tfq_r DDRBSS, tf_off DDRBSS, tf_lost DDRBSS, term_our DDRBSS;
static uint32_t tf_seen DDRBSS;
uint32_t term_tf_stat[4] DDRBSS;                 /* debug: frames tapped, messages sent, queue drops, LOST sent */
COLD SMALL static void tf_push(uint8_t cmd, uint8_t ctl, const uint8_t *s, int n, int outlen, int p25)
{
    tf_t *e;
    if ((uint8_t)(tfq_w - tfq_r) >= TF_N) { term_tf_stat[2]++; return; }
    e = &tfq[tfq_w % TF_N];
    e->cmd = cmd; e->ctl = ctl; e->len = (uint8_t)(1 + outlen); e->p25 = (uint8_t)p25;
    memcpy(e->d, s, (unsigned)n);               /* (a byte loop here crashes the C6x GCC: emit_nop_after) */
    tfq_w++; term_tf_stat[0]++;
}
/* after the render, every DV block of a terminal key-up in our modes */
COLD SMALL static void term_our_tap(void)
{
    if (tx_kind == 1 && dtx.n_bursts != tf_seen) {
        tf_seen = dtx.n_bursts;
        if (dtx.ctl != 0x43) tf_push(0x1A, dtx.ctl, dtx.burst, 33, 33, 0);   /* DMR_DATA2; no wake-up CSBKs */
    } else if (tx_kind == 2 && ytx.n_frames != tf_seen) {
        tf_seen = ytx.n_frames; tf_push(0x20, 0x01, ytx.frame, 120, 120, 0);
    } else if (tx_kind == 3 && ntx.n_frames != tf_seen) {
        tf_seen = ntx.n_frames; tf_push(0x40, 0x01, ntx.frame, 48, 48, 0);   /* scrambled, FSW first */
    } else if (tx_kind == 5 && ptx.duid >= 0 && ptx.slot == 9 && ptx.n_frames != tf_seen) {
        tf_seen = ptx.n_frames;                                            /* DU complete (last IMBE slot filled) */
        tf_push(ptx.duid == 0 ? 0x30 : 0x31, 0x01, ptx.D, 210, ptx.nsym / 4, 1);
    }
    tf_lost = tx_kind == 1 ? 0x1B : tx_kind == 2 ? 0x21 : tx_kind == 3 ? 0x41 : 0x32;   /* after the last frame */
}
/* P25: on-air byte j of the DU (4 dibits; status symbol "10" after every 35 data dibits) */
COLD SMALL static uint8_t p25_air(const uint8_t *D, int j)
{
    int s, v = 0, k, d;
    for (s = 4 * j; s < 4 * j + 4; s++) {
        if (s % 36 == 35) d = 2;
        else {
            k = 2 * (s - s / 36);
            d = ((D[k >> 3] >> (7 - (k & 7))) & 1) << 1 | ((D[(k + 1) >> 3] >> (7 - ((k + 1) & 7))) & 1);
        }
        v = v << 2 | d;
    }
    return (uint8_t)v;
}
COLD SMALL static uint8_t tf_byte(const tf_t *e, int i)   /* MMDVM payload byte i (0 = control) */
{
    return i == 0 ? e->ctl : e->p25 ? p25_air(e->d, i - 1) : e->d[i - 1];
}
COLD SMALL static void tf_send(void)               /* from hs_tick: one mailbox message per call */
{
    uint8_t c[16];
    const tf_t *e;
    int i, n;
    if (tfq_r == tfq_w) {                          /* drained: LOST once the transmission is over (covers aborts) */
        if (tf_lost && read_tsc() - tx_last_tsc > TX_GAP_CYC) {
            c[0] = tf_lost; c[1] = 0;
            if (mb_send(0x65, c, 2)) { tf_lost = 0; term_tf_stat[3]++; }
        }
        return;
    }
    e = &tfq[tfq_r % TF_N];
    if (tf_off == 0) {
        n = e->len < 14 ? e->len : 14;
        c[0] = e->cmd; c[1] = e->len;
        for (i = 0; i < n; i++) c[2 + i] = tf_byte(e, i);
        if (!mb_send(0x65, c, 2 + n)) return;
    } else {
        n = e->len - tf_off; if (n > 15) n = 15;
        c[0] = tf_off;
        for (i = 0; i < n; i++) c[1 + i] = tf_byte(e, tf_off + i);
        if (!mb_send(0x66, c, 1 + n)) return;
    }
    term_tf_stat[1]++;
    tf_off = (uint8_t)(tf_off + n);
    if (tf_off >= e->len) { tfq_r++; tf_off = 0; }
}
COLD static void term_tx_send(void)
{
    if (t_txq_r != t_txq_w) {
        if (mb_send(0x62, t_txq[t_txq_r & 3], 13)) { t_txq_r++; term_tx_stat[1]++; }
        return;
    }
    if (t_tx && read_tsc() - tx_last_tsc > TX_GAP_CYC) {   /* transmission over: last marker */
        uint8_t e[13] = { 2 };
        if (mb_send(0x62, e, 13)) t_tx = 0;
    }
}

/* ---- MMDVM hotspot (HS[62] == 2, research/hotspot_dsp.md): band A is the host's D-STAR RF side ----
 * TX: the ARM keys band A (simulated PTT) for a host call and sets HS[63]; the stock DV generator then runs as for a
 * user key-up (preamble, sync, the host's header), but its voice frames come from the host: the vocoder posts its
 * encoder output into a 10-entry FIFO (0x11828296, 5 u16 per entry, MMDVM byte order) and the generator copies
 * entry rk into the ring at each frame boundary, so we rewrite entry rk every block (stock encoder off). Slow data:
 * the generator reads its 60-byte buffer through obj+0x950, which we point at hs_sd (brev8 of the host's scrambled
 * bytes; the generator adds the sync itself). Host frames: 4 x 12-byte slots in the HS ring (hotspot layout).
 * RX: frames, slow data, header, end and loss from band A's stock receiver (dstar_dec_a, hr_*_w) -> class 0 cmd 0x63
 * {flags (2 end, 4 lost), 9 AMBE, 3 slow data} and cmd 0x64 {offset, 14 header bytes}, in order, when the mailbox
 * is quiet. */
#define G_STATE  (*(volatile uint8_t  *)0x1182777Cu)   /* obj+8: 1 pre, 2 sync, 3 hdr, 4 voice, 5 sync, 6 sd, 7 EOT */
#define G_SDIDX  (*(volatile uint16_t *)0x11827788u)   /* obj+20: slow-data byte index 0..59 */
#define G_FN     (*(volatile uint16_t *)0x11827792u)   /* obj+30: frame number of the frame in the ring */
#define G_SDPTR  (*(volatile uint32_t *)0x118280C4u)   /* obj+0x950: slow-data source */
#define G_CE     (*(volatile uint8_t  *)0x118280CEu)   /* end requested (ARM 2/0x22) */
#define G_CF     (*(volatile uint8_t  *)0x118280CFu)
#define G_D0     (*(volatile uint8_t  *)0x118280D0u)
#define G_RK     (*(volatile uint8_t  *)0x11828295u)   /* FIFO read index (generator) */
#define G_FIFO   ((volatile uint16_t *)0x11828296u)    /* 10 x 5 u16, MMDVM byte order, high byte first */
#define G_ENC_EN (*(volatile uint32_t *)0x11828324u)   /* stock encoder posts (1 = on) */
#define HQ_N 8
volatile int hot_mode DDRBSS, hot_tap DDRBSS;
static uint8_t hq[HQ_N][12] DDRBSS, hq_w DDRBSS, hq_r DDRBSS, hq_eot DDRBSS;
static uint8_t hs_sd[60] DDRBSS;
static uint8_t ht_cur[12] DDRBSS, ht_nxt[12] DDRBSS, ht_cur_fn DDRBSS, ht_nxt_fn DDRBSS, ht_nxt_null DDRBSS;
static uint8_t ht_on DDRBSS, ht_end DDRBSS, ht_done DDRBSS;
static int ht_rk DDRBSS;
static uint32_t ht_end_blk DDRBSS;
uint32_t hot_stat[8] DDRBSS;          /* debug: TX key-ups, host frames on air, nulls, ends, RX frames, RX headers,
                                         RX ends/losses, RX queue drops */
COLD static uint8_t brev8(uint8_t b);

/* tx_common key-up: is this a host key-up? (HS[63], set by the ARM before it keyed) */
COLD SMALL static int ht_keyup(void)
{
    volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint8_t *m = (const volatile uint8_t *)HS_ADDR;
    int i;
    *l1dibar = HS_ADDR; *l1diwc = 16;
    for (i = 0; i < 10000 && *l1diwc; i++) ;
    ht_on = *(const volatile uint32_t *)m == HS_MAGIC && m[62] == 2 && m[63] == 1;
    if (!ht_on) return 0;
    ht_rk = -1; ht_end = 0; ht_done = 0;
    for (i = 0; i < 60; i += 3) { hs_sd[i] = 0x68; hs_sd[i + 1] = 0x94; hs_sd[i + 2] = 0xAF; }   /* brev8(16 29 F5) */
    hot_stat[0]++;
    return 1;
}
COLD SMALL static void ht_take_next(void)
{
    static const uint8_t nul[12] = { 0x9E, 0x8D, 0x32, 0x88, 0x26, 0x1A, 0x3F, 0x61, 0xE8, 0x16, 0x29, 0xF5 };
    const uint8_t *f = nul;
    int i;
    ht_nxt_null = hq_r == hq_w;
    if (!ht_nxt_null) f = hq[hq_r++ % HQ_N];
    for (i = 0; i < 12; i++) ht_nxt[i] = f[i];
    ht_nxt_fn = (!ht_nxt_null && f[9] == 0x55 && f[10] == 0x2D && f[11] == 0x16) ? 0 : (uint8_t)((ht_cur_fn + 1) % 21);
}
/* every DV TX block of a host key-up, after the stock generator ran */
COLD SMALL static void ht_block(void)
{
    int rk = G_RK, i;
    volatile uint16_t *w;
    G_ENC_EN = 0;                                       /* stock encoder off: we are the FIFO's only writer */
    G_SDPTR = (uint32_t)hs_sd;                          /* stock re-points it at 6-byte boundaries */
    if (ht_rk < 0) { ht_cur_fn = 20; ht_take_next(); ht_rk = rk; }   /* the first host frame becomes frame 0 */
    if (rk != ht_rk) {                                  /* the generator just copied FIFO[ht_rk] into the ring */
        for (i = 0; i < 12; i++) ht_cur[i] = ht_nxt[i];
        ht_cur_fn = ht_nxt_fn; G_FN = ht_cur_fn;        /* sync follows the host's frame 0 */
        if (ht_nxt_null) hot_stat[2]++; else hot_stat[1]++;
        if (!ht_end && hq_eot && hq_r == hq_w) { ht_end = 1; ht_done = 1; ht_end_blk = tx_blocks; hot_stat[3]++; }
        ht_take_next();
        ht_rk = rk;
    } else if (ht_nxt_null && hq_r != hq_w) ht_take_next();         /* a late frame still makes the next boundary */
    if (rk < 10) {                                      /* the entry the generator copies at the next boundary */
        w = G_FIFO + 5 * rk;
        for (i = 0; i < 4; i++) w[i] = (uint16_t)(ht_nxt[2 * i] << 8 | ht_nxt[2 * i + 1]);
        w[4] = (uint16_t)(ht_nxt[8] << 8);
    }
    if (G_STATE == 4 && ht_cur_fn != 0) {               /* this frame's slow data goes out after its voice */
        int j = G_SDIDX;
        if (j <= 57) for (i = 0; i < 3; i++) hs_sd[j + i] = brev8(ht_cur[9 + i]);
    }
    if (ht_end) {                                       /* EOT right after the current frame once the ARM's release
                                                           (CE) is in: no slow-data payload to wait for */
        uint8_t gs = G_STATE;
        if (gs >= 1 && gs <= 6) { G_CF = 0; G_D0 = 0; }
        if (tx_blocks - ht_end_blk > 400u) G_CE = 1;    /* the ARM did not release within 200 ms: end here */
    }
}

/* RX: ordered queue of messages to the ARM */
#define HRQ_N 8
static uint8_t hrq[HRQ_N][17] DDRBSS, hrq_w DDRBSS, hrq_r DDRBSS;   /* [0] cmd, [1] len, [2..] payload */
static uint8_t hr_amb[9] DDRBSS, hr_have DDRBSS;
COLD SMALL static void hr_push(uint8_t cmd, const uint8_t *p, int len)
{
    volatile uint8_t *e;                                /* volatile: a variable-length byte loop here gets a SPLOOP the
                                                           assembler rejects */
    int i;
    if ((uint8_t)(hrq_w - hrq_r) >= HRQ_N) { hot_stat[7]++; return; }
    e = hrq[hrq_w % HRQ_N];
    e[0] = cmd; e[1] = (uint8_t)len;
    for (i = 0; i < len; i++) e[2 + i] = p[i];
    hrq_w++;
}
COLD SMALL void hr_voice(const int16_t *s)          /* 72 soft bits (>= 8 = 1), MSB first per MMDVM byte */
{
    int i;
    for (i = 0; i < 9; i++) hr_amb[i] = 0;
    for (i = 0; i < 72; i++) if (s[i] >= 8) hr_amb[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
    hr_have = 1;
}
COLD SMALL void hr_sd(int fr, uint32_t w, int d3)   /* the slow-data word after the voice frame: emit the frame */
{
    uint8_t f[13];
    uint32_t x;
    int i;
    if (!hr_have) return;                               /* late entry: no voice yet */
    if (fr == 0) { f[10] = 0x55; f[11] = 0x2D; f[12] = 0x16; }
    else {
        /* in a stream (D[3] 2/3) stock stored the word bit-reversed per byte and descrambled: undo the XOR */
        x = (d3 == 2 || d3 == 3) ? (w ^ 0x704F93u)
            : (uint32_t)brev8((uint8_t)(w >> 16)) << 16 | (uint32_t)brev8((uint8_t)(w >> 8)) << 8 | brev8((uint8_t)w);
        f[10] = (uint8_t)(x >> 16); f[11] = (uint8_t)(x >> 8); f[12] = (uint8_t)x;
    }
    f[0] = 0;
    for (i = 0; i < 9; i++) f[1 + i] = hr_amb[i];
    hr_push(0x63, f, 13);
    hr_have = 0; hot_stat[4]++;
}
COLD SMALL void hr_event(int ev, const uint8_t *h)    /* 1 header (41 B), 2 end, 4 lost */
{
    uint8_t c[15];
    int k, i;
    if (ev == 1) {
        for (k = 0; k < 3; k++) {
            c[0] = (uint8_t)(k * 14);
            for (i = 0; i < 14; i++) c[1 + i] = k * 14 + i < 41 ? h[k * 14 + i] : 0;
            hr_push(0x64, c, 15);
        }
        hr_have = 0; hot_stat[5]++;
        return;
    }
    c[0] = (uint8_t)ev;
    for (i = 1; i < 13; i++) c[i] = 0;
    hr_push(0x63, c, 13);
    hr_have = 0; hot_stat[6]++;
}
COLD SMALL static void hr_send(void)
{
    const uint8_t *e;
    if (hrq_r == hrq_w || ipc_quiet < 2) return;
    e = hrq[hrq_r % HRQ_N];
    if (mb_send(e[0], e + 2, e[1])) hrq_r++;
}
/* hotspot host call in progress (hs_tick, every 4 ms): pull the shared slots into hq, poll the ARM every 20 ms (its
   keying state machine and refills run on these requests), report the end once the last frame is on air */
COLD SMALL static void ht_pull(const volatile uint8_t *m, uint32_t ms)
{
    uint8_t wr = m[6];
    int i;
    if (!m[5]) { hs_active = 0; hq_r = hq_w; return; }      /* the ARM dropped the call (refused or aborted) */
    while (wr != hs_rd && (uint8_t)(hq_w - hq_r) < HQ_N) {
        const volatile uint8_t *sl = m + 8 + (hs_rd % 4u) * 12u;
        for (i = 0; i < 12; i++) hq[hq_w % HQ_N][i] = sl[i];
        hq_w++; hs_rd++; hs_stat[1]++;
    }
    if (wr == hs_rd && m[7]) hq_eot = 1;
    if (ht_done) {
        if (ipc_quiet >= 2 && hs_req(ms, 1)) { ht_done = 0; hs_active = 0; hs_stat[4]++; }
        return;
    }
    if (ms - hs_req_ms >= 20u && ipc_quiet >= 2) hs_req(ms, 0);
}

/* ---- terminal mode, our modes: host frames -> band A's receivers at bit level (research/term_modes_rx.md) ----
 * The ARM writes a ring at TQ_ADDR {magic, seq, active, wr, eot; 8 x 224-byte slots [cmd, n, ctl, frame...]}; the DSP
 * reads it (cache invalidate) and asks for refills with class 0 cmd 0x67 {seq, rd, ended}. During a host call band
 * A's RF receivers are off (rxm D-STAR) and each frame goes into its receiver's decode stages once per air period;
 * our vocoder's 8 kHz output is played through band A's stock D-STAR output path (term_dec: A0 opens the speaker,
 * A1 closes it), at the band's volume. */
#define TQ_ADDR  0x80001400u
#define TQ_MAGIC 0x51544D4Du                       /* "MMTQ" */
#define TQ_SLOTS 8
#define TQ_SLOT  224
volatile int trm_busy DDRBSS;
uint8_t trm_on DDRBSS, trm_kind DDRBSS;
static uint8_t tq_seq DDRBSS, tq_rd DDRBSS, trm_save_rxm DDRBSS, trm_ended DDRBSS;
static uint32_t trm_due DDRBSS, trm_last DDRBSS, trm_req_ms DDRBSS;
static int16_t trm_pcm[8][4] DDRBSS;
static uint32_t trm_pw DDRBSS, trm_pr DDRBSS;
uint32_t trm_stat[6] DDRBSS;                       /* debug: calls, frames, DMR voice bursts, DMR LC bursts, stages, ends */
static inline __attribute__((always_inline)) int dib_at(const volatile uint8_t *f, int k)
{ return (f[k >> 2] >> (6 - 2 * (k & 3))) & 3; }
static inline __attribute__((always_inline)) float lvl4(int d) { return d == 1 ? 3.0f : d == 0 ? 1.0f : d == 2 ? -1.0f : -3.0f; }
COLD SMALL static const volatile uint8_t *tq_slot(int hdr_only)   /* next unread slot, 0 if none */
{
    volatile uint32_t *ibar = (volatile uint32_t *)0x01844048u, *iwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint8_t *h = (const volatile uint8_t *)TQ_ADDR;
    uint32_t a;
    int w;
    *ibar = TQ_ADDR; *iwc = 16; for (w = 0; w < 10000 && *iwc; w++) ;
    if (hdr_only || *(const volatile uint32_t *)h != TQ_MAGIC || h[4] != tq_seq || h[6] == tq_rd) return 0;
    a = TQ_ADDR + 64u + (uint32_t)(tq_rd % TQ_SLOTS) * TQ_SLOT;
    *ibar = a; *iwc = TQ_SLOT / 4; for (w = 0; w < 10000 && *iwc; w++) ;
    return (const volatile uint8_t *)a;
}
/* no-modulo-sched: the C6x GCC's SPLOOPs for these loops don't assemble ("sploop not at start of execute packet") */
COLD __attribute__((optimize("Os", "no-modulo-sched"))) static uint32_t trm_unpack(const volatile uint8_t *s)
{
    const volatile uint8_t *f = s + 3;              /* after cmd, n, ctl */
    volatile float *sv;                             /* volatile destinations: these loops otherwise get SPLOOPs the
                                                       C6x assembler rejects */
    volatile uint8_t *dp;
    int k, n = s[1] - 1;
    last_sync[0] = blocks; nsync_seen[0] |= 1;      /* band A "present": caller-ID repeats */
    trm_stat[1]++;
    switch (s[0]) {
    case 0x1A: {                                    /* DMR burst: data sync (MS or BS) -> LC, else voice */
        uint8_t b[33];
        uint64_t y = 0;
        int ctl = s[2];
        dp = b;
        for (k = 0; k < 33; k++) dp[k] = f[k];
        for (k = 0; k < 48; k++) y = y << 1 | ((b[(108 + k) >> 3] >> (7 - ((108 + k) & 7))) & 1);
        if (y == 0xD5D7F77FD757ull || y == 0xDFF57D75DF5Dull) { dmr_rx_bits(&rxA, b, 0, 0); trm_stat[3]++; }
        else {
            burst_ok[0] = 1;
            dmr_rx_bits(&rxA, b, 1, (ctl & 0x20) ? 0 : (ctl & 7) <= 5 ? (ctl & 7) : 0);
            trm_stat[2]++;
        }
        return 120;
    }
    case 0x20:                                      /* YSF: the FICH stage refits the levels on sv[] */
        sv = ysfA.sv;
        for (k = 0; k < YSF_SYMS - YSF_SYNC_SYMS; k++) sv[k] = lvl4(dib_at(f, k + YSF_SYNC_SYMS));
        ysfA.g = 1.0f; ysfA.c = 0.0f; ysfA.active = 0; ysfA.on_grid = 1; ysfA.ready_ts = rxA.t; ysfA.ready = 1;
        return 200;
    case 0x40:                                      /* NXDN: still scrambled, the frame stage descrambles */
        sv = nxA.sv;
        for (k = 0; k < NXDN_SYMS - NXDN_SYNC_SYMS; k++) sv[k] = lvl4(dib_at(f, k + NXDN_SYNC_SYMS));
        nxA.g = 1.0f; nxA.c = 0.0f; nxA.active = 0; nxA.on_grid = 1;
        nxA.t += NXDN_FRAME_SAMPLES; nxA.ready_ts = nxA.t; nxA.ready = 1;
        return 160;
    case 0x30: case 0x31:                           /* P25 HDU / LDU / TDU, status symbols included */
        while (p25A.active && p25_rx_service(&p25A)) ;
        n = n * 4 - P25_SYNC_SYMS;
        dp = p25A.dib;
        for (k = 0; k < n && k < P25_MAX_BODY; k++) dp[k] = (uint8_t)dib_at(f, k + P25_SYNC_SYMS);
        p25A.nsym = k; p25A.want = 0; p25A.nid_done = 0; p25A.duid = -1; p25A.fly = 0;
        p25A.next_imbe = 0; p25A.lc_done = 0; p25A.es_done = 0; p25A.active = 1;
        return n >= 800 ? 360 : n >= 300 ? 165 : 30;
    }
    return 1;
}
COLD SMALL static int trm_stage(void)              /* one decode stage, as the RF band loop does */
{
    int r = trm_kind == 0x20 ? ysf_rx_service(&ysfA) : trm_kind == 0x40 ? nxdn_rx_service(&nxA)
          : (trm_kind & 0xF0) == 0x30 ? p25_rx_service(&p25A) : 0;   /* DMR decodes inside dmr_rx_bits */
    if (r) trm_stat[4]++;
    return r;
}
COLD SMALL static void trm_req(int ended)
{
    uint8_t p[3];
    p[0] = tq_seq; p[1] = tq_rd; p[2] = (uint8_t)ended;
    if (ipc_quiet >= 2 && mb_send(0x67, p, 3)) { trm_req_ms = now_ms(); if (ended) trm_ended = 0; }
}
/* every block, first thing in dmr_process (m17_call_update) */
COLD SMALL void trm_tick(void)
{
    const volatile uint8_t *s, *h = (const volatile uint8_t *)TQ_ADDR;
    trm_busy = 0;
    if (!trm_on) {
        if (trm_ended) { if (now_ms() - trm_req_ms >= 20u) trm_req(1); return; }
        if (blocks & 7u) return;                    /* every 4 ms: a new host call? */
        tq_slot(1);
        if (*(const volatile uint32_t *)h != TQ_MAGIC || !h[5] || h[4] == tq_seq) return;
        tq_seq = h[4]; tq_rd = 0;
        if (!(s = tq_slot(0))) return;              /* the first frame next time */
        trm_on = 1; trm_kind = s[0]; trm_due = blocks + 200u; trm_last = blocks;   /* 100 ms prebuffer */
        trm_save_rxm = rxm[0]; rxm[0] = RXM_DSTAR; band_restart(0);   /* band A's RF receivers off */
        trm_pw = trm_pr = 0;
        t_w = 0; t_pend = 0; t_sig = 2; t_new = 1; term_call = 1;      /* term_dec: A0, our PCM */
        trm_stat[0]++;
        trm_req(0);
        return;
    }
    if (trm_stage()) { trm_busy = 1; return; }
    if ((int32_t)(blocks - trm_due) >= 0 && (s = tq_slot(0)) != 0) {
        uint32_t d = trm_unpack(s);
        tq_rd++; trm_last = blocks; trm_due = blocks + d;
        trm_busy = 1;                               /* the unpack is this block's heavy step */
    }
    tq_slot(1);
    if (blocks - trm_last > 1000u || (h[7] && h[6] == tq_rd && blocks - trm_last > 200u)) {   /* end of call */
        term_call = 2; t_end_ms = now_ms() + 200u;  /* A1 once the vocoder has drained (term_dec) */
        trm_on = 0; rxm[0] = trm_save_rxm; band_restart(0);
        trm_ended = 1; trm_stat[5]++;
        return;
    }
    if (now_ms() - trm_req_ms >= 20u) trm_req(0);
}
/* our vocoder's output, 8 kHz: vocbuf (48 kHz, ramped x6) samples 5, 11, 17, 23 of each block */
COLD SMALL void trm_pcm_put(void)
{
    if (!trm_kind || !term_call) return;
    trm_pcm[trm_pw & 7][0] = vocbuf[5]; trm_pcm[trm_pw & 7][1] = vocbuf[11];
    trm_pcm[trm_pw & 7][2] = vocbuf[17]; trm_pcm[trm_pw & 7][3] = vocbuf[23];
    trm_pw++;
}
COLD SMALL static void trm_pcm_get(int16_t pcm[4])
{
    int i;
    if (trm_pr == trm_pw) { for (i = 0; i < 4; i++) pcm[i] = 0; return; }
    if (trm_pw - trm_pr > 6u) trm_pr = trm_pw - 2u;  /* fell behind: resync */
    for (i = 0; i < 4; i++) pcm[i] = trm_pcm[trm_pr & 7][i];
    trm_pr++;
}

COLD static void hs_tick(void)
{
    volatile uint32_t *l1dibar = (volatile uint32_t *)0x01844048u, *l1diwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint8_t *m = (const volatile uint8_t *)HS_ADDR;
    uint32_t ms;
    uint8_t wr, avail;
    int w;
    if (++hs_poll & 7u) return;                   /* every 4 ms */
    *l1dibar = HS_ADDR; *l1diwc = 16;
    for (w = 0; w < 10000 && *l1diwc; w++) ;
    if (*(const volatile uint32_t *)m != HS_MAGIC) return;
    t_mode = m[62];
    hot_mode = t_mode == 2;
    hot_tap = hot_mode && !(m[61] & 1u);          /* debug: HS[61] bit 0 = stock receiver only (no tap) */
    if (t_txq_r != t_txq_w || t_tx) term_tx_send();
    else if (tfq_r != tfq_w || tf_lost) tf_send();
    else if (hrq_r != hrq_w) hr_send();
    ms = now_ms();
    if (m[4] != hs_seq_seen) {                    /* new call */
        hs_seq_seen = m[4]; hs_rd = 0; hs_active = m[5];
        hs_play_ms = ms + 60u; hs_stat[0]++; hs_stat[2] = 0; hs_stat[5] = 0;
        if (hs_active && t_mode == 2) { hq_r = hq_w; hq_eot = 0; }
        else if (hs_active) { t_w = 0; t_pend = 0; t_sig = 0; t_new = 1; term_call = 1; trm_kind = 0; term_stat[0]++; }
        hs_req(ms, 0);
        return;
    }
    if (term_call == 2 && (int32_t)(ms - t_end_ms) > 2000) term_call = 0;   /* band A never ran term_dec */
    if (!hs_active) return;
    if (t_mode == 2) { ht_pull(m, ms); return; }
    wr = m[6];
    avail = (uint8_t)(wr - hs_rd);
    if ((int32_t)(ms - hs_play_ms) >= 0) {
        if (avail) {
            const volatile uint8_t *slot = m + 8 + (hs_rd % 6u) * 9u;
            for (w = 0; w < 9; w++) hs_frame[w] = slot[w];
            hs_rd++; avail--; hs_stat[1]++;
            hs_deliver(hs_frame);
        } else if (m[7]) {
            if (hs_req(ms, 1)) {                  /* call over: final status to the ARM; A1 after the audio */
                hs_active = 0; hs_stat[4]++;
                if (term_call == 1) { t_end_ms = ms + 200u; term_call = 2; }
            }
            return;
        } else { hs_stat[2]++; hs_deliver(ambe_null); term_stat[5]++; }
        hs_play_ms += 20u;
    }
    if (avail <= 3 && !m[7] && ms - hs_req_ms >= 20u && ipc_quiet >= 2) hs_req(ms, 0);
}
#else
COLD static void hs_tick(void) {}
COLD static void term_tx_tap(int dv) { (void)dv; }
volatile int term_call;
int term_dec(void *st, void *out) { (void)st; (void)out; return 0; }
volatile int hot_mode, hot_tap;
void hr_voice(const int16_t *s) { (void)s; }
void hr_sd(int fr, uint32_t w, int d3) { (void)fr; (void)w; (void)d3; }
void hr_event(int ev, const uint8_t *h) { (void)ev; (void)h; }
static int ht_keyup(void) { return 0; }
static void ht_block(void) {}
static uint8_t ht_on, t_mode, term_our;
static void term_our_tap(void) {}
volatile int trm_busy;
uint8_t trm_on, trm_kind;
void trm_tick(void) {}
void trm_pcm_put(void) {}
#define TX_TERM_NHDR 2
#endif

static const char tx_buzz[49] = {0,1,1,1,0,0,0,0,1,1,0,1,0,0,0,0,0,0,1,1,0,1,1,1,1,0,1,1,1,0,1,0,0,1,0,0,1,1,1,1,1,1,0,0,0,1,1,0,1};
static const char tx_sil[49]  = {1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,1,1,0,1,0,1,0,0,1,1,0,0,1,1,1,1,1,1,0,0,0,1,1,0,0,1,1,1,0,0,0,0,0,1};

#ifdef DMR_XCODE
/* Microphone audio: the stock DV (D-STAR, DVSI AMBE) encoder keeps running underneath; each frame its
   generator starts sending is transcoded to AMBE+2 (vocoder/xc.c on xombe, one step per block) into this FIFO,
   which the DMR voice bursts drain 3 frames at a time. */
#include "../vocoder/xc.h"
#define XQ_N 8
#define XQ_BITS 88                                   /* AMBE+2: 49 bits; P25: IMBE 88 bits */
static char xq[XQ_N][XQ_BITS] DDRBSS;
static imbe_enc_t ienc DDRBSS;                       /* P25: IMBE quantizer state (prediction history) */
static int ienc_st;                                  /* P25: IMBE stage pending (1 quantize, 2 history), 0 = none */
static char ienc_d[88];
static int xq_head, xq_count, xq_cap = 4, xc_last_r = -1;
#ifdef DBG_XCSUB
static uint32_t xs_max[12];  /* debug: transcoder worst cycles, phase 0 parts 0-2 and phase 1 parts 0-7 */
#endif
COLD static void xq_push(const char *d)
{
    int i, w;
    if (xq_count >= xq_cap) { xq_head = (xq_head + 1) % XQ_N; xq_count--; xq_drop++; }   /* drop the oldest */
    w = (xq_head + xq_count) % XQ_N;
    if (tx_kind == 5) for (i = 0; i < 88; i++) xq[w][i] = d ? d[i] : imbe_null[i];
    else for (i = 0; i < 49; i++) xq[w][i] = d ? d[i] : tx_sil[i];
    xq_count++; xq_frames++;
}
COLD static void tx_voice(void *ctx, char d[49])
{
    int i;
    (void)ctx;
    xq_cap = XQ_N;                                   /* voice is flowing: let the FIFO absorb the 3-frame bursts */
    if (!xq_count) { xq_under++; for (i = 0; i < 49; i++) d[i] = tx_sil[i]; return; }
    for (i = 0; i < 49; i++) d[i] = xq[xq_head][i];
    xq_head = (xq_head + 1) % XQ_N; xq_count--;
}
COLD static void p25_tx_voice(void *ctx, char d[88])
{
    int i;
    (void)ctx;
    xq_cap = XQ_N;
    if (!xq_count) { xq_under++; for (i = 0; i < 88; i++) d[i] = imbe_null[i]; return; }
    for (i = 0; i < 88; i++) d[i] = xq[xq_head][i];
    xq_head = (xq_head + 1) % XQ_N; xq_count--;
}
/* once per DV TX block, after the stock generator ran */
COLD static void xc_block(void)
{
    int r = *(volatile uint8_t *)0x1182808C;         /* stock DV generator: ring read index (obj 0x11827774 + 0x918) */
    static uint32_t tap_seq;
    if (xc_last_r >= 0 && r != xc_last_r && r < 6) {
        const volatile uint8_t *f = (const volatile uint8_t *)0x1182808E + 9 * r;   /* ring obj+0x91A, 6 x 9 bytes */
        if (xc_busy()) xc_skip++;                    /* previous frame still in the pipeline: drop this one */
        else {
            xc_start((const unsigned char *)f);
            tap_seq++;
#ifdef DMR_XCODE_TAP
            /* debug: the D-STAR frame (0xAC, as TX_VTAP) */
            enqueue3(0, 0xAC000000u | ((uint32_t)(tx_n & 0xFF) << 16) | (tap_seq & 0xFFFF),
                     ((uint32_t)f[0] << 24) | ((uint32_t)f[1] << 16) | ((uint32_t)f[2] << 8) | f[3],
                     ((uint32_t)f[4] << 24) | ((uint32_t)f[5] << 16) | ((uint32_t)f[6] << 8) | f[7],
                     ((uint32_t)f[8] << 24) | ((uint32_t)r << 8));
#endif
        }
    }
    xc_last_r = r;
    if (ienc_st) {                                   /* P25: IMBE stages, one per block (stage 1 ran with the model) */
        uint32_t t0 = read_tsc(), dt;
        if (ienc_st == 1) { imbe_enc_quant(&ienc, ienc_d); ienc_st = 2; }
        else { imbe_enc_update(&ienc, ienc_d); ienc_st = 0; xq_push(ienc_d); }
        dt = read_tsc() - t0;
        if (dt > xc_cyc_max[4 + (ienc_st == 0)]) xc_cyc_max[4 + (ienc_st == 0)] = dt;
        return;
    }
    if (xc_busy()) {
        char d[49];
#ifdef DBG_XCSUB
        int sb = xc_sub();
#endif
        uint32_t t0 = read_tsc(), dt;
        int st, k = xc_step(d, &st);
        dt = read_tsc() - t0;
#ifdef DBG_XCSUB
        if (st == 1 || st == 2) { int ix = st == 1 ? (sb < 3 ? sb : 2) : 3 + (sb < 8 ? sb : 7); if (dt > xs_max[ix]) xs_max[ix] = dt; }
#endif
        st = st + 1 > 9 ? 9 : st + 1;
        if (dt > xc_cyc_max[st]) xc_cyc_max[st] = dt;
        xc_cyc_sum[st] += dt; xc_cyc_n[st]++;
        if (k == XC_VOICE) {
            xq_push(d);
#ifdef DMR_XCODE_TAP
            {   /* debug: the AMBE+2 frame it became (0xAD: 49 bits MSB first in 7 bytes) */
                uint8_t b[7] = {0}; int i;
                for (i = 0; i < 49; i++) if (d[i]) b[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
                enqueue3(0, 0xAD000000u | ((uint32_t)(tx_n & 0xFF) << 16) | (tap_seq & 0xFFFF),
                         ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3],
                         ((uint32_t)b[4] << 24) | ((uint32_t)b[5] << 16) | ((uint32_t)b[6] << 8), 0);
            }
#endif
        }
        else if (k == XC_SILENCE) xq_push(0);
        else if (k == XC_MODEL) {                    /* P25: re-quantize the D-STAR model as IMBE */
            const xc_model_t *m = xc_model();
            imbe_enc_begin(&ienc, m->w0, m->L, m->Vl, m->Ml, TX_P25_GAIN);
            ienc_st = 1;
        }
    }
}
#else
COLD static void tx_voice(void *ctx, char d[49])
{
    const char *s = ((tx_vf++ / 30) & 1) ? tx_sil : tx_buzz;
    int i;
    (void)ctx;
    for (i = 0; i < 49; i++) d[i] = s[i];
}
#endif

/* DV mode: amplitude = factor x measured peak of the stock D-STAR GMSK output (+-1200 Hz nominal;
   DMR outer symbol = +-1944 Hz = 1.62x). The stock generator keeps running underneath. */
#ifndef TX_DV_K
#define TX_DV_K 1.68f, 1.68f, 1.68f, 1.68f, 1.9f, 1.9f, 1.9f, 1.9f
#endif
/* DC added to the DMR baseband (x stock D-STAR peak): shifts the carrier to cancel the radio-to-hotspot
   frequency offset (hotspot debug fit 2026-11-25: about -550 Hz, ~0.47 x D-STAR peak) */
#ifndef TX_DV_DC
#define TX_DV_DC 0.40f, 0.48f, 0.56f, 0.64f, 0.40f, 0.48f, 0.56f, 0.64f
#endif
#ifndef TX_POL_ALT
#define TX_POL_ALT 0                      /* 1: odd settings use inverted polarity */
#endif
static const float tx_dv_k[8] = { TX_DV_K };
#ifdef M17_SWEEP
/* debug: M17 TX deviation (x TX_M17_DEV) and carrier offset (DC, x stock D-STAR peak ~ 1200 Hz) per key-up, by
   tx_setting (transmission count since boot mod 8), to find what an MMDVM hotspot decodes with the lowest BER */
#ifndef M17_SW_DEV
#define M17_SW_DEV 1.00f, 0.70f, 0.80f, 0.90f, 1.10f, 1.25f, 1.00f, 1.00f
#endif
#ifndef M17_SW_DC
#define M17_SW_DC 0, 0, 0, 0, 0, 0, 0.15f, -0.15f
#endif

static const float m17_sw_dev[8] = { M17_SW_DEV };
static const float m17_sw_dc[8]  = { M17_SW_DC };
#endif
static const float tx_dv_dc[8] = { TX_DV_DC };

#define TX_PRE_BLOCKS 200                 /* 100 ms of stock D-STAR first: measure its peak */
#ifdef TX_MEASURE
/* measurement: odd settings keep stock D-STAR on air for 2 s first (key-up transient vs DMR start);
   DC staircase in symbol units (1 = amp/3 = 648 Hz nominal), 4 wake bursts (240 ms) per step,
   step = (burst index / 4) % 6, burst index is in CSBK byte 3 (tools/hs_meas.py) */
#ifdef TX_MEAS_STAIR
#define TX_PRE(s) (((s) & 1) ? 4000u : (uint32_t)TX_PRE_BLOCKS)
static const float tx_meas_dc[6] = { 0.0f, 0.3f, 0.6f, 0.9f, 1.2f, -0.3f };
#else
#define TX_PRE(s) ((uint32_t)TX_PRE_BLOCKS)
#endif
#else
#define TX_PRE(s) ((uint32_t)TX_PRE_BLOCKS)
#endif

/* High-pass pre-compensation. The radio's modulation path is AC coupled (2026-11-25 meas2: added DC
   reaches the air only as a transient decaying within tens of ms), so the DMR baseband loses its
   low-frequency content (burst means). Pre-distort with the inverse of a first-order high-pass of
   time constant tau: y = x + s / (tau*fs), s = leaky integral of x (leak TX_HPC_LEAK s keeps it
   bounded: the cascade is then a high-pass with time constant ~TX_HPC_LEAK). 0 = off. */
#ifndef TX_HPC_MS
#define TX_HPC_MS 0, 10, 15, 22, 33, 50, 75, 110
#endif
#ifndef TX_HPC_LEAK
#define TX_HPC_LEAK 0.5f
#endif
static const float tx_hpc_ms[8] = { TX_HPC_MS };
static float tx_hpc_s;
static int tx_bal, tx_bal_sum;          /* measurement: zero-mean balance byte search during the pre-roll */

COLD static void dump_capture(const int16_t *out);

#ifdef TX_WATCH
/* debug: which DSP state words change around PTT release. Each block of a DV/FM TX, the W_N words at W_BASE are
   compared with their previous values. Words changing in blocks [W_N0, W_N1) (0.5-1.5 s after key-up) are "busy"
   and ignored; for every other word the first change after W_N1 is logged (block, index, old, new; first W_EV
   events), then the word is marked busy. Also the block of the last non-zero stock output sample. Streamed after
   the TX: 0xAA = event, 0xAB = summary (total blocks, last non-zero block, events). */
#define W_N 2048
#define W_N0 1000u
#define W_N1 3000u
#define W_EV 240
#ifndef HOST
#define W_BASE ((volatile uint32_t *)0x11827800)
#else
static uint32_t w_fake[W_N];
#define W_BASE w_fake
#endif
static uint32_t w_prev[W_N] DDRBSS, w_busy[W_N / 32] DDRBSS, w_ev[W_EV][3] DDRBSS;
static uint32_t w_blocks, w_lastnz, w_nev, w_rel;
static int w_pos = -1, w_tx, w_have;
COLD static void watch_start(int txn)
{
    int i;
    if (w_pos >= 0) return;
    for (i = 0; i < W_N; i++) w_prev[i] = W_BASE[i];
    for (i = 0; i < W_N / 32; i++) w_busy[i] = 0;
    w_blocks = 0; w_lastnz = 0; w_nev = 0; w_rel = 0; w_tx = txn; w_have = 1;
}
COLD static void watch_block(const int16_t *out)
{
    int i;
    if (w_pos >= 0 || !w_have) return;
    for (i = 0; i < 24; i++) if (out[i]) { w_lastnz = w_blocks; break; }
#ifndef HOST
    if (!w_rel && *(volatile uint8_t *)0x118280CE) w_rel = w_blocks + 1;   /* stock DV generator: PTT released */
#endif
    for (i = 0; i < W_N; i++) {
        uint32_t v = W_BASE[i], m = 1u << (i & 31);
        if (v == w_prev[i]) continue;
        if (!(w_busy[i >> 5] & m) && w_blocks >= W_N0) {
            if (w_blocks < W_N1) w_busy[i >> 5] |= m;
            else {
                if (w_nev < W_EV) { w_ev[w_nev][0] = w_blocks | ((uint32_t)i << 16); w_ev[w_nev][1] = w_prev[i]; w_ev[w_nev][2] = v; }
                w_nev++;
                w_busy[i >> 5] |= m;
            }
        }
        w_prev[i] = v;
    }
    w_blocks++;
}
COLD static void watch_pump(void)
{
    int free_slots = (q_head - q_tail - 1 + QLEN) % QLEN;
    uint32_t n = w_nev < W_EV ? w_nev : W_EV;
    if (w_pos < 0) {
        if (!w_have || read_tsc() - tx_last_tsc < 10u * TX_GAP_CYC) return;
        w_pos = 0;
    }
    if (free_slots < 8) return;
    if ((uint32_t)w_pos < n) {
        enqueue3(0, 0xAA000000u | ((uint32_t)(w_tx & 0xFF) << 16) | (uint32_t)w_pos, w_ev[w_pos][0], w_ev[w_pos][1], w_ev[w_pos][2]);
        w_pos++;
    } else {
        enqueue3(0, 0xAB000000u | ((uint32_t)(w_tx & 0xFF) << 16), w_blocks, w_lastnz, w_nev | (w_rel << 16));
        w_pos = -1; w_have = 0;
    }
}
#endif

#ifdef TX_TAIL
/* debug: ring of the last TAIL_N blocks of every DV/FM transmission, taken at tx_common entry (stock generator
   output before DMR overwrites it) + per-block state word (T+0 flags | byte 0x11826708 << 16 | T+24 << 24);
   streamed after the TX ends: 0xA7 = 6 samples/packet, 0xA8 = 3 state words/packet, 0xA9 = block count */
#define TAIL_N 800
static int16_t tail_buf[TAIL_N * 12] DDRBSS;     /* every 2nd sample: 24 kHz */
static uint32_t tail_inf[TAIL_N] DDRBSS;
static uint32_t tail_w, tail_tsc0;
static int tail_pos = -1, tail_tx, tail_have;
COLD static void tail_rec(const int16_t *out)
{
    uint32_t k = tail_w % TAIL_N;
    int i;
    if (tail_pos >= 0) return;                               /* still streaming the previous one */
    for (i = 0; i < 12; i++) tail_buf[k * 12 + i] = out[2 * i];
#ifndef HOST
    tail_inf[k] = (uint32_t)*(volatile uint16_t *)0x11827448 | ((uint32_t)*(volatile uint8_t *)0x11826708 << 16)
                | ((uint32_t)*(volatile uint8_t *)0x11827460 << 24);
#else
    tail_inf[k] = 0;
#endif
    tail_w++; tail_have = 1;
}
COLD static void tail_pump(void)
{
    int free_slots = (q_head - q_tail - 1 + QLEN) % QLEN, k;
    uint32_t nv = tail_w < TAIL_N ? tail_w : TAIL_N, first = tail_w - nv;
    if (tail_pos < 0) {
        if (!tail_have || read_tsc() - tx_last_tsc < 10u * TX_GAP_CYC) return;
        tail_pos = 0;
    }
    if (free_slots < 8) return;
    k = tail_pos;
    if (k < (int)(nv * 2)) {                                 /* samples: 2 packets per block */
        uint32_t b = (first + (uint32_t)k / 2) % TAIL_N;
        const int16_t *v = tail_buf + b * 12 + (k % 2) * 6;
        enqueue3(0, 0xA7000000u | ((uint32_t)(tail_tx & 0xFF) << 16) | (uint32_t)k,
                 ((uint32_t)(uint16_t)v[0] << 16) | (uint16_t)v[1], ((uint32_t)(uint16_t)v[2] << 16) | (uint16_t)v[3],
                 ((uint32_t)(uint16_t)v[4] << 16) | (uint16_t)v[5]);
    } else if (k < (int)(nv * 2 + (nv + 2) / 3)) {           /* state words: 3 per packet */
        int j = k - (int)nv * 2, m;
        uint32_t w[3];
        for (m = 0; m < 3; m++) w[m] = (uint32_t)(j * 3 + m) < nv ? tail_inf[(first + (uint32_t)(j * 3 + m)) % TAIL_N] : 0;
        enqueue3(0, 0xA8000000u | ((uint32_t)(tail_tx & 0xFF) << 16) | (uint32_t)j, w[0], w[1], w[2]);
    } else {
        enqueue3(0, 0xA9000000u | ((uint32_t)(tail_tx & 0xFF) << 16), tail_w, nv, tx_last_tsc - tail_tsc0);
        tail_pos = -1; tail_have = 0; return;
    }
    tail_pos++;
}
#endif

COLD static void m17_tx_voice(void *ctx, uint8_t c2[8])
{
    static const uint8_t sil[8] = { 0x01, 0x00, 0x09, 0x43, 0x9C, 0xE4, 0x21, 0x08 };   /* Codec2 3200 silence */
    int i;
    (void)ctx;
#ifndef NO_M17
    if (c2d && c2s_enc_pop(c2d, c2)) return;
    if (m17_drain) m17_tx_stop(&mtx);         /* PTT released and the queue is empty: this frame is the last */
#endif
    for (i = 0; i < 8; i++) c2[i] = sil[i];
}
/* the destination from the UR field ("M17" + up to 5 chars, ARM txcfg.dst/src bytes): "dddM" (3 digits + module)
   -> "M17-ddd M", "ALL" -> @ALL (broadcast through the linked reflector: must be typed deliberately), else the text
   (ECHO = the gateway's echo, INFO, ...). A bare "M17" is no M17 target: the key-up stays D-STAR, so nothing reaches
   a live reflector by accident (user's rule, 2026-12-11). */
COLD static int m17_tx_setup(void)
{
    char d[12], c[12];
    int i, n = 0;
    for (i = 0; i < 8; i++) {
        uint32_t w = i < 4 ? txcfg.dst : txcfg.src;
        char ch = (char)((w >> (8 * (i & 3))) & 0xFF);
        if (ch <= ' ' || ch > '~' || n >= 5) break;
        d[n++] = ch;
    }
    d[n] = 0;
    if (n == 0) return 0;
    if (n == 3 && d[0] == 'A' && d[1] == 'L' && d[2] == 'L') { d[0] = '@'; d[1] = 'A'; d[2] = 'L'; d[3] = 'L'; d[4] = 0; }
    else if (n == 4 && d[0] >= '0' && d[0] <= '9' && d[1] >= '0' && d[1] <= '9' && d[2] >= '0' && d[2] <= '9'
             && d[3] >= 'A' && d[3] <= 'Z') {
        char m = d[3];
        c[0] = 'M'; c[1] = '1'; c[2] = '7'; c[3] = '-'; c[4] = d[0]; c[5] = d[1]; c[6] = d[2]; c[7] = ' '; c[8] = m; c[9] = 0;
        for (i = 0; i <= 9; i++) d[i] = c[i];
    }
    for (i = 0; i < (int)sizeof mtx; i++) ((char *)&mtx)[i] = 0;
    if (m17_call_encode(d, mtx.lsf.dst)) return 0;
    for (n = 0; n < 8 && txcfg.call[n] > ' '; n++) c[n] = txcfg.call[n];
    c[n] = 0;
    if (!n || m17_call_encode(c, mtx.lsf.src)) return 0;
    mtx.lsf.type[0] = (uint8_t)(M17_TYPE_VOICE_3200 >> 8); mtx.lsf.type[1] = (uint8_t)M17_TYPE_VOICE_3200;
    mtx.n_pre = m17_npre_ovr ? m17_npre_ovr : TX_M17_NPRE;
    mtx.n_lsf = m17_nlsf_ovr ? m17_nlsf_ovr : TX_M17_NLSF;
    mtx.n_lead = m17_nlead_ovr == 31 ? 0 : m17_nlead_ovr ? m17_nlead_ovr : TX_M17_NLEAD;
    m17_drain = 0;
    mtx.voice = m17_tx_voice;
#ifndef NO_M17
    if (!c2d) return 0;
    c2s_enc_start(c2d);
#else
    return 0;
#endif
    c2_mode = 0;
    return 1;
}
/* status records 0xA500002D..2F (M17 TX), called from status_tick */
#ifdef DBG_TXCYC
/* debug: the DV TX hook (stock generator + tx_common) per call: worst duration, calls over 100k cycles, worst
   interval between calls and intervals over 1.25 blocks (late: the output buffer was not refilled in time) */
static uint32_t txc_prev, txc_dmax, txc_gmax, txc_nlong, txc_nlate, txc_n;
#endif
COLD static void m17_tx_status(void)
{
#ifdef DBG_TXCYC
    /* type 0 / 0xA5000018: worst duration, calls > 100k | late intervals << 16, worst interval (cycles) */
    enqueue3(0, 0xA5000018u, txc_dmax, (txc_nlong & 0xFFFF) | txc_nlate << 16, txc_gmax);
    enqueue3(0, 0xA5000019u, txc_n, 0, 0);
#endif
#ifdef DBG_XCSUB
    /* type 0 / 0xA500001A..1B: transcoder worst cycles >> 4, 16 bits each: phase 0 parts 0-2, phase 1 parts 0-7 */
#define XS2(i) ((xs_max[i] >> 4 & 0xFFFF) | (xs_max[(i) + 1] >> 4) << 16)
    enqueue3(0, 0xA500001Au, XS2(0), XS2(2), XS2(4));
    enqueue3(0, 0xA500001Bu, XS2(6), XS2(8), XS2(10));
#undef XS2
    { int i; for (i = 0; i < 12; i++) xs_max[i] = 0; }
    txc_dmax = txc_gmax = txc_nlong = txc_nlate = txc_n = 0;
#endif
#ifndef NO_M17
    /* type 0 / 0xA500002D: M17 TX encoder: frames | dropped << 16, pops while empty | M17 frames sent << 16,
         mic source | gain code << 4 | tx kind << 8
       type 0 / 0xA500002E: mic peak x32768 since the last report: TX input, 0x11827370, 0x11827390
       type 0 / 0xA500002F: encoder worst cycles >> 4: dft | nlp << 16, refine | voicing << 16, lsps | pack << 16 */
    if (c2d) {
        enqueue3(0, 0xA500002Du, (c2s_enc_stat(c2d, 0) & 0xFFFF) | c2s_enc_stat(c2d, 1) << 16,
                 (c2s_enc_stat(c2d, 2) & 0xFFFF) | mtx.n_frames << 16, (uint32_t)mic_src | (uint32_t)mic_gain_code << 4 | (uint32_t)tx_kind << 8);
        enqueue3(0, 0xA500002Eu, mic_pk[0], mic_pk[1], mic_pk[2]);
        mic_pk[0] = mic_pk[1] = mic_pk[2] = 0;
        enqueue3(0, 0xA500002Fu, (m17e_cyc_max[0] >> 4 & 0xFFFF) | (m17e_cyc_max[1] >> 4) << 16,
                 (m17e_cyc_max[2] >> 4 & 0xFFFF) | (m17e_cyc_max[3] >> 4) << 16, (m17e_cyc_max[4] >> 4 & 0xFFFF) | (m17e_cyc_max[5] >> 4) << 16);
    }
#endif
}

/* per RX block: 1 while our M17 transmission is on air (the receivers pause: the Codec2 encoder needs the
   cycles); afterwards the encoder lets go of the shared Codec2 work space (M17 RX decodes again) */
COLD static int m17_tx_hold(void)
{
    int on = tx_kind == 4 && tx_on && tx_last_tsc && (read_tsc() - tx_last_tsc) < TX_GAP_CYC;
#ifndef NO_M17
    if (!on && c2d && tx_kind == 4) c2s_enc_stop(c2d);
#endif
    return on;
}

/* every DV TX block of an M17 key-up: mic -> encoder, one encoder stage */
COLD static void m17_tx_block(void)
{
#ifndef NO_M17
    const float *srcs[3];
    float gain = 32768.0f;
    int k, j;
    srcs[0] = tx_in; srcs[1] = (const float *)0x11827370u; srcs[2] = (const float *)0x11827390u;
#ifdef HOST
    srcs[1] = srcs[2] = tx_in;
#endif
    for (k = 0; k < 3; k++) if (srcs[k]) for (j = 0; j < 8; j++) {
        float a = srcs[k][j] < 0 ? -srcs[k][j] : srcs[k][j];
        uint32_t v = (uint32_t)(a > 65535.0f ? 65535.0f * 32768.0f : a * 32768.0f);
        if (v > mic_pk[k]) mic_pk[k] = v;
    }
    if (mic_gain_code) {
        float g2 = 1.0f; int e = mic_gain_code - 8;
        for (k = 0; k < (e < 0 ? -e : e); k++) g2 *= 1.41421356f;
        gain = e < 0 ? gain / g2 : gain * g2;
    }
    if (srcs[mic_src] && !m17_drain) c2s_enc_pcm16k(c2d, srcs[mic_src], 8, gain);   /* released: drain only */
    {
        int st = c2s_enc_stage(c2d);
        uint32_t t = read_tsc();
        if (c2s_enc_step(c2d)) {
            int kd = c2s_enc_stage_kind(st);
            t = read_tsc() - t;
            if (kd >= 0 && kd < 6 && t > m17e_cyc_max[kd]) m17e_cyc_max[kd] = t;
        }
    }
#endif
}

COLD static void tx_common(int16_t *out, int dv)
{
    uint32_t now = read_tsc();
    int i;
    now_ms();
    if (now - tx_last_tsc > TX_GAP_CYC) {           /* key-up */
        tx_n++;
#ifdef TX_TAIL
        if (tail_pos < 0) { tail_w = 0; tail_tx = (int)tx_n; tail_tsc0 = now; }
#endif
#ifdef TX_WATCH
        watch_start((int)tx_n);
#endif
        tx_blocks = 0; tx_peak = 0; tx_bursts = 0; tx_amp_used = 0; tx_clamped = 0; tx_dmr_peak = 0; tx_dc = 0; tx_hpc_s = 0; tx_bal = 0; tx_bal_sum = 1 << 30; tx_rel = 0; tx_after = 0; tx_rel_back = 0;
        tx_dv = dv;
        tx_on = tx_n <= TX_SWEEP && ((TX_MODES >> dv) & 1);
        if (!dv || !ht_keyup()) ht_on = 0;
        else tx_on = 0;                             /* MMDVM hotspot host key-up: stock D-STAR carries host frames */
        {
            uint32_t dst = TX_DST, src = TX_SRC, flco = TX_FLCO, cc = 1;
            tx_slot = TX_SLOT;
            tx_kind = 1;
            if (tx_on && dv && txcfg_read()) {
                if ((txcfg.mode & 0xFF) == 2) {                    /* UR "YSF"/"YSFnn": System Fusion */
                    int k;
                    tx_kind = 2;
                    for (k = 0; k < (int)sizeof ytx; k++) ((char *)&ytx)[k] = 0;
                    for (k = 0; k < 10; k++) {
                        char c = k < 8 ? txcfg.call[k] : ' ';
                        ytx.src[k] = (c >= '!' && c <= '~') ? c : ' ';
                        ytx.dst[k] = '*';
                    }
                    ytx.dgid = (int)(txcfg.dst & 0x7F);
                    {                                       /* radio ID: 5 characters from the callsign (FNV-1a) */
                        static const char rc[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
                        uint32_t h = 2166136261u;
                        for (k = 0; k < 10; k++) h = (h ^ (uint8_t)ytx.src[k]) * 16777619u;
                        for (k = 0; k < 5; k++) { ytx.rid[k] = rc[h % 62u]; h /= 62u; }
                    }
                    ytx.n_hdr = TX_YSF_NHDR; ytx.n_term = TX_YSF_NTERM;
                    ytx.voice = tx_voice;
                } else if ((txcfg.mode & 0xFF) == 3) {             /* UR "NXnnn": NXDN, src = NXDN ID, RAN in bits 24.. */
                    int k;
                    tx_kind = 3;
                    for (k = 0; k < (int)sizeof ntx; k++) ((char *)&ntx)[k] = 0;
                    ntx.src = txcfg.src & 0xFFFF; ntx.dst = txcfg.dst & 0xFFFF;
                    ntx.grp = ((txcfg.mode >> 8) & 0xFF) != 3;
                    ntx.ran = (int)((txcfg.mode >> 24) & 0x3F);
                    ntx.n_pre = TX_NXDN_NPRE; ntx.n_hdr = TX_NXDN_NHDR; ntx.n_term = TX_NXDN_NTERM;
                    ntx.voice = tx_voice;
                    if (!ntx.src) tx_on = 0;                       /* no NXDN ID set: stay D-STAR */
                } else if ((txcfg.mode & 0xFF) == 4) {             /* UR "M17...": M17, Codec2 from the mic */
                    tx_kind = 4;
                    if (!m17_tx_setup()) tx_on = 0;                /* no MY callsign / encoder: stay D-STAR */
#ifdef DMR_XCODE
                } else if ((txcfg.mode & 0xFF) == 5) {             /* UR "P25nnn" / "Unnn": P25 group / unit call, src = DMR ID */
                    int k;
                    tx_kind = 5;
                    for (k = 0; k < (int)sizeof ptx; k++) ((char *)&ptx)[k] = 0;
                    ptx.src = txcfg.src & 0xFFFFFF;
                    ptx.unit = (txcfg.mode >> 20) & 1;             /* UR "U<id>": unit-to-unit call */
                    ptx.dst = txcfg.dst & (ptx.unit ? 0xFFFFFF : 0xFFFF);
                    ptx.nac = (txcfg.mode & (1u << 21)) ? (txcfg.mode >> 8) & 0xFFF   /* menu 998 (ARM) */
                                                        : P25_TX_NAC_DEFAULT;
                    ptx.n_pre = TX_P25_NPRE; ptx.n_term = TX_P25_NTERM;
                    ptx.voice = p25_tx_voice;
                    if (!ptx.src) tx_on = 0;                       /* no DMR ID set: stay D-STAR */
#endif
                } else if ((txcfg.mode & 0xFF) != 1) tx_on = 0;    /* UR is not a DMR/YSF/NXDN/M17/P25 target: stock D-STAR */
                else {
                    dst = txcfg.dst; flco = (txcfg.mode >> 8) & 0xFF;
                    tx_slot = ((txcfg.mode >> 16) & 0xFF) == 1 ? 1 : 2;
                    if (((txcfg.mode >> 28) & 1u) || ((txcfg.mode >> 24) & 0xF)) cc = (txcfg.mode >> 24) & 0xF;
                    if (txcfg.src) src = txcfg.src;
                }
            }
            if (tx_kind == 1 && !src) tx_on = 0;                   /* no DMR ID set (menu 993): stay D-STAR */
            tx_setting = tx_on ? (int)((tx_n - 1) % 8) : 0xFF;
            if (tx_on) {
                for (i = 0; i < (int)sizeof dtx; i++) ((char *)&dtx)[i] = 0;
                dtx.src = src; dtx.dst = dst; dtx.flco = (int)flco; dtx.cc = (int)cc;
            }
        }
        if (tx_on) {
            dtx.dup = TX_DUP; dtx.shift_syms = TX_SHIFT_OF(tx_setting);
            dtx.n_wake = TX_WAKE; dtx.n_hdr = TX_NHDR; dtx.n_term = 2;
            dtx.idle_fill = TX_IDLE_FILL && (txcfg.mode >> 31);   /* menu 997 DMR Simplex: Idle bursts, not bare carrier */
#ifdef TX_MEASURE
            dtx.csbko = 0x3D;                 /* preamble CSBK for the whole key-up: hotspot stays idle, logs every burst */
            dtx.n_wake = 1000000;
            dtx.tag = 0xA0 | tx_setting;
#endif
            dtx.amp = tx_amp_tab[tx_setting];
            dtx.voice = tx_voice;
            tx_pol = (TX_POL_ALT && (tx_setting & 1)) ? -1 : 1;
            tx_vf = 0;
#ifdef DMR_XCODE
            xc_init(); xq_head = 0; xq_count = 0; xq_cap = 4; xc_last_r = -1;
            xc_set_model_only(tx_kind == 5); imbe_enc_init(&ienc); ienc_st = 0;
            xc_set_gain_db(tx_kind == 2 ? TX_YSF_GAIN_DB : 0.0f);
            xq_under = 0; xq_drop = 0; xq_frames = 0; xc_skip = 0;
            { int k; for (k = 0; k < 10; k++) xc_cyc_max[k] = xc_cyc_sum[k] = xc_cyc_n[k] = 0; }
#endif
            if (!dv) dmr_tx_start(&dtx);
        }
#ifndef TX_MEASURE
        term_our = dv && tx_on && t_mode == 1 && tx_kind != 4;     /* M17 has no MMDVM terminal framing (yet) */
        if (term_our) {                            /* MMDVM terminal: frames go to the host, the transmitter is off */
            dtx.n_wake = 0; dtx.pre_syms = 0; dtx.shift_syms = 0; dtx.n_hdr = TX_TERM_NHDR;
            ytx.n_hdr = TX_TERM_NHDR; ntx.n_pre = 0; ntx.n_hdr = TX_TERM_NHDR; ptx.n_pre = 0;
            own_ok = 0;
#if WALK
            walk_st = W_OFF;                       /* no walk: the host is the hotspot */
#endif
#ifndef HOST
            tf_seen = 0; tf_lost = 0;
#endif
        }
#endif
    }
    tx_last_tsc = now;
    tx_blocks++;
    term_tx_tap(dv);
    if (ht_on && dv) ht_block();
#ifdef TX_TAIL
    tail_rec(out);
#endif
#ifdef TX_WATCH
    watch_block(out);
#endif
    {
        /* 0x1181aa00: DAC = (s16 gain @+2 * x) >> (u16 shift @+0), stored as int16 without
           saturation -> anything above lim wraps around to the opposite sign */
#ifndef HOST
        uint32_t sh = *(volatile uint16_t *)0x11826870;
        int32_t  g  = *(volatile int16_t *)0x11826872;
#else
        uint32_t sh = 0; int32_t g = 1;
#endif
        float l;
        tx_gs = sh | ((uint32_t)(uint16_t)g << 16);
        if (g < 0) g = -g;
        l = g ? 32767.0f * (float)(1u << (sh & 31)) / (float)g : 32767.0f;
        tx_lim = l > 32767.0f ? 32767u : (uint32_t)l;
    }
    for (i = 0; i < 24; i++) {
        int v = out[i] < 0 ? -out[i] : out[i];
        if ((uint32_t)v > tx_peak) tx_peak = (uint32_t)v;
    }
    if (!tx_on) { dump_capture(out); return; }
    if (dv && tx_kind == 4) m17_tx_block();
    if (dv) {
        if (tx_cur_idle()) {
#ifdef TX_MEASURE
            if (tx_blocks <= 128) {               /* one candidate per block (one BPTC encode each) */
                int sm = dmr_tx_wake_sum(&dtx, (int)tx_blocks - 1);
                if (sm < tx_bal_sum) { tx_bal_sum = sm; tx_bal = (int)tx_blocks - 1; }
            }
#endif
            if (tx_blocks < TX_PRE(tx_setting) || (tx_peak < 200 && tx_blocks < 2000)) { dump_capture(out); return; }   /* stock D-STAR on air */
#ifdef TX_MEASURE
            dtx.bal = tx_bal;
#endif
            if (tx_kind == 2) ysf_tx_start(&ytx);
            else if (tx_kind == 3) nxdn_tx_start(&ntx);
            else if (tx_kind == 4) m17_tx_start(&mtx);
            else if (tx_kind == 5) p25_tx_start(&ptx);
            else { if (!term_our) tx_align(); dmr_tx_start(&dtx); }
        }
#if WALK
        if (tx_kind == 1 && walk_st == W_WAKE && dtx.phase == DMR_TX_WAKE && dtx.count > WALK_WAKE) { walk_st = W_DROP; walk_req = 0; }
#endif
        if (tx_kind == 1 && own_ok) {                         /* keep the reference within reach of TSCL wraps; mark our TX end */
            while ((int32_t)(now - own_ts2_tsc) > (int32_t)(TSC_PER_60MS * 16u)) own_ts2_tsc += TSC_PER_60MS * 16u;
            own_end_ms = clk_ms;
        }
        dtx.amp = tx_dv_k[tx_setting] * (float)tx_peak;
        ytx.amp = dtx.amp * TX_YSF_DEV;
        ntx.amp = dtx.amp * TX_NXDN_DEV;
        mtx.amp = dtx.amp * TX_M17_DEV;
#ifdef M17_SWEEP
        mtx.amp *= m17_sw_dev[tx_setting & 7];
#endif
        ptx.amp = dtx.amp * TX_P25_DEV;
#ifdef DMR_XCODE
        /* M17 has its own encoder (Codec2): transcoding the stock D-STAR frames as well cost up to 150k cycles a
           block on top of it, more than a block. YSF and NXDN build their next frame inside the render (up to ~60k
           cycles): in that block the transcoder waits one block, so the two do not add up past the block */
        if (tx_kind != 4 && !(tx_kind == 2 && ytx.live && ytx.sym >= YSF_TX_FRAME_SYMS - 2)
            && !(tx_kind == 3 && ntx.live && ntx.sym >= NXDN_TX_FRAME_SYMS - 2))
            xc_block();
#endif
#if defined(TX_FINDUR) && !defined(HOST)
        {
            /* debug: find the D-STAR header's UR field ("CQCQCQ") in DSP-visible memory: L2, shared RAM, DDR image
               window; 4 KB per block from 0.5 s into the TX; first 9 hits reported in 0xA500000C/D/E */
            static const uint32_t rg[3][2] = { {0x11800000u, 0x11840000u}, {0x80000000u, 0x80020000u}, {0xC2000000u, 0xC2026000u} };
            if (tx_blocks == 1000) { ur_r = 0; ur_a = rg[0][0]; ur_n = 0; }
            if (tx_blocks > 1000 && ur_r < 3) {
                uint32_t end = ur_a + 4096u, a;
                if (end > rg[ur_r][1]) end = rg[ur_r][1];
                for (a = ur_a; a < end; a++) {
                    const volatile uint8_t *m = (const volatile uint8_t *)a;
                    if (m[0] == 'C' && m[1] == 'Q' && m[2] == 'C' && m[3] == 'Q' && m[4] == 'C' && m[5] == 'Q' && ur_n < 9) ur_hit[ur_n++] = a;
                }
                ur_a = end;
                if (ur_a >= rg[ur_r][1] && ++ur_r < 3) ur_a = rg[ur_r][0];
            }
        }
#endif
#if defined(TX_VTAP) && !defined(HOST)
        {
            /* debug: stream each D-STAR voice frame (9 bytes, on-air order, LSB first) the stock generator has
               just finished: ring obj+0x91A (6 x 9 bytes), read index obj+0x918, obj = 0x11827774 */
            static int vt_last = -1;
            static uint32_t vt_seq;
            int r = *(volatile uint8_t *)0x1182808C;
            if (tx_blocks <= 1) vt_last = -1;
            if (vt_last >= 0 && r != vt_last && r < 6) {             /* the frame the generator starts now */
                const volatile uint8_t *f = (const volatile uint8_t *)0x1182808E + 9 * r;
                enqueue3(0, 0xAC000000u | ((uint32_t)(tx_n & 0xFF) << 16) | (vt_seq++ & 0xFFFF),
                         ((uint32_t)f[0] << 24) | ((uint32_t)f[1] << 16) | ((uint32_t)f[2] << 8) | f[3],
                         ((uint32_t)f[4] << 24) | ((uint32_t)f[5] << 16) | ((uint32_t)f[6] << 8) | f[7],
                         ((uint32_t)f[8] << 24) | ((uint32_t)r << 8) | (uint32_t)vt_last);
            }
            vt_last = r;
        }
#endif
#ifndef HOST
        {
            /* PTT release: the ARM's command makes the stock DV generator set its end flag; at its next frame
               boundary it sends the D-STAR EOT, and the ARM keeps the transmitter on until that is out. Hold the
               flag clear (stock keeps sending frames, radio stays keyed) until our terminators are on air, then
               hand it back. Safety: never hold longer than TX_HOLD_MAX blocks. */
            volatile uint8_t *rel = (volatile uint8_t *)0x118280CE;
            if (!tx_rel && *rel) {
                tx_rel = tx_blocks; tx_rel_units = dtx.n_units; tx_rel_bursts = dtx.n_bursts;
#if WALK
                if (!((walk_st == W_T3AUTO || walk_st == W_T3REQ) && dtx.pdu))   /* Tier III: the CSBK still goes out */
#endif
                tx_stop_cur();
#if WALK
                if (walk_st == W_WAKE) walk_st = W_OFF;                        /* the user let go during the wake-up */
                else if (walk_st == W_DROP) tx_rel_back = tx_blocks;           /* our drop: no terminators, end now */
#endif
            }
            if (tx_rel && !tx_rel_back) {
                uint32_t hmax = tx_kind == 4 ? TX_HOLD_MAX_M17 : TX_HOLD_MAX;
                if (tx_kind == 4 && tx_blocks - tx_rel >= hmax - 200u) m17_tx_stop(&mtx);   /* end before the cap */
                if (!tx_cur_done() && tx_blocks - tx_rel < hmax) *rel = 0;
                else if (tx_cur_finished() || tx_blocks - tx_rel >= hmax) {   /* last terminator fully sent */
                    *rel = 1; tx_rel_back = tx_blocks;
                }
            }
            /* Flag handed back: the stock generator sends its EOT at the end of a voice frame only once its slow
               data is through too (CF 0x118280CF = payload, e.g. GPS, still going; D0 0x118280D0 = first TX-message
               superframe), which held a walk drop 0.44 s after key-up until ~1.7 s. Our renderer is on air, not
               its slow data: clear both every block (each superframe wrap sets CF again) while the generator
               (state byte 0x1182777C) is still in 1..6, so EOT follows the next voice frame
               (research/dstar_eot.md). */
            if (tx_rel_back && *rel == 1) {
                uint8_t gs = *(volatile uint8_t *)0x1182777C;
                if (gs >= 1 && gs <= 6) { rel[1] = 0; rel[2] = 0; }
            }
        }
#else
        if (!tx_rel && sim_release) { tx_rel = tx_blocks; tx_rel_units = dtx.n_units; tx_rel_bursts = dtx.n_bursts; tx_stop_cur(); }
        if (tx_rel && tx_kind == 4 && tx_blocks - tx_rel >= TX_HOLD_MAX_M17 - 200u) m17_tx_stop(&mtx);
        if (tx_rel && !tx_rel_back && (tx_cur_finished() || tx_blocks - tx_rel >= (tx_kind == 4 ? TX_HOLD_MAX_M17 : TX_HOLD_MAX)))
            tx_rel_back = tx_blocks;
#endif
    }
    if (dv && tx_kind == 2) ysf_tx_render(&ytx, out, 24);
    else if (dv && tx_kind == 3) nxdn_tx_render(&ntx, out, 24);
    else if (dv && tx_kind == 4) m17_tx_render(&mtx, out, 24);
    else if (dv && tx_kind == 5) p25_tx_render(&ptx, out, 24);
    else dmr_tx_render(&dtx, out, 24);
    if (dv && term_our) term_our_tap();
    if (tx_rel) tx_after = ((dtx.n_units - tx_rel_units) & 0xFF) | (((dtx.n_bursts - tx_rel_bursts) & 0xFF) << 8)
                         | ((tx_rel_back ? tx_rel_back - tx_rel : 0xFFFFu) << 16);
    if (tx_pol < 0) for (i = 0; i < 24; i++) out[i] = (int16_t)(out[i] == -32768 ? 32767 : -out[i]);
    if (dv) {
#ifdef TX_MEAS_STAIR
        tx_dc = (int)(tx_meas_dc[((dtx.count > 0 ? dtx.count - 1 : 0) / 4) % 6] * dtx.amp * (1.0f / 3.0f));
#else
        tx_dc = (int)(tx_dv_dc[tx_setting] * (float)tx_peak);
#endif
#ifdef M17_SWEEP
        if (tx_kind == 4) tx_dc = (int)(m17_sw_dc[tx_setting & 7] * (float)tx_peak);
#endif
        if (tx_hpc_ms[tx_setting] > 0.0f) {
            float kc = 1.0f / (tx_hpc_ms[tx_setting] * 48.0f), kl = 1.0f / (TX_HPC_LEAK * 48000.0f), c = 0;
            for (i = 0; i < 24; i++) {
                float x = (float)(out[i] + tx_dc), y;
                tx_hpc_s += x - tx_hpc_s * kl;
                c = tx_hpc_s * kc;
                y = x + c;
                out[i] = (int16_t)(y > 32767.0f ? 32767 : y < -32768.0f ? -32768 : (int)y);
            }
            tx_dc = (int)c;                   /* reported: current compensation level */
        } else
        for (i = 0; i < 24; i++) {
            int v = out[i] + tx_dc;
            out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    for (i = 0; i < 24; i++) {
        int v = out[i], lim = (int)tx_lim - 1;
        if (v > lim) { out[i] = (int16_t)lim; tx_clamped++; v = lim; }
        else if (v < -lim) { out[i] = (int16_t)-lim; tx_clamped++; v = -lim; }
        if (v < 0) v = -v;
        if ((uint32_t)v > tx_dmr_peak) tx_dmr_peak = (uint32_t)v;
    }
    tx_bursts = tx_kind == 2 ? ytx.n_frames : tx_kind == 3 ? ntx.n_frames : tx_kind == 4 ? mtx.n_frames
              : tx_kind == 5 ? ptx.n_frames : dtx.n_bursts;
    tx_amp_used = (uint32_t)(tx_kind == 2 ? ytx.amp : tx_kind == 3 ? ntx.amp : tx_kind == 4 ? mtx.amp
                           : tx_kind == 5 ? ptx.amp : dtx.amp);
    dump_capture(out);
}

/* TX waveform dump: what tx_common hands the modulator (stock or DMR) for
   TX blocks [DUMP_A, DUMP_A+DUMP_N) and [DUMP_B, DUMP_B+DUMP_N), streamed
   over USB after the transmission (type 0 / 0xA6: tx number, packet index,
   6 int16 samples). Opt-in (-DTX_DUMP): the 7.7 KB buffer is needed for Codec2 (M17). */
#ifdef TX_DUMP
#define DUMP_N 80
#define DUMP_A (TX_PRE_BLOCKS - 30)
#define DUMP_B 1000
static int16_t dump_buf[2 * DUMP_N * 24] DDRBSS;
static int dump_fill, dump_pos = -1, dump_tx;

COLD static void dump_capture(const int16_t *out)
{
    int w = -1, i;
#if defined(TX_TAIL) || defined(TX_WATCH)
    (void)out; (void)w; (void)i; return;                     /* the tail recorder uses the USB bandwidth */
#endif
    if (dump_pos >= 0) return;                               /* streaming the previous one */
    if (tx_blocks == 1) dump_fill = 0, dump_tx = (int)tx_n;
    if (tx_blocks > DUMP_A && tx_blocks <= DUMP_A + DUMP_N) w = (int)(tx_blocks - 1 - DUMP_A);
    else if (tx_blocks > DUMP_B && tx_blocks <= DUMP_B + DUMP_N) w = DUMP_N + (int)(tx_blocks - 1 - DUMP_B);
    if (w < 0) return;
    for (i = 0; i < 24; i++) dump_buf[w * 24 + i] = out[i];
    if (w + 1 > dump_fill) dump_fill = w + 1;
}

/* called once per block from dmr_process: start/continue streaming after the TX ended */
COLD static void dump_pump(void)
{
    int k, free_slots = (q_head - q_tail - 1 + QLEN) % QLEN;
    if (dump_pos < 0) {
        if (dump_fill == 0 || read_tsc() - tx_last_tsc < 10u * TX_GAP_CYC) return;
        dump_pos = 0;
    }
    if (free_slots < 8) return;                              /* leave room for status packets */
    k = dump_pos;
    enqueue3(0, 0xA6000000u | ((uint32_t)(dump_tx & 0xFF) << 16) | (uint32_t)k,
             ((uint32_t)(uint16_t)dump_buf[6 * k] << 16) | (uint16_t)dump_buf[6 * k + 1],
             ((uint32_t)(uint16_t)dump_buf[6 * k + 2] << 16) | (uint16_t)dump_buf[6 * k + 3],
             ((uint32_t)(uint16_t)dump_buf[6 * k + 4] << 16) | (uint16_t)dump_buf[6 * k + 5]);
    if (++dump_pos >= (2 * DUMP_N * 24) / 6) { dump_pos = -1; dump_fill = 0; }
}
#else
COLD static void dump_capture(const int16_t *out) { (void)out; }
COLD static void dump_pump(void) { }
#endif

typedef void (*dv_gen_t)(void *obj, int16_t *out, void *in);

/* FM: replaces CALLP 0x118067c0 at 0x1180bd8c */
COLD void dmr_txmod_c(void *obj, int16_t *out, void *in, int flag)
{
#ifndef HOST
    ((fm_chain_t)0x118067c0)(obj, out, in, flag);
#endif
    tx_common(out, 0);
}

/* DV: replaces CALLP 0x1180d620 at 0x1180bd78 */
COLD void dmr_txmod_dv_c(void *obj, int16_t *out, void *in)
{
#ifdef DBG_TXCYC
    uint32_t t0 = read_tsc(), d;
    if (txc_prev) { d = t0 - txc_prev; if (d < 10u * 139205u) { if (d > txc_gmax) txc_gmax = d; if (d > 174000u) txc_nlate++; } }
    txc_prev = t0;
#endif
    tx_in = (const float *)in;
#ifndef HOST
    ((dv_gen_t)0x1180d620)(obj, out, in);
#endif
    tx_common(out, 1);
#ifdef DBG_TXCYC
    d = read_tsc() - t0; txc_n++;
    if (d > txc_dmax) txc_dmax = d;
    if (d > 100000u) txc_nlong++;
#endif
}
