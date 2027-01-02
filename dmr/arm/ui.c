/*
 * Main-screen layout changes for the TH-D74 (V1.11), see re/ui_layout_notes.md.
 *
 * Single-band mode: the stock firmware hides the inactive band (its LAYOUT
 * becomes 1) and shows a GPS/compass/date pane in its half. Here the pane is
 * replaced by a one-line strip for the hidden band (mode + frequency): at the
 * bottom when A is active, at the top when B is active.
 *
 *  - region tables for "layout 1" of each side (empty in stock) are installed
 *    in the INACTIVE region table (0xC013DB98 side A, 0xC013DBB8 side B);
 *  - the UI's inactive-kind redraw entries for kinds 0xA..0xD (single band,
 *    pane off / GPS alt / GPS speed / date) point at single_strip().
 *
 * Received-call line (replaces the caller-ID pop-up when built with UI_LINES):
 * "RX <src> TG<dst>" while a DMR call is heard, "LH ..." (last heard) after it.
 *  - dual mode, DV layouts 4/5: an 8x16 line under the UR call on the active
 *    band (new idx 4 descriptors in the ACTIVE tables: types 7 / 11);
 *  - single mode: a 12x24 line in the space above the strip (strip table
 *    idx 4 of the hidden side: type 11 when A is active, 7 when B is active).
 * The stock redraw (band switch, layout change) erases it, so the inactive-kind
 * redraw handlers re-post it: single_strip() and dual_inactive().
 *
 * UR-field mode selector (DV channels): the UR call chooses what a DV channel is.
 *   "TG91", "T91"            DMR group call to TG 91
 *   "PC9990", "P3166650"     DMR private call
 *   ".../1", ".../2"         timeslot (default TS2)
 *   "YSF", "YSF12"           YSF V/D mode 2 (DG-ID 12), source = the D-STAR MY callsign
 *   anything else            D-STAR (stock)
 * The active band's UR line then reads "DMR TG91 TS2" / "YSF ALL" instead of the
 * callsign, and the PTT band's target is published for the DSP at 0x80001F80
 * (dmr/dsp/hook.c txcfg_read(): a DV key-up is DMR / YSF only when the UR says so).
 */
#include <stdint.h>

/* ---- stock firmware (Thumb addresses |1) ---- */
#define REDRAW_BITS   ((void (*)(uint16_t *))0xc0025a77u)  /* copy UI redraw-request bits (0xC235E1A0) */
#define PANE_ERASE    ((void (*)(void))0xc002ef3bu)         /* kind 0xA handler: if bit 7, post pane type 0 (erase) */
#define FREQ_POST     ((void (*)(uint32_t))0xc0053ea3u)     /* format band's frequency, post widget type 0 (A) / 3 (B) */
#define WIDGET_INIT   ((void (*)(uint8_t *, int, const char *))0xc00304edu)
#define WIDGET_POST   ((int (*)(uint8_t *))0xc0038265u)
#define DUAL_INACTIVE ((void (*)(void))0xc0053aa9u)         /* stock inactive-band redraw, kinds 1..9 */
#define DISP_REFRESH  ((void (*)(void))0xc0037d4du)         /* msg 0x600021: flush dirty regions to the LCD */
#define LAMP_REQUEST  ((void (*)(uint32_t, uint32_t))0xc003975du)

#define SINGLE_FLAG   (*(volatile uint8_t *)0xC235ABB6u)    /* 1 = single-band display */
#define DISP_SEL      (*(volatile uint8_t *)0xC235E2F8u)    /* active band on screen */

#define INACTIVE_BAND (*(volatile uint8_t *)0xC235DFF3u)
/* UR call, 8 chars (NUL padded) at +0xF of the band's current channel record 0xC235C1A0 + band*0x28 (the table
 * the stock mode getter 0xc0011f18 and record copier 0xc00115ac read). Not 0xC235D378: that is a CAT scratch
 * buffer (zero after boot, only filled while a CAT FO is handled). Not 0xC235AB20: stale copy. */
#define UR_CALL(b)    ((const volatile uint8_t *)(0xC235C1AFu + (b) * 0x28u))

/* shared with the DSP (free shared RAM, uncached on the ARM; layout = txcfg_t in dmr/dsp/hook.c) */
#define TXCFG         ((volatile uint32_t *)0x80001F80u)
#define TXCFG_MAGIC   0x54524D44u       /* "DMRT" */
#define BAND_CLASS(b) (*(volatile uint8_t *)(0xC235D3C8u + (b) * 0x14u + 2u))   /* 0 FM, 3 DV, 2 DR (H) */

/* ---- region descriptors: x, y (u16), rows, cols, gap, lgap, b8, half-width dots, b10, font
 * font: 0 8x16, 1 12x24, 2 16x32, 3 24x48, 4 6x12 ---- */
typedef struct { uint16_t x, y; uint8_t rows, cols, gap, lgap, b8, half, b10, font; } region_t;

#define STRIP_A_Y  22u     /* B active: hidden A at the top (pane area y 20..78) */
#define STRIP_B_Y  150u    /* A active: hidden B at the bottom (pane area y 118..176) */

static const region_t a_freq = { 52, STRIP_A_Y,      1, 10, 0, 0, 0, 2, 0, 1 };
static const region_t a_mode = {  4, STRIP_A_Y + 4,  1,  6, 0, 0, 0, 0, 0, 0 };
static const region_t b_freq = { 52, STRIP_B_Y,      1, 10, 0, 0, 0, 2, 0, 1 };
static const region_t b_mode = {  4, STRIP_B_Y + 4,  1,  6, 0, 0, 0, 0, 0, 0 };

/* 10 widget slots per side: idx 0 = frequency (type 0 / 3), idx 3 = mode text (type 6 / 10) */
/* single mode: call line in the space between the active band and the strip */
static const region_t a_call = {  4, STRIP_A_Y + 28, 1, 19, 0, 0, 0, 0, 0, 1 };
static const region_t b_call = {  4, 121,            1, 19, 0, 0, 0, 0, 0, 1 };

/* 10 widget slots per side: idx 0 = frequency (type 0 / 3), idx 3 = mode text (type 6 / 10),
 * idx 4 = call line (type 7 / 11) */
const region_t *const strip_a[10] = { &a_freq, 0, 0, &a_mode, &a_call };
const region_t *const strip_b[10] = { &b_freq, 0, 0, &b_mode, &b_call };

/* dual mode, DV layouts: 8x16 call line between the UR call and the frequency, full width
 * (x 36..236); installed as idx 4 of ACTIVE A/B L4/L5. The 6x12 font (4) renders blank for
 * these widget types (seen on HW), so font 0. */
const region_t dv_call_a4 = { 36,  68, 1, 25, 0, 0, 0, 0, 0, 0 };
const region_t dv_call_a5 = { 36, 103, 1, 25, 0, 0, 0, 0, 0, 0 };
const region_t dv_call_b4 = { 36, 128, 1, 25, 0, 0, 0, 0, 0, 0 };
const region_t dv_call_b5 = { 36, 161, 1, 25, 0, 0, 0, 0, 0, 0 };

static char mode_txt[2][8];

static void post_text(int type, const char *s)
{
    uint8_t w[24];
    int i;
    for (i = 0; i < 24; i++) w[i] = 0;
    WIDGET_INIT(w, type, s);
    w[3] = (uint8_t)((w[3] & 0xF8) | 2);
    WIDGET_POST(w);
}

/* ---- the band's memory channel name ---- */
#define VM_STATE(b)   (*(volatile uint8_t *)(0xC235AB73u + (b) * 0x10u))      /* CAT VM: 0 VFO, 1 memory (H) */
#define MEM_CH(b)     (*(volatile uint16_t *)(0xC235D30Cu + (b) * 2u))       /* CAT MR channel (H) */
#define MEM_COUNT     0x471u
#define MEM_NAME(i)   ((const volatile uint8_t *)(0xC0C10000u + (i) * 16u))  /* settings mirror 0x10000 + ch*16 */

static int name_has(const volatile uint8_t *n, const char *p)
{
    for (; *p; p++, n++) { uint8_t c = *n; if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 32); if (c != (uint8_t)*p) return 0; }
    return 1;
}

static const volatile uint8_t *band_name(uint32_t band)                 /* 16 chars, 0 = not on a memory channel */
{
    uint32_t i = MEM_CH(band);
    return VM_STATE(band) == 1 && i < MEM_COUNT ? MEM_NAME(i) : 0;
}

/* a setting written as a word in the memory name, so that it travels in the codeplug (MCP-D74, CHIRP): "CC7" = DMR
   colour code 7, "TS1" = timeslot 1. Returns the number, -1 = none (or above max) */
static int name_word(uint32_t band, const char *key, int max)
{
    const volatile uint8_t *n = band_name(band);
    int i, k, v, prev = ' ';
    if (!n) return -1;
    for (i = 0; i + 2 < 16 && n[i]; prev = n[i++]) {
        if ((prev >= '0' && prev <= '9') || (prev >= 'A' && prev <= 'Z') || (prev >= 'a' && prev <= 'z')) continue;
        if (!name_has(n + i, key)) continue;
        for (k = i + 2, v = 0; k < 16 && k < i + 5 && n[k] >= '0' && n[k] <= '9'; k++) v = v * 10 + (n[k] - '0');
        if (k == i + 2 || v > max) continue;
        if (k < 16 && ((n[k] >= '0' && n[k] <= '9') || (n[k] >= 'A' && n[k] <= 'Z') || (n[k] >= 'a' && n[k] <= 'z'))) continue;
        return v;
    }
    return -1;
}

/* the memory name has this word (letters / digits, any case), e.g. "T3" */
static int name_flag(uint32_t band, const char *key)
{
    const volatile uint8_t *n = band_name(band);
    int i, k, prev = ' ';
    if (!n) return 0;
    for (i = 0; i < 16 && n[i]; prev = n[i++]) {
        if ((prev >= '0' && prev <= '9') || (prev >= 'A' && prev <= 'Z') || (prev >= 'a' && prev <= 'z')) continue;
        for (k = 0; key[k] && i + k < 16; k++) {
            int c = n[i + k];
            if (c >= 'a' && c <= 'z') c -= 32;
            if (c != key[k]) break;
        }
        if (key[k]) continue;
        if (i + k < 16 && ((n[i + k] >= '0' && n[i + k] <= '9') || (n[i + k] >= 'A' && n[i + k] <= 'Z')
                           || (n[i + k] >= 'a' && n[i + k] <= 'z'))) continue;
        return 1;
    }
    return 0;
}

/* the memory name's word "ID" + 1..8 digits (a Tier III channel's own DMR ID, e.g. "T3 TG9 ID1234567"); 0 = none */
static uint32_t name_id(uint32_t band)
{
    const volatile uint8_t *n = band_name(band);
    int i, k, prev = ' ';
    if (!n) return 0;
    for (i = 0; i + 2 < 16 && n[i]; prev = n[i++]) {
        uint32_t v = 0;
        if ((prev >= '0' && prev <= '9') || (prev >= 'A' && prev <= 'Z') || (prev >= 'a' && prev <= 'z')) continue;
        if ((n[i] != 'I' && n[i] != 'i') || (n[i + 1] != 'D' && n[i + 1] != 'd')) continue;
        for (k = i + 2; k < 16 && k < i + 10 && n[k] >= '0' && n[k] <= '9'; k++) v = v * 10u + (uint32_t)(n[k] - '0');
        if (k == i + 2 || k == i + 10 || !v || v > 0xFFFFFFu) continue;
        if (k < 16 && ((n[k] >= 'A' && n[k] <= 'Z') || (n[k] >= 'a' && n[k] <= 'z'))) continue;
        return v;
    }
    return 0;
}

uint32_t cc_get(void);                                                  /* menu.c: 992 DMR Color Code */
uint32_t agc_get(void);                                                 /* menu.c: 650 Voice AGC */
uint32_t dmrmon_get(void);                          /* menu.c: 651 DMR RX: 0 TG, 1 TS, 2 TG+TS Filter, 3 Monitor */
static uint32_t dmr_cc(uint32_t band)                                   /* memory name "CCn", else menu 992 */
{
    int c = name_word(band, "CC", 15);
    return c >= 0 ? (uint32_t)c : cc_get() & 15u;
}

/* ---- UR-field mode selector ---- */
typedef struct { int kind, flco, slot; uint32_t dst, dst2; } urmode_t;   /* kind 0 D-STAR, 1 DMR, 2 YSF, 3 NXDN (slot = RAN),
                                                                         4 M17 (dst/dst2 = destination text, 5 chars),
                                                                         5 P25 (dst = talkgroup, or unit ID with flco 1;
                                                                           src = DMR ID) */

static void parse_ur(uint32_t band, urmode_t *m)
{
    char u[9];
    int n = 0, i = 0, nd = 0;
    uint32_t v = 0;
    while (n < 8) { char c = (char)UR_CALL(band)[n]; if (!c) break; u[n++] = c; }
    while (n && u[n - 1] == ' ') n--;
    u[n] = 0;
    m->kind = 0; m->flco = 0; m->slot = 2; m->dst = 0; m->dst2 = 0;
    if (n > 3 && u[0] == 'M' && u[1] == '1' && u[2] == '7') {
        /* M17: "M17ECHO" (the hotspot gateway's echo), "M17672E" (reflector M17-672 E), "M17ALL" (broadcast).
           A bare "M17" is not a target (no accidental broadcast to the linked reflector): stays D-STAR */
        for (i = 3; i < n && i < 8; i++) {
            uint32_t c = (uint8_t)u[i];
            if (i - 3 < 4) m->dst |= c << (8 * (i - 3)); else m->dst2 |= c << (8 * (i - 7));
        }
        m->kind = 4;
        return;
    }
    if (n >= 2 && u[0] == 'U') {
        /* P25 unit-to-unit call: "U" + 1..7 digits (a DMR ID); "U" + anything else stays D-STAR */
        for (i = 1; i < n && u[i] >= '0' && u[i] <= '9'; i++, nd++) v = v * 10u + (uint32_t)(u[i] - '0');
        if (i == n && v - 1u < 16777215u) { m->kind = 5; m->flco = 1; m->dst = v; }
        return;
    }
    if (n > 3 && u[0] == 'P' && u[1] == '2' && u[2] == '5') {
        /* P25: "P2510" = talkgroup 10 (the hotspot gateway's parrot), up to "P2565535". Takes "P25..." from the DMR
           private-call form below (DMR IDs 25xxxxx: write a shorter form or use another target) */
        for (i = 3; i < n && u[i] >= '0' && u[i] <= '9'; i++, nd++) v = v * 10u + (uint32_t)(u[i] - '0');
        if (i == n && nd && v <= 65535u) { m->kind = 5; m->dst = v; }
        return;
    }
    if (n >= 3 && u[0] == 'Y' && u[1] == 'S' && u[2] == 'F') {
        for (i = 3; i < n && u[i] >= '0' && u[i] <= '9'; i++) v = v * 10u + (uint32_t)(u[i] - '0');
        if (i == n && v < 100) { m->kind = 2; m->dst = v; }
        return;
    }
    if (n >= 3 && u[0] == 'N' && u[1] == 'X') {
        /* NXDN: "NX202" talk group, "NXPC41280" unit, optional "/r" RAN suffix (default 1) */
        int ran = 1;
        i = 2;
        if (u[2] == 'P' && u[3] == 'C') { m->flco = 3; i = 4; }
        for (; i < n && u[i] >= '0' && u[i] <= '9'; i++, nd++) v = v * 10u + (uint32_t)(u[i] - '0');
        if (!nd || v == 0 || v > 65535u) { m->flco = 0; return; }
        if (i + 2 <= n && u[i] == '/') {
            int r = 0, k = i + 1;
            for (; k < n && u[k] >= '0' && u[k] <= '9'; k++) r = r * 10 + (u[k] - '0');
            if (k != n || k == i + 1 || r > 63) { m->flco = 0; return; }
            ran = r; i = k;
        }
        if (i != n) { m->flco = 0; return; }
        m->kind = 3; m->dst = v; m->slot = ran;
        return;
    }
    if (u[0] == 'T') m->flco = 0; else if (u[0] == 'P') m->flco = 3; else return;
    i = 1;
    if (u[1] == (m->flco ? 'C' : 'G')) i = 2;
    for (; i < n && u[i] >= '0' && u[i] <= '9'; i++, nd++) v = v * 10u + (uint32_t)(u[i] - '0');
    if (!nd || v == 0 || v > 16777215u) return;
    if (i + 2 == n && u[i] == '/' && (u[i + 1] == '1' || u[i + 1] == '2')) { m->slot = u[i + 1] - '0'; i += 2; }
    else if (name_word(band, "TS", 2) == 1) m->slot = 1;                 /* memory name "... TS1" */
    if (i != n) return;
    m->kind = 1; m->dst = v;
}

static char *put_dec(char *p, uint32_t v)
{
    char d[10];
    int n = 0;
    do { d[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 10);
    while (n) *p++ = d[--n];
    return p;
}
static char *put_s(char *p, const char *q) { while (*q) *p++ = *q++; return p; }

/* D-STAR MY callsign (used as the YSF source callsign): settings memory 0x2B0 = selected entry (H),
 * entries of 8 chars + 4 suffix from 0x2B1; RAM mirror 0xC0C00000 + addr */
#define MY_SEL        (*(volatile uint8_t *)0xC0C002B0u)
#define MY_CALL(i)    ((const volatile uint8_t *)(0xC0C002B1u + (uint32_t)(i) * 12u))

uint32_t dmr_my_id(void);                       /* menu.c: Configuration > System > DMR ID, 0 = not set */
uint32_t nxdn_my_id(void);                      /* menu.c: Configuration > System > NXDN ID, 0 = not set */

static uint32_t txcfg_seq;
uint32_t p25_tx_nac(void);                      /* menu.c: menu 998 P25 NAC (fixed, or learned / 0x293) */
void p25_nac_heard(uint32_t nac);               /* menu.c: Auto learns the NAC of received P25 calls */
static uint32_t p25_nac_rx, p25_nac_band;      /* last received P25 NAC + 1 (0 = none) and its band; stored from the
                                                   UI task, only for a band set up to transmit P25 (see ur_update) */
uint32_t dmr_simplex(void);                                             /* trim.c */
extern uint8_t mmdvm_term, mmdvm_hot;                                   /* mmdvm.c: terminal / hotspot mode in effect */
extern uint8_t mmdvm_host_cc;                                           /* mmdvm.c: the host's DMR colour code */
static uint32_t tx_cc(uint32_t band)                                    /* terminal mode: the MMDVM host's */
{
    return mmdvm_term && mmdvm_host_cc < 16u ? mmdvm_host_cc : dmr_cc(band);
}
static uint32_t t3_word(uint32_t band);
static void publish_txcfg(uint32_t band, const urmode_t *m)
{
    uint32_t mode = m->kind == 3 ? 3u | (uint32_t)m->flco << 8 | (uint32_t)m->slot << 24        /* NXDN: RAN */
                  : m->kind == 5 ? 5u | p25_tx_nac() << 8 | (uint32_t)m->flco << 20 | 1u << 21  /* P25: NAC, unit call */
                                 : (uint32_t)m->kind | (uint32_t)m->flco << 8 | (uint32_t)m->slot << 16;
    uint32_t c[3];
    const volatile uint8_t *my = MY_CALL(MY_SEL < 6 ? MY_SEL : 0);
    int i;
    for (i = 0; i < 12; i++) {
        uint8_t ch = i < 8 ? my[i] : ' ';
        if (ch < 0x21 || ch > 0x7E) ch = ' ';
        ((uint8_t *)c)[i] = ch;
    }
    uint32_t id = m->kind == 4 ? m->dst2 : m->kind == 3 ? nxdn_my_id() : dmr_my_id();   /* source ID; 0 = not set:
                                                    the key-up stays D-STAR. M17: text 5 */
    if (m->kind == 1 && t3_word(band) && name_id(band)) id = name_id(band);   /* Tier III channel's own ID */
    if (dmr_simplex()) mode |= 1u << 31;        /* menu 997 DMR Hotspot = Simplex: no walk (unused mode bit) */
    if (m->kind == 1) mode |= tx_cc(band) << 24 | 1u << 28;                 /* colour code (bit 28: valid, 0 allowed) */
    if (TXCFG[0] == TXCFG_MAGIC && TXCFG[1] == mode && TXCFG[2] == m->dst && TXCFG[3] == id
        && TXCFG[5] == c[0] && TXCFG[6] == c[1] && TXCFG[7] == c[2]) return;
    TXCFG[1] = mode; TXCFG[2] = m->dst; TXCFG[3] = id;
    TXCFG[5] = c[0]; TXCFG[6] = c[1]; TXCFG[7] = c[2];
    TXCFG[4] = ++txcfg_seq;
    TXCFG[0] = TXCFG_MAGIC;
}

/* ---- per-channel receive modes (layout = rxmode_read() in dmr/dsp/hook.c) ----
 * Each band monitors only what its channel is for:
 *   DV/DR channel (band A): the UR field: DMR / YSF / NXDN / M17 target -> that mode only, else D-STAR only;
 *   any other channel: a memory name starting "DMR", "YSF", "NXDN", "M17" or "P25" -> that mode only,
 *                      else FM + POCSAG (VFO, unnamed, other names). */
#define RXCFG         ((volatile uint32_t *)0x80001FC0u)
#define RXCFG_MAGIC   0x444D5852u       /* "RXMD" */
enum { RXM_DMR = 1, RXM_YSF, RXM_NXDN, RXM_M17, RXM_DSTAR, RXM_FM, RXM_P25 };

/* Battery saver (research/battery_saver.md): the radio task asks each band's mode module for a status (1 idle,
 * 2 busy, 3 undecided) and sleeps when all are idle. The DV/DR module calls a carrier idle once 2 s pass without
 * D-STAR sync, so a YSF/DMR/... carrier on our channel let the radio sleep (S-meter and busy LED dropouts). Its
 * vtable slot +0x20 comes here: on a band set to one of our modes a carrier counts as busy, as the FM module does. */
#define DV_SAVER_ORIG ((int (*)(int))0xc00f23e9u)
#define SAVER_BUSY(b) (*(volatile const uint8_t *)(0xC235CFA8u + (uint32_t)(b) * 0xCu + 1u))   /* 1 carrier */
int dv_saver(int b);
int dv_saver(int b)                                     /* radio task; b = 1 band A, 2 band B */
{
    int r = DV_SAVER_ORIG(b);
    if (r != 2 && (b == 1 || b == 2) && RXCFG[0] == RXCFG_MAGIC) {
        uint32_t m = RXCFG[b] & 0x3Fu;                  /* rx_mode(): [1] band A, [2] band B */
        if (m != RXM_DSTAR && m != RXM_FM && SAVER_BUSY(b) == 1) r = 2;
    }
    return r;
}
static uint32_t rx_mode(uint32_t band)
{
    uint8_t cls = BAND_CLASS(band);
    if (cls == 2 || cls == 3) {
        urmode_t m;
        parse_ur(band, &m);
        return m.kind >= 1 && m.kind <= 4 ? (uint32_t)m.kind : m.kind == 5 ? RXM_P25 : RXM_DSTAR;
    }
    {
        const volatile uint8_t *n = band_name(band);
        if (n) {
            if (name_has(n, "DMR")) return RXM_DMR;
            if (name_has(n, "YSF")) return RXM_YSF;
            if (name_has(n, "NXDN")) return RXM_NXDN;
            if (name_has(n, "M17")) return RXM_M17;
            if (name_has(n, "P25")) return RXM_P25;
        }
    }
    return RXM_FM;
}

/* DMR receive filters (menu 651), per band, both can be DV/DR: the TG of a group-call UR ("TG91") with TG / TG+TS
   Filter, 0 = all calls (no group-call target, private calls); the UR's timeslot ("TG91" TS2, "TG91/1", memory name
   "... TS1") with TS / TG+TS Filter, 0 = both. Returns TG << 8 | TS << 6 for the RXCFG mode word. */
static uint32_t rx_filter(uint32_t band)
{
    uint8_t cls = BAND_CLASS(band);
    uint32_t f = dmrmon_get(), r = 0;
    urmode_t m;
    if (f == 3u || (cls != 2 && cls != 3)) return 0;
    parse_ur(band, &m);
    if (m.kind != 1) return 0;
    if (f != 1u && m.flco == 0 && m.dst <= 0xFFFFFFu) r = m.dst << 8;
    if (f != 0 && (m.slot == 1 || m.slot == 2)) r |= (uint32_t)m.slot << 6;
    return r;
}

/* DMR Tier III channel (dsp t3.c): a DV / DR channel with a DMR UR ("TG91" group call, "PC9990" private call) and
   the word "T3" in its memory name. A TG is the registration subscription and the PTT target; the site picks the
   timeslot. Returns the RXCFG mode word (DMR | bit 5 | private bit 6 | target << 8), 0 = not one */
static uint32_t t3_word(uint32_t band)
{
    urmode_t m;
    uint8_t cls = BAND_CLASS(band);
    if ((cls != 2 && cls != 3) || !name_flag(band, "T3")) return 0;
    parse_ur(band, &m);
    if (m.kind != 1 || (m.flco != 0 && m.flco != 3) || m.dst > 0xFFFFFFu) return 0;
    return RXM_DMR | 0x20u | (m.flco == 3 ? 0x40u : 0u) | m.dst << 8;    /* bit 6: a private call (UR "PC9990") */
}

int ui_t3(uint32_t band) { return t3_word(band & 1u) != 0; }

/* Tier III status per display band, from the DSP (class 0 cmd 0x68 {band, status}, callerid.c): 0 off, 1 no site
   (no Aloha for 3 s), 2 registering, 3 registered, 4 in a call, 5 registration failed. Shown after the label */
static volatile uint8_t t3_st[2];
void skin_poke(void);
void t3_msg(const volatile uint8_t *d)
{
    uint8_t b = d[0] & 1u, st = d[1];
    if (st > 5) return;
    if (t3_st[b] != st) { t3_st[b] = st; skin_poke(); }
}
static const char *const t3_word_txt[6] = { "", "NOSITE", "...", "REG", "CALL", "NOREG" };

static void publish_rxcfg(void)
{
    uint32_t a = t3_word(0), b = t3_word(1);          /* [1], [2]: mode | TS << 6 | TG << 8 (Tier III: bit 5, TG) */
    if (!a) a = rx_mode(0) | rx_filter(0);
    if (!b) b = rx_mode(1) | rx_filter(1);
    uint32_t cc = 0xCC010000u | dmr_cc(1) << 8 | dmr_cc(0)          /* DMR colour code to receive, per band */
                | (agc_get() ? 0x80u | (agc_get() - 1u) << 12 : 0);  /* bit 7: Voice AGC (650), 12-13 level */
    if (RXCFG[0] == RXCFG_MAGIC && RXCFG[1] == a && RXCFG[2] == b && RXCFG[3] == cc) return;
    RXCFG[1] = a; RXCFG[2] = b; RXCFG[3] = cc;
    RXCFG[0] = RXCFG_MAGIC;
}

#define UR_W 15                        /* UR line: 16 cols of 12x24, last one not drawn */
static char ur_txt[2][UR_W + 1];
static int ur_buf;
/* replace the active band's UR call line (idx 3: type 6 / 10) for DMR / YSF channels */
int sd_tg_lookup(uint32_t id, const char **name);                       /* sdlook.c */
static urmode_t ur_last;                                               /* what the UR line shows (for TG names) */
static int ur_last_sel = -1;

/* the target label of a band's UR ("DMR TG91 TS2", "YSF ALL", ...) into t[40]; 0 = none (stock's UR line stays) */
static int ur_label(int sel, const urmode_t *m, char *t)
{
    char *p = t;
    int i;
    /* the talkgroup's name is shown by the received-call display (ds_call), not here: it overlapped other screens */
    if (m->kind == 1 && t3_word((uint32_t)sel)) {
        p = put_s(p, m->flco ? "DMR T3 PC" : "DMR T3 TG"); p = put_dec(p, m->dst);   /* Tier III: the site picks the slot */
        if (t3_st[sel & 1]) { *p++ = ' '; p = put_s(p, t3_word_txt[t3_st[sel & 1]]); }     /* "DMR T3 TG9 REG" */
        *p = 0;
        if (p - t > UR_W) { for (i = 0; t[i + 4]; i++) t[i] = t[i + 4]; t[i] = 0; }   /* drop "DMR " */
    } else if (m->kind == 1) {
        p = put_s(p, "DMR ");
        p = put_s(p, m->flco ? "PC" : "TG"); p = put_dec(p, m->dst);
        {   /* "DMR TG91 TS2", "TG91 TS2 CC7" (a colour code other than 1 is shown), "TG3112345/2 C7" */
            uint32_t cc = tx_cc((uint32_t)sel);
            char *q = p;
            p = put_s(p, " TS"); *p++ = (char)('0' + m->slot);
            if (cc != 1u) { p = put_s(p, " CC"); p = put_dec(p, cc); }
            if (p - t > UR_W + 4) {
                p = q; *p++ = '/'; *p++ = (char)('0' + m->slot);
                if (cc != 1u) { p = put_s(p, " C"); p = put_dec(p, cc); }
            }
        }
        *p = 0;
        if (p - t > UR_W) { for (i = 0; t[i + 4]; i++) t[i] = t[i + 4]; t[i] = 0; }   /* drop "DMR " */
    } else if (m->kind == 3) {
        p = put_s(p, "NXDN ");
        p = put_s(p, m->flco ? "ID" : "TG"); p = put_dec(p, m->dst);
        if (!nxdn_my_id()) p = put_s(p, " NOID");
        *p = 0;
    } else if (m->kind == 4) {
        /* as the DSP maps it (hook.c m17_tx_setup) */
        char d[6];
        int k;
        for (k = 0; k < 5; k++) d[k] = (char)(((k < 4 ? m->dst : m->dst2) >> (8 * (k & 3))) & 0xFF);
        d[5] = 0;
        p = put_s(p, "M17 ");
        if (d[0] == 'A' && d[1] == 'L' && d[2] == 'L' && !d[3]) p = put_s(p, "@ALL");
        else if (d[0] >= '0' && d[0] <= '9' && d[1] >= '0' && d[1] <= '9' && d[2] >= '0' && d[2] <= '9'
                 && d[3] >= 'A' && d[3] <= 'Z' && !d[4]) {
            p = put_s(p, "M17-"); *p++ = d[0]; *p++ = d[1]; *p++ = d[2]; *p++ = ' '; *p++ = d[3];
        } else p = put_s(p, d);
        *p = 0;
    } else if (m->kind == 5) {
        p = put_s(p, m->flco ? "P25 U" : "P25 TG"); p = put_dec(p, m->dst);
        *p = 0;
    } else if (m->kind == 2) {
        p = put_s(p, "YSF ");
        if (m->dst) { p = put_s(p, "DG"); p = put_dec(p, m->dst); } else p = put_s(p, "ALL");
        *p = 0;
    } else if (m->kind == 0 && mmdvm_term && (BAND_CLASS(sel) == 2 || BAND_CLASS(sel) == 3)) {
        p = put_s(p, "MMDVM TERMINAL");      /* menu 997: this band's key-ups go to the MMDVM host, transmitter off */
        *p = 0;
    } else if (m->kind == 0 && mmdvm_hot && sel == 0 && (BAND_CLASS(sel) == 2 || BAND_CLASS(sel) == 3)) {
        p = put_s(p, "MMDVM HOTSPOT");       /* menu 997: band A is the MMDVM host's D-STAR RF side */
        *p = 0;
    } else return 0;
    return 1;
}

static void post_ur(int sel, const urmode_t *m)
{
    char t[40], *o;
    int n;
    ur_last = *m; ur_last_sel = sel;
    if (!ur_label(sel, m, t)) return;
    o = ur_txt[ur_buf ^= 1];
    for (n = 0; t[n] && n < UR_W; n++) o[n] = t[n];
    for (; n < UR_W; n++) o[n] = ' ';
    o[UR_W] = 0;
    post_text(sel ? 10 : 6, o);
}

/* Fs task: the TG database answered */

/* after every stock redraw pass (UI task): publish the PTT band's target, override the UR line */
void trim_poll(void);                                                   /* trim.c */
static void mode_icon_sync(int band);
static void amp_check(void);
static void ur_update(uint16_t bits)
{
    urmode_t m;
    int sel = DISP_SEL & 1;
    parse_ur((uint32_t)sel, &m);
    if (p25_nac_rx) {
        /* menu 998 Auto learns only from a band in DV/DR mode whose UR is a P25 TX target (the hotspot or repeater
           we talk to), not from P25 heard on an FM memory "P25..." (another system, other NAC) */
        urmode_t pm;
        uint8_t cls = BAND_CLASS(p25_nac_band);
        parse_ur(p25_nac_band, &pm);
        if ((cls == 2 || cls == 3) && pm.kind == 5) p25_nac_heard(p25_nac_rx - 1u);
        p25_nac_rx = 0;
    }
    publish_txcfg((uint32_t)sel, &m);
    publish_rxcfg();
    trim_poll();
    if (bits & 0x7F) post_ur(sel, &m);
    mode_icon_sync(0); mode_icon_sync(1);          /* a channel / UR / mode change can change our icon */
    amp_check();                                   /* ... or close our speaker source (amp_sync) */
}

/* ---- received-call line ---- */
#define CALL_W 24
static char call_txt[2][CALL_W + 1];   /* posted text must stay valid: two buffers, alternated */
static int call_buf, call_band = -1, call_live;
static const char *call_tag;   /* 2-letter prefix instead of RX/LH (e.g. "PG"), 0 = calls */
static char call_body[40];     /* text after the tag (pager lines) */

/* Speaker amplifier for our modes. The amp (task 0xd) runs only while an audio source wants it; a band's source opens
   with the radio task's "band AF open" message 0x00d10801 {_, band} and closes with 0x00d10a01 {band}. In DR mode the
   stock never opens it for YSF / NXDN / P25 / M17 (it only does for D-STAR and FM it detects), so the decoded voice the
   DSP writes to the speaker stays silent. We send the same messages for the call's band while a call is live, unless
   the stock already has that band's source open (mask 0xC235DE7C bit 3 + band), and close only what we opened. */
#define MSG_ALLOC_W  ((int (*)(uint32_t, uint32_t, void **))0xc001c613u)
#define MSG_SEND_W   ((void (*)(uint32_t, void *))0xc001c4e5u)
#define MSG_DONE     ((void (*)(void))0xc001ada1u)
#define AUDIO_SRC_MASK (*(volatile const uint32_t *)0xC235DE7Cu)
static int amp_band = -1;                      /* the band whose AF source we opened, -1 = none */

/* message {u16 src, u16 dest, u32 event, u16 0, u16 len} + payload, as the stock builder 0xc00c7a92 / sender 0xc00c7b16 */
static void task_msg(uint32_t src, uint32_t dest, uint32_t id, const uint8_t *pl, uint32_t len)
{
    uint8_t *b = 0;
    uint32_t i;
    MSG_ALLOC_W(0x10, 12 + len, (void **)&b); MSG_DONE();
    if (!b || b == (uint8_t *)-1) return;
    *(uint16_t *)b = (uint16_t)src; *(uint16_t *)(b + 2) = (uint16_t)dest; *(uint32_t *)(b + 4) = id;
    *(uint16_t *)(b + 8) = 0; *(uint16_t *)(b + 10) = (uint16_t)len;
    for (i = 0; i < len; i++) b[12 + i] = pl[i];
    MSG_SEND_W(dest, b); MSG_DONE();
}
uint32_t af_msgs;                              /* AF open / close messages sent (callerid.c AF_DEBUG) */
static void af_msg(uint32_t id, uint8_t b12, uint8_t b13)
{
    af_msgs++;
    uint8_t pl[4] = { b12, b13, 0, 0 };
    task_msg(0x10, 0xD, id, pl, 4);
}

static void amp_sync(int want)
{
    /* a mode change (DV -> DR) makes the radio task close the band's source, ours included: open it again */
    if (want >= 0 && want == amp_band && !(AUDIO_SRC_MASK & (1u << (3 + want)))) amp_band = -1;
    if (want == amp_band) return;
    if (amp_band >= 0) { af_msg(0x00D10A01u, (uint8_t)amp_band, 0); amp_band = -1; }
    if (want >= 0 && !(AUDIO_SRC_MASK & (1u << (3 + want)))) { af_msg(0x00D10801u, 1, (uint8_t)want); amp_band = want; }
}

static void amp_check(void) { amp_sync(call_live && !call_tag && call_band >= 0 ? call_band : -1); }

/* the current / last call for the main screen (skin.c): kind 0 DMR, 1 YSF, 2 NXDN, 3 M17, 4 P25, 5 a POCSAG page */
struct sk_call_s { uint8_t live, band, kind, hh, mm; char call[12], sub[32], dst[24]; uint32_t secs; } sk_call;
static void skc_text(char *d, unsigned n, const char *q) { unsigned i; for (i = 0; i + 1 < n && q && q[i]; i++) d[i] = q[i]; d[i] = 0; }
uint32_t ui_rx_mode(uint32_t band) { return rx_mode(band & 1u); }
/* for the main screen (skin.c): a band's target label now, and whether a posted text is ours (post_ur's) */
int ui_ur_label(uint32_t band, char *t)
{
    urmode_t m;
    uint8_t cls = BAND_CLASS(band & 1u);
    if (cls != 2 && cls != 3) return 0;
    parse_ur(band & 1u, &m);
    return ur_label((int)(band & 1u), &m, t);
}
int ui_is_ur_txt(const char *t) { return t == ur_txt[0] || t == ur_txt[1]; }

static void call_post(void)
{
    amp_check();
    if (call_band >= 0) { sk_call.band = (uint8_t)call_band; sk_call.live = (uint8_t)call_live; }
    int single = SINGLE_FLAG != 0, sel = DISP_SEL & 1, type, i, n = 0;
    int w = single ? 18 : 24;          /* region cols - 1 (the last column is not drawn); longer text is dropped */
    char *t;
    const char *p;
    if (call_band < 0) return;
    /* DR: the stock screen owns that line (its route display) and its D-STAR call record shows the caller (ds_call):
       ours there would fight it and blink */
    /* received calls are shown by the stock D-STAR call display (ds_call); this line is only for pager tags */
    if (!call_tag) return;
    if (call_band == sel && BAND_CLASS(call_band) == 2) return;   /* DR: the stock screen owns that line */
    /* active side's line in dual mode; hidden side's strip line in single mode */
    type = single ? (sel ? 7 : 11) : (sel ? 11 : 7);
    t = call_txt[call_buf ^= 1];
    if (call_band != sel) { t[n++] = call_band ? 'B' : 'A'; t[n++] = ':'; }
    if (call_tag) { t[n++] = call_tag[0]; t[n++] = call_tag[1]; t[n++] = ' '; }
    else { t[n++] = call_live ? 'R' : 'L'; t[n++] = call_live ? 'X' : 'H'; t[n++] = ' '; }
    for (p = call_body; *p && n < w; ) t[n++] = *p++;
    for (i = n; i < w; i++) t[i] = ' ';        /* cover a longer previous text */
    t[w] = 0;
    post_text(type, t);
}

/* ---- the stock D-STAR received-call display (research/arm_modes_ui.md Q3, research/callsign_dstar.md) ----
 * Our calls are posted to task 0x10 as the D-STAR protocol task does for a received header: 0x00ED0002 at the start,
 * 0x00ED0102 kind 1 (MY / suffix / RPT1 / RPT2 / UR) and kind 2 (20-char message), 0x00ED0302 at the end. The stock
 * then shows the caller as for D-STAR (scroll line or pop-up per "RX Callsign Display", active band only), and writes
 * its RX history and SD log at the end. Callsigns: 8 chars, A-Z 0-9 '/' space (0xc0019c18). */
static struct { int live, band, kind; uint8_t my[8], sfx[4], ur[8], rpt[16], msg[20]; } ds;   /* kind: as urmode_t */

/* ---- our band mode icons (modeicon.c, research/mode_icons.md) ----
 * In DV and DR a band shows our mode's icon while one of our calls is live on it; in DV also while the channel's UR
 * selects one of our modes. The display task asks od74_mode_kind() each time it draws a band's mode icon (7..10). */
#define ICON_POST  ((void (*)(int, int, int))0xc0037f19u)    /* post (side, icon, variant) to the display task */
#define MODE_ICON  ((void (*)(int))0xc0054159u)               /* stock: pick and post a band's mode icon */
static int icon_kind[2];                                      /* what each band's icon shows now (0 = stock) */
static int mode_kind_now(uint32_t band, int *steady)
{
    int cls = BAND_CLASS(band & 1u);
    *steady = 0;
    if (cls != 2 && cls != 3) return 0;
    if (ds.live && ds.band == (int)(band & 1u)) { *steady = 1; return ds.kind; }   /* steady: not the blinking FM */
    { urmode_t u; parse_ur(band & 1u, &u); if (u.kind >= 1 && u.kind <= 5) return u.kind; }   /* DV and DR: the UR
                                                  target is what the band receives (rx_mode), during a call and after */
    return 0;
}
int od74_mode_kind(uint32_t band, uint32_t icon, int *steady)
{
    (void)icon;
    return mode_kind_now(band, steady);
}
#define CALL_POPUP (*(volatile uint8_t *)0xC235D510u)        /* stock call display state: 2, 3 = pop-up open */
static void mode_icon_sync(int band)                          /* redraw the band's icon if our choice changed */
{
    int st, k = mode_kind_now((uint32_t)band, &st);
    if (k == icon_kind[band]) return;
    if (CALL_POPUP >= 2) return;      /* the call pop-up covers the icon: forcing it now drew it over the pop-up;
                                         the screen is redrawn when the pop-up closes, and this catches up then */
    icon_kind[band] = k;
    ICON_POST(band ? 1 : 0, 10, 3);                           /* clears the icon state at that rectangle */
    MODE_ICON(band);                                          /* stock re-posts the icon: drawn through ours */
}
static void ds_field(uint8_t *f, int n, const char *q)
{
    int i;
    for (i = 0; i < n; i++) {
        char c = q && *q ? *q++ : ' ';
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (n < 16 && !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/')) c = ' ';
        if (n >= 16 && (c < ' ' || c > '~')) c = ' ';
        f[i] = (uint8_t)c;
    }
}
static int ds_set(uint8_t *f, int n, const char *q)
{
    uint8_t t[20];
    int i, d = 0;
    ds_field(t, n, q);
    for (i = 0; i < n; i++) { if (f[i] != t[i]) d = 1; f[i] = t[i]; }
    return d;
}
/* rpt: up to 16 chars shown in the RPT1 / RPT2 fields (the DMR talkgroup's name), 0 = "DIRECT" as a simplex D-STAR call */
static void ds_call(int band, const char *my, const char *sfx, const char *ur, const char *rpt, const char *msg)
{
    uint8_t pl[0x3E];
    int i, chg;
    if (ds.live && ds.band != band) { pl[0] = (uint8_t)(ds.band + 1); pl[1] = 1; pl[2] = 0; pl[3] = 0; task_msg(0x0E, 0x10, 0x00ED0302u, pl, 4); ds.live = 0; mode_icon_sync(ds.band); }
    chg = !ds.live;
    chg |= ds_set(ds.my, 8, my); chg |= ds_set(ds.sfx, 4, sfx); chg |= ds_set(ds.ur, 8, ur);
    chg |= ds_set(ds.rpt, 16, rpt && rpt[0] ? rpt : "DIRECT  DIRECT");
    i = ds_set(ds.msg, 20, msg);
    if (!chg && !i) return;
    ds.kind = sfx[0] == 'D' ? 1 : sfx[0] == 'Y' ? 2 : sfx[0] == 'N' ? 3 : sfx[0] == 'M' ? 4 : 5;
    if (!ds.live) {                                        /* RX start: clears the stock's received-call state */
        pl[0] = (uint8_t)(band + 1); pl[1] = 1; pl[2] = 0; pl[3] = 0;
        task_msg(0x0E, 0x10, 0x00ED0002u, pl, 4);
        ds.live = 1; ds.band = band; i = 1;
        mode_icon_sync(band);
    }
    for (chg = 0; chg < 0x3E; chg++) pl[chg] = 0;
    pl[0] = (uint8_t)(band + 1); pl[1] = 1;
    for (chg = 0; chg < 8; chg++) { pl[2 + chg] = ds.my[chg]; pl[0x0E + chg] = ds.rpt[chg]; pl[0x16 + chg] = ds.rpt[8 + chg]; pl[0x1E + chg] = ds.ur[chg]; }
    for (chg = 0; chg < 4; chg++) pl[10 + chg] = ds.sfx[chg];
    for (chg = 0; chg < 20; chg++) pl[0x26 + chg] = ds.msg[chg];
    pl[0x3B] = 0x5F; pl[0x3C] = 0x5F; pl[0x3D] = 0;     /* no EMR / BK flag, no code squelch */
    task_msg(0x0E, 0x10, 0x00ED0102u, pl, 0x3E);           /* header: callsigns */
    if (i) { pl[1] = 2; task_msg(0x0E, 0x10, 0x00ED0102u, pl, 0x3E); }   /* message line */
}
static void ds_end(void)
{
    uint8_t pl[4];
    if (!ds.live) return;
    pl[0] = (uint8_t)(ds.band + 1); pl[1] = 1; pl[2] = 0; pl[3] = 0;   /* as the stock's end pattern (A1) */
    task_msg(0x0E, 0x10, 0x00ED0302u, pl, 4);
    ds.live = 0;
    mode_icon_sync(ds.band);
}

/* ---- last heard: one CSV line per received call (sdlook.c appends it to LASTHEARD.CSV) ---- */
#define TIME_GET   ((void (*)(uint8_t *, int))0xc001a89fu)   /* 6 bytes YY MM DD hh mm ss (binary); 1 = read the RTC */
#define BAND_FREQ(b) (*(volatile uint32_t *)(0xC235C1A0u + (b) * 0x28u))   /* current channel RX frequency, Hz */
void sd_log_line(const char *s, unsigned n);                            /* sdlook.c */
int sd_dmr_lookup(uint32_t id, const char **call, const char **name);   /* sdlook.c */
static struct { int live, ysf, band, pc; uint32_t src, dst, freq; uint8_t t0[6]; char call[11], dcall[11]; } lh;   /* ysf: 0 DMR, 1 YSF, 2 NXDN, 3 M17 */

static char *put_2(char *p, unsigned v) { *p++ = (char)('0' + v / 10 % 10); *p++ = (char)('0' + v % 10); return p; }
static char *put_txt(char *p, char *e, const char *q)
{
    while (*q && p < e) { char c = *q++; *p++ = (c == ',' || c < ' ' || c > '~') ? ' ' : c; }
    return p;
}
static void lh_start(int ysf, int band, uint32_t src, uint32_t dst, int pc, const char *call)
{
    int i;
    lh.live = 1; lh.ysf = ysf; lh.band = band; lh.src = src; lh.dst = dst; lh.pc = pc;
    lh.freq = BAND_FREQ(band & 1);
    for (i = 0; i < 10 && call && call[i]; i++) lh.call[i] = call[i];
    lh.call[i] = 0;
    lh.dcall[0] = 0;
    TIME_GET(lh.t0, 1);
}
static void lh_end(void)
{
    static char line[128];
    char *p = line, *e = line + sizeof line - 3;
    uint8_t t1[6];
    const char *call = 0, *name = 0;
    int32_t secs;
    if (!lh.live) return;
    lh.live = 0;
    TIME_GET(t1, 1);
    secs = ((int32_t)t1[3] * 3600 + t1[4] * 60 + t1[5]) - ((int32_t)lh.t0[3] * 3600 + lh.t0[4] * 60 + lh.t0[5]);
    if (secs < 0) secs += 86400;
    sk_call.secs = (uint32_t)secs;
    *p++ = '2'; *p++ = '0'; p = put_2(p, lh.t0[0]); *p++ = '-'; p = put_2(p, lh.t0[1]); *p++ = '-'; p = put_2(p, lh.t0[2]);
    *p++ = ' '; p = put_2(p, lh.t0[3]); *p++ = ':'; p = put_2(p, lh.t0[4]); *p++ = ':'; p = put_2(p, lh.t0[5]); *p++ = ',';
    p = put_s(p, lh.ysf == 1 ? "YSF," : lh.ysf == 2 ? "NXDN," : lh.ysf == 3 ? "M17," : lh.ysf == 4 ? "P25," : "DMR,");
    p = put_dec(p, lh.freq / 1000000u); *p++ = '.';
    { uint32_t f = lh.freq % 1000000u; int k; for (k = 100000; k; k /= 10) *p++ = (char)('0' + f / (uint32_t)k % 10); }
    *p++ = ',';
    if (!lh.ysf || lh.ysf == 4) { p = put_dec(p, lh.src); sd_dmr_lookup(lh.src, &call, &name); }   /* P25 IDs: DMR IDs */
    else if (lh.ysf == 2) p = put_dec(p, lh.src);
    *p++ = ',';
    p = put_txt(p, e, (lh.ysf == 1 || lh.ysf == 3) ? lh.call : (call ? call : "")); *p++ = ',';
    p = put_txt(p, e, name ? name : ""); *p++ = ',';
    if (lh.ysf == 3) { p = put_s(p, "TO,"); p = put_txt(p, e, lh.dcall); *p++ = ','; }
    else {
        p = put_s(p, lh.ysf == 1 ? "DG," : lh.pc ? "PC," : "TG,");
        p = put_dec(p, lh.dst); *p++ = ',';
    }
    p = put_dec(p, (uint32_t)secs);
    *p++ = '\r'; *p++ = '\n';
    sd_log_line(line, (unsigned)(p - line));
}

static void skc_set(int kind, const char *call, const char *sub, const char *dst)
{
    sk_call.kind = (uint8_t)kind;
    skc_text(sk_call.call, sizeof sk_call.call, call);
    skc_text(sk_call.sub, sizeof sk_call.sub, sub);
    skc_text(sk_call.dst, sizeof sk_call.dst, dst);
    sk_call.hh = lh.t0[3]; sk_call.mm = lh.t0[4];
}

/* current DMR call (for the SD lookup answer, which arrives later from the Fs task) */
static uint32_t dmr_src, dmr_dst;
static int dmr_pc, dmr_p25, dmr_ts;
static uint32_t dmr_nac;                        /* P25 call: NAC + 1 (p25_nac_rx is consumed by ur_update) */              /* dmr_ts: timeslot 1 / 2, 0 = unknown (and P25) */                     /* dmr_p25: the current call is P25 (same IDs, "P25 " prefix) */
static void dmr_ds(int band, const char *call, const char *name)
{
    char my[12], ur[12], msg[32], *p;
    const char *q, *tg = 0;
    char nac[8];
    if (!dmr_pc && !dmr_p25) sd_tg_lookup(dmr_dst, &tg);   /* TGS.DB: BrandMeister DMR talkgroups, not P25 */
    if (dmr_p25 && dmr_nac) {                             /* P25: "Alex (NAC 293)", the NAC in hex as usual */
        static const char hx[] = "0123456789ABCDEF";
        uint32_t v = dmr_nac - 1u;
        nac[0] = 'N'; nac[1] = 'A'; nac[2] = 'C'; nac[3] = ' ';
        nac[4] = hx[(v >> 8) & 15]; nac[5] = hx[(v >> 4) & 15]; nac[6] = hx[v & 15]; nac[7] = 0;
        tg = nac;
    }           /* cached; else ui_tg_name posts again when it arrives */
    if (call && call[0]) { for (p = my, q = call; *q && p < my + 8; ) *p++ = *q++; *p = 0; }
    else *put_dec(my, dmr_src) = 0;
    /* UR as the channel's (parse_ur): DMR "TG91/1", "T2625099", "PC1234567" -> "P1234567"; P25 "P2510", "U1234567" */
    p = ur;
    if (dmr_p25) { p = put_s(p, dmr_pc ? "U" : "P25"); p = put_dec(p, dmr_dst); }
    else {
        char d[10];
        int nd = (int)(put_dec(d, dmr_dst) - d);
        *p++ = dmr_pc ? 'P' : 'T';
        if (nd <= 6) *p++ = dmr_pc ? 'C' : 'G';
        p = put_dec(p, dmr_dst);
        if (dmr_ts && (p - ur) + 2 <= 8) { *p++ = '/'; *p++ = (char)('0' + dmr_ts); }
    }
    *p = 0;
    {
        char id[12], dst[16], *q2;
        *put_dec(id, dmr_src) = 0;
        q2 = put_s(dst, dmr_pc ? "PC " : "TG "); *put_dec(q2, dmr_dst) = 0;
        skc_set(dmr_p25 ? 4 : 0, call && call[0] ? call : id, name, dst);
    }
    /* message line (20 chars): "Alex (Worldwide)"; the talkgroup's name is cut, never the person's, and is left out
       when fewer than 4 of its chars fit; without a name in USERS.DB the talkgroup's name alone */
    p = msg;
    if (name && name[0]) for (q = name; *q && p < msg + 20; ) *p++ = *q++;
    if (tg && tg[0]) {
        int room = 20 - (int)(p - msg) - (p > msg ? 3 : 0);   /* " (" + ")" */
        if (p == msg) for (q = tg; *q && p < msg + 20; ) *p++ = *q++;
        else if (room >= 4) {
            *p++ = ' '; *p++ = '(';
            for (q = tg; *q && room > 0; room--) *p++ = *q++;
            *p++ = ')';
        }
    }
    *p = 0;
    ds_call(band, my, dmr_p25 ? "P25 " : "DMR ", ur, 0, msg);
}

/* from the DSP-message hook (callerid.c): DMR LC payload src[3] dst[3] flco band ... */
void ui_dmr(const volatile uint8_t *d)
{
    const char *call = 0, *name = 0;
    call_tag = 0;
    dmr_src = ((uint32_t)d[0] << 16) | ((uint32_t)d[1] << 8) | d[2];
    dmr_dst = ((uint32_t)d[3] << 16) | ((uint32_t)d[4] << 8) | d[5];
    dmr_pc = (d[6] & 0x3F) == 3; dmr_p25 = 0; dmr_ts = d[11] <= 2 ? d[11] : 0;
    if (lh.live && (lh.ysf || lh.src != dmr_src || lh.dst != dmr_dst)) lh_end();   /* new call without an end */
    if (!lh.live) lh_start(0, d[7] & 1, dmr_src, dmr_dst, dmr_pc, 0);
    sd_dmr_lookup(dmr_src, &call, &name);         /* cached: names now; else asks the Fs task (ui_dmr_name later) */
    call_band = d[7] & 1; call_live = 1;
    dmr_ds(call_band, call, name);
    call_post();
    DISP_REFRESH();
    LAMP_REQUEST(0, 0);
}

/* P25 (DSP cmd 0x59): src[3] dst[3] lcf band nac[2]: as DMR (P25 source IDs are DMR IDs on the networks) */
void ui_p25(const volatile uint8_t *d)
{
    const char *call = 0, *name = 0;
    call_tag = 0;
    dmr_src = ((uint32_t)d[0] << 16) | ((uint32_t)d[1] << 8) | d[2];
    dmr_dst = ((uint32_t)d[3] << 16) | ((uint32_t)d[4] << 8) | d[5];
    dmr_pc = (d[6] & 0x3F) == 3; dmr_p25 = 1; dmr_ts = 0;
    p25_nac_rx = 1u + ((((uint32_t)d[8] << 8) | d[9]) & 0xFFFu); p25_nac_band = d[7] & 1u; dmr_nac = p25_nac_rx;
    if (lh.live && (lh.ysf != 4 || lh.src != dmr_src || lh.dst != dmr_dst)) lh_end();
    if (!lh.live) lh_start(4, d[7] & 1, dmr_src, dmr_dst, dmr_pc, 0);
    sd_dmr_lookup(dmr_src, &call, &name);
    call_band = d[7] & 1; call_live = 1;
    dmr_ds(call_band, call, name);
    call_post();
    DISP_REFRESH();
    LAMP_REQUEST(0, 0);
}

/* Fs task: the SD database answered for id */
void ui_dmr_name(uint32_t id, const char *call, const char *name)
{
    if (id != dmr_src || call_band < 0) return;
    if (call_live) dmr_ds(call_band, call, name);
    call_post();
    DISP_REFRESH();
}

/* YSF: source callsign[10] (space padded), band, DG-ID, FICH DT (0 / 2 V/D = "DN", 3 VW, 1 data) */
void ui_ysf(const volatile uint8_t *d)
{
    int n = 10, i;
    call_tag = 0;
    while (n > 0 && (d[n - 1] == ' ' || d[n - 1] == 0)) n--;
    {
        char cs[11];
        for (i = 0; i < n; i++) { char c = (char)d[i]; cs[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
        cs[n] = 0;
        if (lh.live && (lh.ysf != 1 || lh.dst != d[11])) lh_end();
        if (!lh.live) lh_start(1, d[10] & 1, 0, d[11], 0, cs);
        { char dg[8]; *put_dec(put_s(dg, "DG "), d[11]) = 0; skc_set(1, cs, "", dg); }
        {   /* UR as the channel's: "YSF10" = DG-ID 10 */
            char ur[10], msg[24], *q = put_s(ur, "YSF");
            *put_dec(q, d[11]) = 0;
            q = put_s(msg, "DG-ID "); q = put_dec(q, d[11]);
            q = put_s(q, d[12] == 3 ? " (VW)" : d[12] == 1 ? " (DATA)" : " (DN)");
            *q = 0;
            ds_call(d[10] & 1, cs, "YSF ", ur, 0, msg);
        }
    }
    call_band = d[10] & 1; call_live = 1;
    call_post();
    DISP_REFRESH();
    LAMP_REQUEST(0, 0);
}

/* NXDN: src[2] dst[2] (big-endian), group, band, RAN, kind */
void ui_nxdn(const volatile uint8_t *d)
{
    uint32_t src = ((uint32_t)d[0] << 8) | d[1], dst = ((uint32_t)d[2] << 8) | d[3];
    int grp = d[4] != 0;
    call_tag = 0;
    if (lh.live && (lh.ysf != 2 || lh.src != src || lh.dst != dst)) lh_end();
    if (!lh.live) lh_start(2, d[5] & 1, src, dst, !grp, 0);
    { char id[8], ds[12]; *put_dec(id, src) = 0; *put_dec(put_s(ds, grp ? "TG " : "ID "), dst) = 0; skc_set(2, id, "", ds); }
    {
        /* UR as the channel's: "NX202", "NX202/5" (RAN, if not 1), "NXPC4128" */
        char my[8], ur[16], *q = put_s(ur, grp ? "NX" : "NXPC");
        *put_dec(my, src) = 0;
        q = put_dec(q, dst);
        if (grp && d[6] != 1 && (q - ur) + (d[6] > 9 ? 3 : 2) <= 8) { *q++ = '/'; q = put_dec(q, d[6]); }
        *q = 0;
        {
            char msg[8];
            *put_dec(put_s(msg, "RAN "), d[6]) = 0;
            ds_call(d[5] & 1, my, "NXDN", ur, 0, msg);
        }
    }
    call_band = d[5] & 1; call_live = 1;
    call_post();
    DISP_REFRESH();
    LAMP_REQUEST(0, 0);
}

/* M17 (DSP cmd 0x5F): src[6] dst[6] (base-40, big-endian), band, type hi, type lo, kind (0 LSF, 1 late entry) */
static void m17_call(const volatile uint8_t *in, char *out)    /* base-40 -> text, as libm17 (no 64-bit maths) */
{
    static const char cmap[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
    uint8_t v[6];
    int i, n = 0, all1 = 1, nz;
    for (i = 0; i < 6; i++) { v[i] = in[i]; if (v[i] != 0xFF) all1 = 0; }
    if (all1) { put_s(out, "@ALL"); return; }
    if (v[0] > 0xEE || (v[0] == 0xEE && (v[1] > 0x6B || (v[1] == 0x6B && v[2] >= 0x28)))) {
        /* >= 40^9: '#' + value - 40^9 (if below 40^9 + 40^8), else reserved */
        int br = 0;
        static const uint8_t b9[6] = { 0xEE, 0x6B, 0x28, 0, 0, 0 };
        if (v[0] > 0xF4 || (v[0] == 0xF4 && (v[1] > 0x61 || (v[1] == 0x61 && v[2] >= 0x09)))) { out[0] = 0; return; }
        for (i = 5; i >= 0; i--) { int d = v[i] - b9[i] - br; br = d < 0; v[i] = (uint8_t)(d + (br ? 256 : 0)); }
        out[n++] = '#';
    }
    for (;;) {
        unsigned r = 0;
        for (nz = 0, i = 0; i < 6; i++) if (v[i]) nz = 1;
        if (!nz || n >= 10) break;
        for (i = 0; i < 6; i++) { unsigned x = (r << 8) | v[i]; v[i] = (uint8_t)(x / 40u); r = x % 40u; }
        out[n++] = cmap[r];
    }
    out[n] = 0;
}
void ui_m17(const volatile uint8_t *d)
{
    char src[12], dst[12];
    int i, same = 1;
    m17_call(d, src); m17_call(d + 6, dst);
    call_tag = 0;
    for (i = 0; src[i] || lh.call[i]; i++) if (src[i] != lh.call[i]) { same = 0; break; }
    for (i = 0; same && (dst[i] || lh.dcall[i]); i++) if (dst[i] != lh.dcall[i]) same = 0;
    if (lh.live && (lh.ysf != 3 || !same)) lh_end();
    if (!lh.live) {
        lh_start(3, d[12] & 1, 0, 0, 0, src);
        for (i = 0; i < 10 && dst[i]; i++) lh.dcall[i] = dst[i];
        lh.dcall[i] = 0;
    }
    skc_set(3, src[0] ? src : "?", "", dst[0] && !(dst[0] == '@' && dst[1] == 'A') ? dst : "");
    {   /* UR as the channel's: "M17ALL" (broadcast), "M17ECHO", "M17672E" (reflector M17-672 E), else the callsign */
        char ur[12], *q = ur;
        const char *t = dst;
        if (!dst[0] || dst[0] == '@') t = "ALL";
        if (!dst[0] || dst[0] == '@' || (t[0] == 'E' && t[1] == 'C' && t[2] == 'H' && t[3] == 'O' && !t[4])) q = put_s(q, "M17");
        else if (t[0] == 'M' && t[1] == '1' && t[2] == '7' && t[3] == '-') { q = put_s(q, "M17"); t += 4; }
        for (; *t && q < ur + 8; t++) if (*t != ' ' && *t != '-') *q++ = *t;
        *q = 0;
        {   /* type field: CAN bits 7..10, encryption bits 3..4 */
            char msg[16];
            uint32_t ty = ((uint32_t)d[13] << 8) | d[14];
            q = put_dec(put_s(msg, "CAN "), (ty >> 7) & 15u);
            if ((ty >> 3) & 3u) q = put_s(q, " ENC");
            *q = 0;
            ds_call(d[12] & 1, src, "M17 ", ur, 0, msg);
        }
    }
    call_band = d[12] & 1; call_live = 1;
    call_post();
    DISP_REFRESH();
    LAMP_REQUEST(0, 0);
}

/* ---- POCSAG pages (DSP cmd 0x5E, 16-byte chunks; see dmr/dsp/hook.c pg_send) ---- */
void sd_page_line(const char *s, unsigned n);                           /* sdlook.c */
uint32_t pager_ric(void);                                               /* menu.c: 995 Pager RIC, 0 = not set */
#define PG_MAX 120
static char pg_text[PG_MAX + 1];
static int pg_len, pg_next = -1, pg_flags;
static uint32_t pg_ric;

/* ---- page -> stock APRS message: list entry, envelope icon, interrupt pop-up (full text), beep ----
 * research/arm_modes_ui.md Q4. The stock posting helpers (c00253f4, c002548c, c0043518) share the global
 * message-builder pointer 0xC235E1B4, so this task builds its own messages (same layout as c0030404):
 * header {u16 0x10, u16 dest, u32 event, u16 0, u16 len}, payload at +0xC. */
#define MSG_UI_ALLOC ((int (*)(uint32_t, uint32_t, void **))0xc001c649u)   /* UI pool, no wait */
#define MSG_SEND_UI  ((void (*)(uint32_t, void *))0xc001c4f3u)              /* to task 0x1a (UI) */
#define REC_TEMPLATE ((const void *)0xc007f284u)                           /* fresh 0x80-byte record */
#define REC_STAMP    ((void (*)(uint8_t *))0xc007f7f5u)                    /* timestamp -> rec + 0x13..0x17 */
#define LIST_DUP     ((int (*)(const uint8_t *))0xc007c905u)               /* 1 = already in the list */
#define LIST_ADD     ((int (*)(const uint8_t *))0xc007c869u)               /* 0 = stored */
#define UNREAD       (*(volatile uint8_t *)0xC235A811u)
#define ICON_MODE    (*(volatile uint8_t *)0xC235DE4Cu)                    /* c0039864(): 1 = icons shown */
#define RADIO_BUSY   ((int (*)(void))0xc0023415u)                          /* != 0: no message beep (TX etc.) */

static uint8_t *ui_msg(uint32_t event, uint32_t len)
{
    uint8_t *q = 0;
    MSG_UI_ALLOC(0x1a, len + 0xc, (void **)&q);
    MSG_DONE();
    if (!q || q == (uint8_t *)-1) return 0;
    *(uint16_t *)q = 0x10; *(uint16_t *)(q + 2) = (uint16_t)(event >> 20); *(uint32_t *)(q + 4) = event;
    *(uint16_t *)(q + 8) = 0; *(uint16_t *)(q + 10) = (uint16_t)len;
    return q;
}

static void page_to_aprs(void)
{
    static uint8_t rec[0x80];
    uint8_t *q;
    char from[10], *f = from;
    int i, n;
    for (i = 0; i < 0x80; i++) rec[i] = ((const uint8_t *)REC_TEMPLATE)[i];   /* (c0027b88 is ARM code) */
    rec[0] = 0x19;                                       /* received message */
    f = put_s(f, "PG"); f = put_dec(f, pg_ric);          /* sender column: PG + RIC (9 chars max) */
    for (i = 0; i < 9; i++) rec[1 + i] = (uint8_t)(i < f - from ? from[i] : ' ');
    rec[0x12] = 'M';
    REC_STAMP(rec);
    n = pg_len;
    for (i = 0; i < 0x43; i++) rec[0x21 + i] = 0;
    if (n > 0x43) {                                      /* longer than a stock record: keep the start + ">>" */
        for (i = 0; i < 0x40; i++) rec[0x21 + i] = (uint8_t)pg_text[i];
        rec[0x21 + 0x40] = ' '; rec[0x21 + 0x41] = '>'; rec[0x21 + 0x42] = '>';
    } else for (i = 0; i < n; i++) rec[0x21 + i] = (uint8_t)pg_text[i];
    if (!LIST_DUP(rec) && LIST_ADD(rec) == 0) {
        UNREAD = (uint8_t)(UNREAD + 1);
        if ((q = ui_msg(0x2102af01u, 4)) != 0) {         /* envelope icon (as c007ce08 -> c002548c(3, flag)) */
            q[0xc] = 3; q[0xd] = (uint8_t)(ICON_MODE == 1 && UNREAD != 0);
            MSG_SEND_UI(0x1a, q); MSG_DONE();
        }
    }
    if ((q = ui_msg(0x2102ae01u, 0x54)) != 0) {          /* interrupt pop-up (as c007dddc(rec, 6) -> c00253f4) */
        uint8_t *pl = q + 0xc;
        pl[0] = 0; pl[1] = 5; pl[2] = 6; pl[3] = 0;
        pl[4] = rec[0];
        for (i = 0; i < 9; i++) pl[5 + i] = rec[1 + i];
        pl[14] = rec[0x12]; pl[15] = rec[0x16]; pl[16] = rec[0x17];
        for (i = 0; i < 0x43; i++) pl[17 + i] = rec[0x21 + i];
        MSG_SEND_UI(0x1a, q); MSG_DONE();
    }
    if (!RADIO_BUSY()) {                                 /* "new message" beep 0x24 (honours APRS RX Beep) */
        uint8_t *b = 0;
        MSG_ALLOC_W(0x10, 4 + 0xc, (void **)&b);
        MSG_DONE();
        if (b && b != (uint8_t *)-1) {
            *(uint16_t *)b = 0x10; *(uint16_t *)(b + 2) = 0xd; *(uint32_t *)(b + 4) = 0xd10001u;
            *(uint16_t *)(b + 8) = 0; *(uint16_t *)(b + 10) = 4;
            b[0xc] = 0x24; b[0xd] = b[0xe] = b[0xf] = 0;
            MSG_SEND_W(0xd, b); MSG_DONE();
        }
    }
}

static void page_done(void)
{
    static char line[220];
    static const char *const rate_s[3] = { "512", "1200", "2400" };
    char *p = line, *e = line + sizeof line - 4;
    uint8_t t[6];
    int band = pg_flags & 1, rate = (pg_flags >> 1) & 3, i;
    uint32_t f = BAND_FREQ(band);
    /* screen: "PG 1234567 text..." on the call line */
    p = call_body;
    p = put_dec(p, pg_ric); *p++ = ' ';
    for (i = 0; i < pg_len && p < call_body + sizeof call_body - 1; i++) *p++ = pg_text[i];
    *p = 0;
    call_tag = "PG"; call_band = band; call_live = 0;
    {   /* the main screen's last call (skin.c): "PG1234567  PAGE  14:11" */
        char who[12], *q = put_s(who, "PG");
        put_dec(q, pg_ric);
        skc_set(5, who, call_body, "");
        TIME_GET(t, 1);
        sk_call.hh = t[3]; sk_call.mm = t[4]; sk_call.secs = 0;
    }
    call_post();
    DISP_REFRESH();
    LAMP_REQUEST(0, 0);
    {   /* pop-up / APRS list only for our own RIC (menu 995); not set: every page (testing) */
        uint32_t mine = pager_ric();
        if (pg_len && (!mine || mine == pg_ric)) page_to_aprs();
    }
    /* PAGES.CSV: time,band,freq_mhz,bit_rate,ric,function,type,errors (1 = uncorrectable codewords inside),"text" */
    p = line;
    TIME_GET(t, 1);
    *p++ = '2'; *p++ = '0'; p = put_2(p, t[0]); *p++ = '-'; p = put_2(p, t[1]); *p++ = '-'; p = put_2(p, t[2]);
    *p++ = ' '; p = put_2(p, t[3]); *p++ = ':'; p = put_2(p, t[4]); *p++ = ':'; p = put_2(p, t[5]); *p++ = ',';
    *p++ = band ? 'B' : 'A'; *p++ = ',';
    p = put_dec(p, f / 1000000u); *p++ = '.';
    { uint32_t r = f % 1000000u; int k; for (k = 100000; k; k /= 10) *p++ = (char)('0' + r / (uint32_t)k % 10); }
    *p++ = ',';
    p = put_s(p, rate_s[rate < 3 ? rate : 1]); *p++ = ',';
    p = put_dec(p, pg_ric); *p++ = ',';
    *p++ = (char)('0' + ((pg_flags >> 4) & 3)); *p++ = ',';
    p = put_s(p, (pg_flags & 8) ? "numeric," : "alpha,");
    *p++ = (pg_flags & 0x40) ? '1' : '0'; *p++ = ',';
    *p++ = '"';
    for (i = 0; i < pg_len && p < e; i++) {
        char c = pg_text[i];
        if (c == '"') { *p++ = '"'; if (p >= e) break; }
        *p++ = (c < ' ' || c > '~') ? ' ' : c;
    }
    *p++ = '"'; *p++ = '\r'; *p++ = '\n';
    sd_page_line(line, (unsigned)(p - line));
}

void ui_page(const volatile uint8_t *d)
{
    int idx = d[0] & 0x7F, last = (d[0] & 0x80) != 0, i, from, n;
    if (idx == 0) {
        pg_ric = ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 8) | d[4];
        pg_len = d[5] > PG_MAX ? PG_MAX : d[5];
        pg_flags = d[1];
        for (i = 0; i < pg_len; i++) pg_text[i] = ' ';
        for (i = 0; i < 10 && i < pg_len; i++) pg_text[i] = (char)d[6 + i];
        pg_next = 1;
    } else {
        if (idx != pg_next) { pg_next = -1; return; }   /* lost a chunk: drop the page */
        from = 10 + 14 * (idx - 1);
        n = pg_len - from;
        for (i = 0; i < 14 && i < n; i++) pg_text[from + i] = (char)d[2 + i];
        pg_next = idx + 1;
    }
    pg_text[pg_len] = 0;
    if (last && pg_next > 0) { pg_next = -1; page_done(); }
}

/* call ended: keep the line as "last heard" */
void ui_end(void)
{
    lh_end();
    ds_end();
    if (call_band < 0 || !call_live) return;
    call_live = 0;
    call_post();
    DISP_REFRESH();
}

/* inactive-kind redraw handler for dual mode (kinds 1..9): stock, then our line */
void dual_inactive(void)
{
    uint16_t bits;
    DUAL_INACTIVE();
    REDRAW_BITS(&bits);
    ur_update(bits);
    if (bits & 0x7F) call_post();     /* active-band elements were redrawn */
}

/* inactive-kind redraw handler for single-band mode (UI task) */
void single_strip(void)
{
    uint16_t bits;
    uint32_t band = INACTIVE_BAND & 1u;
    int i;
    const char *m;
    char *t = mode_txt[band];

    REDRAW_BITS(&bits);
    ur_update(bits);
    if (!(bits & 0x80)) return;
    PANE_ERASE();                       /* clears the pane area and stale dual-mode status icons */
    FREQ_POST(band);
    switch (BAND_CLASS(band)) {
    case 0:  m = "FM"; break;
    case 2:  m = "DR"; break;
    case 3:  { urmode_t u; parse_ur(band, &u); m = u.kind == 1 ? "DMR" : u.kind == 2 ? "YSF" : u.kind == 3 ? "NXD" : u.kind == 4 ? "M17" : u.kind == 5 ? "P25" : "DV"; } break;
    default: m = "";   break;
    }
    t[0] = band ? 'B' : 'A';
    t[1] = ' ';
    for (i = 0; i < 3 && m[i]; i++) t[2 + i] = m[i];
    for (; i < 3; i++) t[2 + i] = ' ';
    t[5] = 0;
    post_text(band ? 10 : 6, t);
    call_post();
}

/* Fs task: the SD database answered for talkgroup id */
void ui_tg_name(uint32_t id, const char *name)
{
    (void)name;
    if (ds.live && call_live && !dmr_pc && id == dmr_dst) {       /* the current call's talkgroup name */
        const char *c = 0, *n = 0;
        sd_dmr_lookup(dmr_src, &c, &n);
        dmr_ds(call_band, c, n);
    }
}
