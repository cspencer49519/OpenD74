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

/* settings 0x10EC: {u8 sel, u8 ~sel, s16 learned Hz (0x7FFF = none)}. sel bits 0..5: 0 = Auto, 1..41 = -1000 +
   (n-1)*50 Hz; menu 997 "Hotspot / Terminal": bits 7..6 = 00 DMR Duplex,
   10 DMR Simplex, 01 MMDVM Terminal, 11 MMDVM Hotspot (the settings page has no other free bytes) */
#define TRIM_ADDR  0x10ECu
#define TRIM_NOPT  42
#define TRIM_STEP  50
#define TRIM_NONE  0x7FFF
#define SEL_TRIM   0x3Fu
#define SEL_SIMPLEX 0x80u
#define SEL_TERM    0x40u
#define SEL_HS      0xC0u
typedef struct { uint8_t sel, nsel; int16_t learned; } trim_set_t;

static void trim_read(trim_set_t *t)
{
    SET_RD(TRIM_ADDR, 4, t);
    if ((uint8_t)~t->nsel != t->sel || (t->sel & SEL_TRIM) >= TRIM_NOPT) { t->sel = 0; t->learned = TRIM_NONE; }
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
void mmdvm_term_update(uint32_t set);           /* mmdvm.c */
uint32_t term_setting(void);
void trim_poll(void)
{
    trim_set_t t;
    int32_t hz;
    mmdvm_term_update(term_setting());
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
    if (t.sel & SEL_TRIM) return -1000 + (int32_t)((t.sel & SEL_TRIM) - 1) * TRIM_STEP;
    return t.learned == TRIM_NONE ? 0 : t.learned;
}

static int digital_keyup(void)
{
    uint32_t kind = TXCFG[1] & 0xFFu, cls = BAND_CLASS(DISP_SEL & 1u);
    return TXCFG[0] == TXCFG_MAGIC && kind >= 1 && kind <= 5 && (cls == 2 || cls == 3);
}

/* backlight during digital TX: stock lights the display on key release and turns it off 10 s later (timer 0x8f),
   so a longer key-up went dark mid-transmission. c003975c(0, 1) lights it without the auto-off timer; TX off
   (c00c5898) restarts the timer, so it stays lit for the whole TX and 10 s after, as after a key press. */
#define LAMP_REQUEST ((void (*)(uint32_t, uint32_t))0xc003975du)
#define TX_OFF       ((void (*)(void))0xc00c5899u)

extern int8_t skin_tx_band;                     /* skin.c: main screen TX state */
void skin_poke(void);
uint32_t tx_trim_used;                          /* last applied trim (debug: ZR) */
static uint8_t tx_lamp;
extern uint8_t rf_inhibit, rf_blocked;
void mmdvm_tx_off(void);                         /* mmdvm.c: hotspot TX latch */           /* mmdvm.c: terminal-mode TX with the transmitter off */
void tx_freq(uint32_t hz, uint32_t band)        /* replaces bl c00632c4 @ 0xC00C561E (TX on) */
{
    int dig;
    if (rf_inhibit) { rf_blocked++; return; }   /* interlock: no TX frequency/PLL in terminal mode */
    dig = digital_keyup();
    int32_t t = dig ? tx_trim_hz() : 0;
    tx_trim_used = (uint32_t)t;
    TX_SET((uint32_t)((int32_t)hz + t), band);
    if (dig) { LAMP_REQUEST(0, 1); tx_lamp = 1; }
    skin_tx_band = (int8_t)(band & 1u);
    skin_poke();
}
void tx_off(void)                               /* replaces bl c00c5898 @ 0xC00C582C (back to RX) */
{
    TX_OFF();
    rf_inhibit = 0;
    if (skin_tx_band >= 0) { skin_tx_band = -1; skin_poke(); }
    mmdvm_tx_off();
    if (tx_lamp) { tx_lamp = 0; LAMP_REQUEST(0, 0); }
}

/* ---- menu item 204 "Digital TX Trim": list editor 130 ---- */
uint32_t trim_get(void) { trim_set_t t; trim_read(&t); return t.sel & SEL_TRIM; }
void trim_set(uint32_t v)
{
    trim_set_t t;
    trim_read(&t);
    t.sel = (uint8_t)((t.sel & (SEL_SIMPLEX | SEL_TERM)) | (v < TRIM_NOPT ? v : 0));
    trim_write(&t);
}

/* ---- menu item 205 "Hotspot / Terminal" (997): list editor 131: DMR Duplex (walk the repeater) / DMR Simplex
   (blind wake-up) / MMDVM Terminal (mmdvm.c: D-STAR to and from an MMDVM host on USB/Bluetooth, transmitter off) /
   MMDVM Hotspot (mmdvm.c: the same host link with the transmitter on: band A is the host's D-STAR RF side) ---- */
static uint32_t hs_val(uint8_t sel)
{
    sel &= SEL_HS;
    return sel == SEL_HS ? 3u : sel == SEL_TERM ? 2u : sel == SEL_SIMPLEX ? 1u : 0u;
}
uint32_t dmr_simplex(void) { trim_set_t t; trim_read(&t); return hs_val(t.sel) == 1u; }
uint32_t term_setting(void)                     /* 0 off, 1 MMDVM Terminal, 2 MMDVM Hotspot */
{
    trim_set_t t;
    uint32_t v;
    trim_read(&t);
    v = hs_val(t.sel);
    return v >= 2u ? v - 1u : 0u;
}
uint32_t hs_get(void) { trim_set_t t; trim_read(&t); return hs_val(t.sel); }
void hs_set(uint32_t v)
{
    static const uint8_t bits[4] = { 0, SEL_SIMPLEX, SEL_TERM, SEL_HS };
    trim_set_t t;
    trim_read(&t);
    t.sel = (uint8_t)((t.sel & SEL_TRIM) | bits[v & 3u]);
    trim_write(&t);
    mmdvm_term_update(term_setting());
}
#define T1_HS 0x7100
__attribute__((aligned(4))) const int16_t hs_opts[4] = { T1_HS, T1_HS + 1, T1_HS + 2, T1_HS + 3 };

/* menu item 200 "DMR Color Code" (992): list editor 132, value in menu.c */
#define T1_CC 0x7200
__attribute__((aligned(4))) const int16_t cc_opts[16] = {
    T1_CC, T1_CC + 1, T1_CC + 2, T1_CC + 3, T1_CC + 4, T1_CC + 5, T1_CC + 6, T1_CC + 7,
    T1_CC + 8, T1_CC + 9, T1_CC + 10, T1_CC + 11, T1_CC + 12, T1_CC + 13, T1_CC + 14, T1_CC + 15 };

/* digipeater (digi.c): On/Off lists use the stock T1 texts 1 "Off" / 2 "On"; UIcheck 0..250 s; substitution */
uint32_t dgmy_get(void); void dgmy_set(uint32_t v); uint32_t dgcheck_get(void); void dgcheck_set(uint32_t v);
uint32_t dgdigi_get(void); void dgdigi_set(uint32_t v); uint32_t dgflood_get(void); void dgflood_set(uint32_t v);
uint32_t dgsubst_get(void); void dgsubst_set(uint32_t v); uint32_t dgtrace_get(void); void dgtrace_set(uint32_t v);
uint32_t agc_get(void); void agc_set(uint32_t v);
uint32_t dmrmon_get(void); void dmrmon_set(uint32_t v);
__attribute__((aligned(4))) const int16_t onoff_opts[2] = { 1, 2 };
#define T1_SUBST 0x7300
__attribute__((aligned(4))) const int16_t subst_opts[3] = { T1_SUBST, T1_SUBST + 1, T1_SUBST + 2 };
__attribute__((aligned(4))) const int16_t agc_opts[4] = { 1, T1_SUBST + 3, T1_SUBST + 4, T1_SUBST + 5 };
__attribute__((aligned(4))) const int16_t dmrmon_opts[4] = { T1_SUBST + 6, T1_SUBST + 8, T1_SUBST + 9, T1_SUBST + 7 };
#define T1_CHECK 0x7400
#define CHECK_MAX 250
#define C10(n) T1_CHECK + (n), T1_CHECK + (n) + 1, T1_CHECK + (n) + 2, T1_CHECK + (n) + 3, T1_CHECK + (n) + 4, \
                T1_CHECK + (n) + 5, T1_CHECK + (n) + 6, T1_CHECK + (n) + 7, T1_CHECK + (n) + 8, T1_CHECK + (n) + 9
#define C50(n) C10(n), C10((n) + 10), C10((n) + 20), C10((n) + 30), C10((n) + 40)
__attribute__((aligned(4))) const int16_t check_opts[CHECK_MAX + 1] = { C50(0), C50(50), C50(100), C50(150), C50(200),
                                                                        T1_CHECK + 250 };

/* main screen (skin.c, Digital > 65x OpenD74): 650 Clock Format, 651 Main Screen */
uint32_t ui_clock_get(void); void ui_clock_set(uint32_t v); uint32_t ui_screen_get(void); void ui_screen_set(uint32_t v);
#define T1_UI 0x7500
__attribute__((aligned(4))) const int16_t clock_opts[2] = { T1_UI, T1_UI + 1 };
__attribute__((aligned(4))) const int16_t screen_opts[2] = { T1_UI + 2, T1_UI + 3 };

#define T1_OURS 0x7000
__attribute__((aligned(4))) const int16_t trim_opts[TRIM_NOPT] = {
#define O8(n) T1_OURS + (n), T1_OURS + (n) + 1, T1_OURS + (n) + 2, T1_OURS + (n) + 3, \
              T1_OURS + (n) + 4, T1_OURS + (n) + 5, T1_OURS + (n) + 6, T1_OURS + (n) + 7
    O8(0), O8(8), O8(16), O8(24), O8(32), T1_OURS + 40, T1_OURS + 41
};

/* list-editor descriptors: copy of the 130 stock ones (20 B each) + ours, 130 (trim), 131 (hotspot), 132 (colour code):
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
    "    .byte 0, 3, 0, 0x5f\n"
    "    .word hs_get, hs_set, 0, hs_opts\n"
    "    .byte 0, 15, 1, 0x5f\n"
    "    .word cc_get, cc_set, 0, cc_opts\n"
    "    .byte 0, 1, 0, 0x5f\n"
    "    .word dgmy_get, dgmy_set, 0, onoff_opts\n"          /* 133 Digipeat(MyCall) */
    "    .byte 0, 250, 28, 0x5f\n"
    "    .word dgcheck_get, dgcheck_set, 0, check_opts\n"    /* 134 UIcheck */
    "    .byte 0, 1, 0, 0x5f\n"
    "    .word dgdigi_get, dgdigi_set, 0, onoff_opts\n"      /* 135 UIdigipeat */
    "    .byte 0, 1, 0, 0x5f\n"
    "    .word dgflood_get, dgflood_set, 0, onoff_opts\n"    /* 136 UIflood */
    "    .byte 0, 2, 0, 0x5f\n"
    "    .word dgsubst_get, dgsubst_set, 0, subst_opts\n"    /* 137 UIfloodSubstitution */
    "    .byte 0, 1, 0, 0x5f\n"
    "    .word dgtrace_get, dgtrace_set, 0, onoff_opts\n"    /* 138 UItrace */
    "    .byte 0, 1, 0, 0x5f\n"
    "    .word ui_clock_get, ui_clock_set, 0, clock_opts\n"  /* 139 Clock Format */
    "    .byte 0, 1, 0, 0x5f\n"
    "    .word ui_screen_get, ui_screen_set, 0, screen_opts\n"   /* 140 Main Screen */
    "    .byte 0, 3, 2, 0x5f\n"
    "    .word agc_get, agc_set, 0, agc_opts\n"              /* 141 Voice AGC (menu.c): Off, Low, Normal, High */
    "    .byte 0, 3, 0, 0x5f\n"
    "    .word dmrmon_get, dmrmon_set, 0, dmrmon_opts\n"    /* 142 DMR RX (menu.c): TG, TS, TG+TS Filter, Monitor */
    "    .text\n");

/* item -> list editor (replaces c003dea0): stock {u16 item, u16 editor} pairs at 0xC003DECC, 0xFFFF end, else 0 */
uint32_t le_lookup(uint32_t item)
{
    const volatile uint16_t *p = (const volatile uint16_t *)0xc003deccu;
    if (item == 204) return 130;
    if (item == 205) return 131;
    if (item == 200) return 132;                 /* DMR Color Code (992), in stock Reset's item slot */
    if (item == 207) item = 200;                 /* Reset (999): stock's editor */
    if (item == 219) return 141;                 /* 652 Voice AGC */
    if (item == 220) return 142;                 /* 653 DMR RX */
    if (item >= 208 && item <= 216) {
        static const uint8_t dg_ed[9] = { 133, 134, 135, 0, 136, 0, 137, 138, 0 };
        return dg_ed[item - 208];
    }
    if (item == 217) return 139;
    if (item == 218) return 140;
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
    if (idx >= T1_HS && idx <= T1_HS + 3) {
        static const char *const hs_txt[4] = { "DMR Duplex", "DMR Simplex", "MMDVM Terminal", "MMDVM Hotspot" };
        const char *s = hs_txt[idx - T1_HS];
        for (i = 0; i < 20; i++) { dst[i] = *s; if (*s) s++; }
        return;
    }
    if (idx >= T1_UI && idx <= T1_UI + 3) {
        static const char ui_txt[4][20] = { "24 Hour", "12 Hour", "OpenD74", "Stock" };
        MEMCPY(dst, ui_txt[idx - T1_UI], 20);
        return;
    }
    if (idx >= T1_SUBST && idx <= T1_SUBST + 9) {   /* UIfloodSubstitution; Voice AGC Low / Normal / High; DMR RX */
        static const char sub_txt[10][20] = { "First", "ID", "NOID", "Low", "Normal", "High", "TG Filter", "Monitor",
                                              "TS Filter", "TG+TS Filter" };
        MEMCPY(dst, sub_txt[idx - T1_SUBST], 20);
        return;
    }
    if (idx >= T1_CHECK && idx <= T1_CHECK + CHECK_MAX) {
        int v = idx - T1_CHECK, n = 0;
        char d[3];
        do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (n) *p++ = d[--n];
        *p++ = ' '; *p++ = 's'; *p++ = 'e'; *p++ = 'c';
        while (p < t + 20) *p++ = 0;
        for (i = 0; i < 20; i++) dst[i] = t[i];
        return;
    }
    if (idx >= T1_CC && idx <= T1_CC + 15) {
        int v = idx - T1_CC;
        for (i = 0; i < 20; i++) dst[i] = 0;
        if (v > 9) { *dst++ = '1'; v -= 10; }
        *dst = (char)('0' + v);
        return;
    }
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
