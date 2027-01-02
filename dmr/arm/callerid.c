/*
 * TH-D74 ARM-side DMR caller-ID display (Thumb, ARM926EJ-S), placed in the
 * unused 0xFF padding of the FIRMWARE image (copied to RAM at boot).
 *
 * Installed by replacing state-machine handler-table entry 92 (0xc011a058),
 * the DSP-message handler 0xc00c2cc9, with dmr_dsp_handler(). Stock code only
 * acts on DSP message commands >= 0x80; the DSP patch sends class 0 / cmd 0x5A
 * carrying the decoded DMR Link Control, which we turn into a pop-up using the
 * firmware's own widget API (as used for "<< Tuned >>"). Every call then
 * continues into the original handler, so stock behaviour is unchanged.
 *
 * cmd 0x5A (DMR) payload: src[3] dst[3] (big-endian), flco, band, fid, dt, phase, timeslot (1/2, 0 unknown)
 * cmd 0x5B (YSF) payload: source callsign[10] (space padded), band, DG-ID, FICH DT
 * cmd 0x5D (NXDN) payload: src[2] dst[2] (big-endian), group, band, RAN, kind
 * cmd 0x59 (P25) payload: src[3] dst[3] (big-endian), LCF, band, NAC[2]
 * cmd 0x5F (M17) payload: src[6] dst[6] (base-40 callsigns, big-endian), band, type[2], kind
 * cmd 0x5E (POCSAG page chunk, 16 B) see dmr/dsp/hook.c pg_send
 * cmd 0x5C (call ended) payload: band; erases our pop-up the way stock erases
 *   "<< Tuned >>" (0xc0034678: post type 1 with spaces, clear the pop-up flag)
 */
#include <stdint.h>

#define DSP_MSG_HDR   (*(volatile uint32_t *)0xC235CB34u)   /* 0xc235cb10 + 0x24 */
#define DSP_MSG_DATA  ((volatile uint8_t *)0xC235CB38u)

typedef uint64_t (*handler_t)(uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*widget_init_t)(uint8_t *w, int type, const char *text);
typedef int  (*widget_post_t)(uint8_t *w);

typedef uint32_t (*getter_t)(void);
typedef void (*setter_t)(uint32_t);
#define ORIG_HANDLER ((handler_t)0xc00c2cc9u)
#define POPUP_FLAG_SET ((setter_t)0xc0033cefu)    /* stock: set after posting "<< Tuned >>" */
#define POPUP_FLAG_GET ((getter_t)0xc0033ce9u)
/* stock backlight request (as used by key handlers): (0, 0) = light up per the
 * Backlight Control setting and (re)start the auto-off timer (timer 0x8f, owned
 * by the UI task). Low level: 0xc003975c -> ... -> 0xc00a8790 -> GPIO logical
 * pin 44 = GP7[6] (found by GPIO snapshot while pressing a key). */
typedef void (*lamp_t)(uint32_t, uint32_t);
#define LAMP_REQUEST  ((lamp_t)0xc003975du)
#define SCREEN_A      ((getter_t)0xc002fdcfu)     /* stock screen-id getters (0x5f compared) */
#define SCREEN_B      ((getter_t)0xc002fde7u)
#define SCREEN_C      ((getter_t)0xc002fa29u)
#define SCREEN_D      ((getter_t)0xc002fa35u)
#define DISP_GATE     (*(volatile uint8_t *)0xC235E2FAu)  /* display msg dropped when == 2 */
#define TASK_STATE    (*(volatile uint8_t *)0xC235CB25u)  /* DSP-msg task state */

/* debug record in free shared RAM (uncached on ARM), reported by the DSP over USB
 * (DSP debug build, status type 0). Build with CALLERID_DEBUG=1 to enable. */
#ifndef CALLERID_DEBUG
#define CALLERID_DEBUG 0
#endif
#define DBG ((volatile uint32_t *)0x80001F00u)
#define DBG_MAGIC 0xC1D0DB60u
/* stock "refresh display" request (0xc0037d4c): sends display-task event 0x600021, which
 * copies regions drawn by widget events (0x6000f1) to the LCD; stock calls it after drawing */
#define DISP_REFRESH ((void (*)(void))0xc0037d4du)
#define WIDGET_INIT  ((widget_init_t)0xc00304edu)
#define WIDGET_POST  ((widget_post_t)0xc0038265u)

/* text must stay valid after posting (the widget message carries the pointer) */
static char text[2][24];
static int which;

/* display region lookup (display task's FUN_c00789c8): returns descriptor
 * {x16, y16, rows, cols, ...} for a widget type in the current layout, or 0.
 * Types 0-2 = side A (band A), 3-5 = side B; the posted widget is silently
 * dropped by the display task unless the region exists and the text fits. */
typedef const uint8_t *(*region_t)(uint32_t);
#define REGION        ((region_t)0xc00789c9u)
#define LAYOUT_A      (*(volatile uint8_t *)0xC235E1C0u)
#define LAYOUT_B      (*(volatile uint8_t *)0xC235E1C1u)
#define DISP_MODE     (*(volatile uint8_t *)0xC235E2FCu)
#define DISP_SEL      (*(volatile uint8_t *)0xC235E2F8u)

static char *put_dec(char *p, uint32_t v)
{
    char t[10];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 10);
    while (n) *p++ = t[--n];
    return p;
}


/* ---- glyph availability, mirroring the display task's renderer ----
 * FUN_c0077924(mode, type): widgets of type 0/2/3/5 in display modes 0/6 (and
 * type 5 in mode 4) are drawn with the "frequency" glyph set, table 0xc012dcfc
 * (per char 0x1f..0x7f: 12x24, 16x32, 24x48 bitmap pointers; NULL = no glyph;
 * 16x32 has only " #*-.0-9:ABCDEFHLMPRTUirz"). Other widgets use table
 * 0xc0128e1c (per char 0x20..0xdf: 8x16, 12x24; full ASCII); 16x32/24x48 are
 * blank there. Region byte 11 = font: 0 8x16, 1 12x24, 2 16x32, 3 24x48, 4 6x12. */
#define FREQ_GLYPHS   ((const uint32_t *)0xc012dcfcu)
#define NORM_GLYPHS   ((const uint32_t *)0xc0128e1cu)
#define SMALL_GLYPHS  ((const uint32_t *)0xc012e1d8u)

static int freq_set(int type)
{
    int m = DISP_MODE;
    if ((m == 0 || m == 6) && (type == 0 || type == 2 || type == 3 || type == 5)) return 1;
    return m == 4 && type == 5;
}

static int glyph_ok(int type, int font, char ch)
{
    unsigned u = (unsigned char)ch;
    if (u < 0x20 || u > 0x7e) return 0;
    if (freq_set(type))
        return font >= 1 && font <= 3 && FREQ_GLYPHS[(u - 0x1f) * 3 + (unsigned)(font - 1)] != 0;
    if (font == 0 || font == 1) return NORM_GLYPHS[(u - 0x20) * 2 + (unsigned)font] != 0;
    if (font == 4) return u - 0x20 < 0x3b && SMALL_GLYPHS[u - 0x20] != 0;
    return 0;
}

static int usable_cols(const uint8_t *r)
{
    int c = r[5];
    return c > 1 ? c - 1 : c;                     /* last column is not rendered (seen on HW) */
}

/* widest region among the side's widget types that can draw all of s; -1 if none */
static const uint8_t side_types[2][3] = { { 1, 0, 2 }, { 4, 3, 5 } };
static int pick(int side, const char *s, int need_glyphs)
{
    int i, best = -1, bc = 0;
    for (i = 0; i < 3; i++) {
        int t = side_types[side][i], n, ok = 1;
        const uint8_t *r = REGION((uint32_t)t);
        if (!r || !r[4]) continue;
        for (n = 0; s[n]; n++) if (need_glyphs && !glyph_ok(t, r[11], s[n])) { ok = 0; break; }
        if (ok && n <= usable_cols(r) && r[5] > bc) { bc = r[5]; best = t; }
    }
    return best;
}

static char *put_str(char *p, const char *q) { while (*q) *p++ = *q++; return p; }

static int last_type = -1;
static int popup_len;                             /* chars of our pop-up on screen (type 1), 0 = none */
static void post(int type, char *s)
{
    uint8_t w[24];
    int i, ret, n;
    for (n = 0; s[n]; n++) ;
    if (type == 1) {                              /* cover a longer previous pop-up */
        if (POPUP_FLAG_GET() != 1) popup_len = 0;     /* stock replaced or erased it */
        while (n < popup_len && n < 23) s[n++] = ' ';
        s[n] = 0;
        popup_len = n;
    }
    for (i = 0; i < 24; i++) w[i] = 0;
    WIDGET_INIT(w, type, s);
    w[3] = (uint8_t)((w[3] & 0xF8) | 2);
    ret = WIDGET_POST(w);
    if (type == 1) POPUP_FLAG_SET(1);             /* as stock: keeps redraws from blanking it */
    DISP_REFRESH();                               /* push the drawn region to the LCD now */
    LAMP_REQUEST(0, 0);                           /* wake the display like a key press */
    last_type = type;
#if CALLERID_DEBUG
    DBG[2]++;
    DBG[3] = (uint32_t)(ret & 0xFF) | ((uint32_t)DISP_GATE << 8) | ((POPUP_FLAG_GET() & 0xFF) << 16) | ((uint32_t)TASK_STATE << 24);
    DBG[4] = (uint32_t)(type & 0xFF) | ((uint32_t)REGION((uint32_t)type)[5] << 8) | ((uint32_t)LAYOUT_A << 16) | ((uint32_t)LAYOUT_B << 24);
    DBG[1] = (DBG[1] & 0xFFFFu) | ((uint32_t)DISP_MODE << 16) | ((uint32_t)DISP_SEL << 24);
#else
    (void)ret;
#endif
}

/* DMR: "TG91 3211712" (or "#91 ..." where the font has no 'G'), shortened to fit;
 * if nothing fits, alternate "TG91" / "3211712" (the DSP repeats every 1.5 s) */
static void show_dmr(const volatile uint8_t *d)
{
    uint32_t src = ((uint32_t)d[0] << 16) | ((uint32_t)d[1] << 8) | d[2];
    uint32_t dst = ((uint32_t)d[3] << 16) | ((uint32_t)d[4] << 8) | d[5];
    int flco = d[6] & 0x3F, band = d[7] & 1, k, type = -1;
    static const char *const labels[2][3] = { { "TG", "#", "" }, { "PC", "P", "" } };
    char *s;
    which ^= 1;
    s = text[which];
    for (k = 0; k < 3 && type < 0; k++) {          /* label + dst + src */
        char *p = put_str(s, labels[flco == 3][k]);
        p = put_dec(p, dst); *p++ = ' ';
        p = put_dec(p, src); *p = 0;
        type = pick(band, s, 1);
    }
    for (k = 0; k < 3 && type < 0; k++) {          /* one at a time */
        char *p = s;
        if (d[10] & 1) { p = put_str(p, labels[flco == 3][k]); p = put_dec(p, dst); }
        else p = put_dec(p, src);
        *p = 0;
        type = pick(band, s, 1);
    }
    if (type >= 0) post(type, s);
}

/* YSF: payload = source callsign (10 chars, space padded), band, DG-ID.
 * Shown on the call's side if a line there can draw it, else on the other
 * side's lines as "B:CALLSIGN" (the large frequency font has no K, G, O, ...). */
static void show_ysf(const volatile uint8_t *d)
{
    int band = d[10] & 1, n = 10, i, type;
    char *s, *p;
    which ^= 1;
    s = text[which];
    while (n > 0 && (d[n - 1] == ' ' || d[n - 1] == 0)) n--;
    for (i = 0; i < n; i++) s[i] = (char)d[i];
    s[n] = 0;
    type = pick(band, s, 1);
    if (type < 0) {
        p = s; *p++ = band ? 'B' : 'A'; *p++ = ':';
        for (i = 0; i < n; i++) *p++ = (char)d[i];
        *p = 0;
        type = pick(band ^ 1, s, 1);
        if (type < 0) {                           /* best effort: own side, as many as fit */
            for (i = 0; i < n; i++) s[i] = (char)d[i];
            s[n] = 0;
            type = pick(band, s, 0);
        }
    }
    if (type >= 0) post(type, s);
}

/* call ended: erase our pop-up as stock erases "<< Tuned >>" (only while it is
 * still ours, i.e. the pop-up flag is set, and the main screen is showing) */
static char blank[24];                           /* blank[23] stays 0: empty string */
static void clear_call(void)
{
    uint8_t w[24];
    int i;
#if CALLERID_DEBUG
    /* DBG[12]: end messages received | pop-up flag << 8 | screen A << 16 | popup_len << 24 */
    DBG[12] = ((DBG[12] + 1u) & 0xFFu) | ((POPUP_FLAG_GET() & 0xFFu) << 8) | ((SCREEN_A() & 0xFFu) << 16)
              | ((uint32_t)popup_len << 24);
#endif
    if (popup_len && POPUP_FLAG_GET() == 1 && SCREEN_A() == 0x5f) {
        int r1, r2;
        for (i = 0; i < popup_len && i < 23; i++) blank[i] = ' ';
        blank[i] = 0;
        /* 1: spaces with the same alignment flags as the pop-up itself */
        for (i = 0; i < 24; i++) w[i] = 0;
        WIDGET_INIT(w, 1, blank);
        w[3] = (uint8_t)((w[3] & 0xF8) | 2);
        r1 = WIDGET_POST(w);
        /* 2: as stock 0xc0055bec (line blanked when no pop-up): empty text, default flags */
        for (i = 0; i < 24; i++) w[i] = 0;
        WIDGET_INIT(w, 1, blank + 23);
        r2 = WIDGET_POST(w);
        POPUP_FLAG_SET(0);
        DISP_REFRESH();                           /* without it the LCD keeps the old text until
                                                     some unrelated refresh (often 30 s+) */
#if CALLERID_DEBUG
        DBG[11] = 0xE5000000u | ((uint32_t)(r1 & 0xFF) << 8) | (uint32_t)(r2 & 0xFF);
#else
        (void)r1; (void)r2;
#endif
    }
    popup_len = 0;
}

/* r0-r3 are passed through untouched and the 64-bit result (r0:r1) returned,
 * since the stock handler consumes an incoming r3 and returns r0:r1. */
#ifdef UI_LINES
void ui_dmr(const volatile uint8_t *d);
void ui_ysf(const volatile uint8_t *d);
void ui_end(void);
void ui_nxdn(const volatile uint8_t *d);
void ui_page(const volatile uint8_t *d);
void ui_m17(const volatile uint8_t *d);
void ui_p25(const volatile uint8_t *d);
#endif

void walk_msg(const volatile uint8_t *d);       /* walk.c */
void walk_publish(void);

void mmdvm_dsp_req(const volatile uint8_t *d);
void mmdvm_tx_frame(const volatile uint8_t *d);
void mmdvm_rx_frame(const volatile uint8_t *d);
void mmdvm_rx_hdr(const volatile uint8_t *d);
void mmdvm_rx_event(uint32_t h, const volatile uint8_t *d);
void mmdvm_frame_start(const volatile uint8_t *d);
void mmdvm_frame_more(const volatile uint8_t *d);
void mmdvm_tq_req(const volatile uint8_t *d);
void t3_msg(const volatile uint8_t *d);       /* ui.c */

uint64_t dmr_dsp_handler(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    uint32_t h = DSP_MSG_HDR;
    if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x61u) mmdvm_dsp_req(DSP_MSG_DATA);   /* MMDVM terminal: refill */
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x62u) mmdvm_tx_frame(DSP_MSG_DATA);   /* MMDVM terminal: mic */
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x60u) walk_msg(DSP_MSG_DATA);   /* walk the repeater */
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x63u) mmdvm_rx_frame(DSP_MSG_DATA);   /* MMDVM hotspot: RF */
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x64u) mmdvm_rx_hdr(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x65u) mmdvm_frame_start(DSP_MSG_DATA);   /* terminal: our modes */
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x66u) mmdvm_frame_more(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x67u) mmdvm_tq_req(DSP_MSG_DATA);   /* terminal: host frames */
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x68u) t3_msg(DSP_MSG_DATA);   /* Tier III status (ui.c) */
    else {
        if ((h & 0xFu) == 4u) mmdvm_rx_event(h, DSP_MSG_DATA);   /* MMDVM hotspot: band A stock RX events */
        walk_publish();
    }
#if CALLERID_DEBUG
    if (DBG[0] != DBG_MAGIC) { DBG[0] = DBG_MAGIC; DBG[1] = 0; DBG[2] = 0; DBG[3] = 0; DBG[4] = 0; DBG[12] = 0; }
    DBG[1] = (DBG[1] & 0xFFFF0000u) | ((DBG[1] + 1u) & 0xFFFFu);
    {   /* hardware snapshot for locating the backlight control (GPIO OUT_DATA, Timer2/3) */
        int k;
        for (k = 0; k < 5; k++) DBG[5 + k] = *(volatile uint32_t *)(0x01E26014u + 0x28u * (uint32_t)k);
        DBG[10] = *(volatile uint32_t *)0x01F0C020u;   /* Timer2 TCR */
    }
#ifdef AF_DEBUG
    {   /* speaker-path changes between status reads (rattle hunt): GPIO OUT_DATA bit flips, audio-source mask changes,
           our AF open / close messages (ui.c). DBG[13] GPIO change events | mask changes << 16, DBG[14] OR of the
           flipped bits of bank 0-1, DBG[15] current mask | our AF messages << 16 | OR of flipped bank 2-4 bits != 0 << 31 */
        extern uint32_t af_msgs;
        static uint32_t last[5], lmask, init;
        uint32_t m = *(volatile const uint32_t *)0xC235DE7Cu, v;
        int k, ch = 0;
        if (!init) { DBG[13] = 0; DBG[14] = 0; DBG[15] = 0; }
        for (k = 0; k < 5; k++) {
            v = *(volatile uint32_t *)(0x01E26014u + 0x28u * (uint32_t)k);
            if (init && v != last[k]) { ch = 1; if (k == 0) DBG[14] |= v ^ last[k]; else DBG[15] |= 1u << 31; }
            last[k] = v;
        }
        if (ch) DBG[13] = (DBG[13] & 0xFFFF0000u) | ((DBG[13] + 1u) & 0xFFFFu);
        if (init && m != lmask) DBG[13] += 0x10000u;
        lmask = m; init = 1;
        DBG[15] = (DBG[15] & 0x80000000u) | (m & 0xFFFFu) | (af_msgs & 0x7FFFu) << 16;
    }
#endif
#endif
#ifdef UI_LINES
    /* ui.c: call line on the main screen instead of the pop-up */
    if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Au)
        ui_dmr(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Bu)
        ui_ysf(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Cu)
        ui_end();
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Du)
        ui_nxdn(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Eu)
        ui_page(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Fu)
        ui_m17(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x59u)
        ui_p25(DSP_MSG_DATA);
#else
    if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Au)
        show_dmr(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Bu)
        show_ysf(DSP_MSG_DATA);
    else if ((h & 0xFu) == 0 && ((h >> 8) & 0xFFu) == 0x5Cu)
        clear_call();
#endif
    return ORIG_HANDLER(a0, a1, a2, a3);
}
