/*
 * Digital TX frequency trim (TH-D74 V1.11).
 *
 * The test radio's reference oscillator is ~470 Hz low at 433 MHz (~-1.1 ppm, within spec). FM and D-STAR don't
 * mind, but MMDVM hotspots decode DMR/YSF/NXDN/M17 4FSK badly that far off (15% BER instead of <1%). The trim
 * moves the TX frequency of digital key-ups only, on every channel (VFO, memory, simplex):
 *
 *  - TX on (c00c5610) sends the TX frequency to the RF sub-MPU through c00632c4(hz, band) -> c00ac994 ('N' PLL
 *    word, 'E' + 10-digit Hz). The BL at 0xC00C561E comes to tx_freq(), which adds the trim when the key-up is
 *    digital: the PTT band is DV/DR and its UR call is a DMR/YSF/NXDN/M17 target (TXCFG, the same block the
 *    DSP uses to decide what to transmit).
 *  - Auto: the DSP measures how far above us a received DMR downlink (hotspot / repeater) sounds, from the offset
 *    of its sync fits less the discriminator's own DC measured on idle noise (FOFS block, dmr/dsp/hook.c
 *    fofs_publish). Our reference is low by the same amount, so the
 *    TX is moved up by it. The value is kept in settings, so it survives power-off and is used until the radio
 *    hears a downlink again.
 *  - Manual: menu Configuration > System > 996 "Digital TX Trim": Auto, or -1000 .. +1000 Hz in 50 Hz steps
 *    (42 options: the stock list widget holds at most ~51; 82 options crashed the radio).
 *
 * Menu plumbing (see re/menu_notes.md, research/arm_modes_ui.md 5.2): item 204 is a kind-0 list item. Its editor is
 * the new list-editor descriptor 130, appended to a copy of the 130 stock descriptors (0xC003ED5C; 5 literal
 * references repointed). The item -> editor lookup c003dea0 and the option-text getter c0003d54 (T1 strings) are
 * replaced through their first 8 bytes (ldr r3,[pc,#0]; bx r3; .word fn|1); ours fall back to the stock tables.
 */
#include <stdint.h>

#define SET_RD   ((int (*)(uint32_t, uint32_t, void *))0xc0010825u)
#define SET_WR   ((int (*)(uint32_t, uint32_t, const void *))0xc00108dbu)
#define MEMCPY   ((void (*)(void *, const void *, uint32_t))0xc00105dfu)
#define LANG     ((int (*)(void))0xc000fd59u)                              /* 1 = Japanese */
#define TX_SET   ((void (*)(uint32_t, uint32_t))0xc00632c5u)               /* stock: TX frequency to the sub-MPU */

#define TXCFG         ((volatile uint32_t *)0x80001F80u)                    /* ui.c publish_txcfg */
#define TXCFG_MAGIC   0x54524D44u
#define FOFS          ((volatile uint32_t *)0x80001FD0u)                    /* DSP: received downlink offset */
#define FOFS_MAGIC    0x53464F46u
#define DISP_SEL      (*(volatile uint8_t *)0xC235E2F8u)                    /* active (PTT) band */
#define BAND_CLASS(b) (*(volatile uint8_t *)(0xC235D3C8u + (b) * 0x14u + 2u))   /* 0 FM, 3 DV, 2 DR */

/* settings 0x10EC: {u8 sel, u8 ~sel, s16 learned Hz (0x7FFF = none)}; sel 0 = Auto, 1..41 = -1000 + (sel-1)*50 */
#define TRIM_ADDR  0x10ECu
#define TRIM_NOPT  42
#define TRIM_STEP  50
#define TRIM_NONE  0x7FFF
typedef struct { uint8_t sel, nsel; int16_t learned; } trim_set_t;

static void trim_read(trim_set_t *t)
{
    SET_RD(TRIM_ADDR, 4, t);
    if ((uint8_t)~t->nsel != t->sel || t->sel >= TRIM_NOPT) { t->sel = 0; t->learned = TRIM_NONE; }
    if (t->learned != TRIM_NONE && (t->learned < -2000 || t->learned > 2000)) t->learned = TRIM_NONE;
}
static void trim_write(trim_set_t *t)
{
    t->nsel = (uint8_t)~t->sel;
    SET_WR(TRIM_ADDR, 4, t);
}

static uint32_t fofs_seen;
/* UI task (ui.c ur_update): take a new downlink measurement; store it when it moved by >= 50 Hz (flash wear;
   the measurement wanders by +-30 Hz) */
void trim_poll(void)
{
    trim_set_t t;
    int32_t hz;
    if (FOFS[0] != FOFS_MAGIC || FOFS[3] == fofs_seen) return;
    fofs_seen = FOFS[3];
    hz = (int32_t)FOFS[1];
    if (hz < -2000 || hz > 2000) return;
    trim_read(&t);
    if (t.learned == TRIM_NONE || hz - t.learned >= 50 || t.learned - hz >= 50) {
        t.learned = (int16_t)hz;
        trim_write(&t);
    }
}

int32_t tx_trim_hz(void)
{
    trim_set_t t;
    trim_read(&t);
    if (t.sel) return -1000 + (int32_t)(t.sel - 1) * TRIM_STEP;
    return t.learned == TRIM_NONE ? 0 : t.learned;
}

static int digital_keyup(void)
{
    uint32_t kind = TXCFG[1] & 0xFFu, cls = BAND_CLASS(DISP_SEL & 1u);
    return TXCFG[0] == TXCFG_MAGIC && kind >= 1 && kind <= 4 && (cls == 2 || cls == 3);
}

uint32_t tx_trim_used;                          /* last applied trim (debug: ZR) */
void tx_freq(uint32_t hz, uint32_t band)        /* replaces bl c00632c4 @ 0xC00C561E */
{
    int32_t t = digital_keyup() ? tx_trim_hz() : 0;
    tx_trim_used = (uint32_t)t;
    TX_SET((uint32_t)((int32_t)hz + t), band);
}

/* ---- menu item 204 "Digital TX Trim": list editor 130 ---- */
uint32_t trim_get(void) { trim_set_t t; trim_read(&t); return t.sel; }
void trim_set(uint32_t v)
{
    trim_set_t t;
    trim_read(&t);
    t.sel = (uint8_t)(v < TRIM_NOPT ? v : 0);
    trim_write(&t);
}

#define T1_OURS 0x7000
__attribute__((aligned(4))) const int16_t trim_opts[TRIM_NOPT] = {
#define O8(n) T1_OURS + (n), T1_OURS + (n) + 1, T1_OURS + (n) + 2, T1_OURS + (n) + 3, \
              T1_OURS + (n) + 4, T1_OURS + (n) + 5, T1_OURS + (n) + 6, T1_OURS + (n) + 7
    O8(0), O8(8), O8(16), O8(24), O8(32), T1_OURS + 40, T1_OURS + 41
};

/* list-editor descriptors: copy of the 130 stock ones (20 B each) + ours, 130:
   {u8 min, u8 max, u8 default, u8 0x5f, get(), set(v), extra, s16 *options} */
#ifndef MENU_SRC
#error "MENU_SRC: firmware image to copy the stock descriptors from"
#endif
__asm__(
    "    .section .rodata.le_desc, \"a\"\n"
    "    .balign 4\n"
    "    .global le_desc\n"
    "le_desc:\n"
    "    .incbin \"" MENU_SRC "\", 0x3ed5c, 2600\n"
    "    .byte 0, 41, 0, 0x5f\n"
    "    .word trim_get, trim_set, 0, trim_opts\n"
    "    .text\n");

/* item -> list editor (replaces c003dea0): stock {u16 item, u16 editor} pairs at 0xC003DECC, 0xFFFF end, else 0 */
uint32_t le_lookup(uint32_t item)
{
    const volatile uint16_t *p = (const volatile uint16_t *)0xc003deccu;
    if (item == 204) return 130;
    for (; p[0] != 0xFFFFu; p += 2)
        if (p[0] == item) return p[1] & 0xFFu;
    return 0;
}

/* option text (replaces c0003d54): ours for T1_OURS..+81, else the stock T1 table (40 B: EN 20, JP 20) */
static char *put_hz(char *p, int32_t hz)
{
    char d[6];
    int n = 0;
    uint32_t v;
    *p++ = hz < 0 ? '-' : '+';
    v = (uint32_t)(hz < 0 ? -hz : hz);
    do { d[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 6);
    while (n) *p++ = d[--n];
    *p++ = ' '; *p++ = 'H'; *p++ = 'z';
    return p;
}
void t1_text(char *dst, int idx)
{
    char t[20], *p = t;
    int i;
    if (idx < T1_OURS || idx >= T1_OURS + TRIM_NOPT) {
        MEMCPY(dst, (const char *)0xc0003d88u + idx * 40 + (LANG() == 1 ? 20 : 0), 20);
        return;
    }
    if (idx == T1_OURS) {
        trim_set_t s;
        trim_read(&s);
        *p++ = 'A'; *p++ = 'u'; *p++ = 't'; *p++ = 'o'; *p++ = ' ';
        if (s.learned == TRIM_NONE) { *p++ = '('; *p++ = 'n'; *p++ = 'o'; *p++ = 'n'; *p++ = 'e'; *p++ = ')'; }
        else p = put_hz(p, s.learned);
    } else if (idx == T1_OURS + 21) {
        *p++ = '0'; *p++ = ' '; *p++ = 'H'; *p++ = 'z';
    } else p = put_hz(p, -1000 + (idx - T1_OURS - 1) * TRIM_STEP);
    while (p < t + 20) *p++ = 0;
    for (i = 0; i < 20; i++) dst[i] = t[i];
}
