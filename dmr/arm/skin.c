/* OpenD74 main screen (see research/skin.md).
 *
 * The stock display task (task 6) keeps drawing its own main screen into the framebuffer and sends changed
 * rectangles to the LCD through c007907e -> c007833e (msg 0x306001A1, rect blit). While our screen is on and the
 * main VFO/MR screen is showing (DISP_MODE 0), those blits are swallowed: we render the whole screen from the
 * radio's state into a back buffer (skin_draw.c), copy it into the framebuffer and send only the rows that changed
 * since our last frame. Menus, lists and other screens stay stock (their blits pass through untouched).
 *
 * Hooks (Makefile SKIN_PATCHES):
 *   bl  @ 0xC00790C6 (c007907e: post the rect blit)       -> skin_post
 *   ptr   0xC014FE88 (display msg 0x600021 refresh)        -> skin_refresh: stock refresh, then our frame
 *   bl  @ 0xC00733D0 (msg 0x6000f1 text widget draw)      -> skin_widget: stock draw, plus a copy of the text
 *   bl  @ 0xC003957E (display task: group-6 message dispatch) -> skin_dispatch: stock, then one refresh queued
 *        (stock updates icons and the S-meter without a refresh of their own; the refresh draws our frame)
 * skin_on (RAM) switches it; skin_block (RAM, debug) keeps stock on for DISP_MODE values set in its mask.
 */
#include <stdint.h>
#include "skin.h"

#define FB_ADDR       0xC22C7818u
#define FB            ((uint16_t *)FB_ADDR)
#define TASK_ID       ((int (*)(void))0xc001d6a3u)
#define MSG_POST      ((void (*)(uint8_t *, int))0xc007833fu)
#define RECT_BLIT     ((int (*)(const void *, const void *))0xc007907fu)
#define WIDGET_DRAW   ((void (*)(uint8_t *, const uint8_t *))0xc00744ddu)
#define REFRESH_STOCK ((uint32_t (*)(uint8_t *))0xc0070479u)
#define RTC_GET       ((int (*)(uint8_t *))0xc003b329u)        /* 0 = ok: [3] hour, [4] minute */
#define DISP_REFRESH  ((void (*)(void))0xc0037d4du)
#define DISP_DISPATCH ((void (*)(uint8_t *))0xc007039du)        /* display msg group 6 -> table 0xC014FE7C */
#define POOL_OF       ((uint32_t (*)(uint32_t))0xc001d5fdu)     /* message pool of a task (as c007833e) */
#define MB_ALLOC      ((int (*)(uint32_t, uint32_t, void **))0xc001c613u)
#define MB_SEND       ((int (*)(uint32_t, void *))0xc001c4e5u)
#define MB_CHECK      ((void (*)(int))0xc001ada1u)

#define DISP_MODE     (*(volatile uint8_t *)0xC235E2FCu)
#define TICK          (*(volatile const uint32_t *)0x01F0D010u)   /* free-running timer (Timer64P3 TIM12), ~89 MHz */
#define HOLD_MAX      22000000u                                   /* ~250 ms */
#define CALL_POP      (*(volatile const uint8_t *)0xC235D510u)   /* stock's call pop-up (a call addressed to us): 2, 3 open */
#define CALL_REC      ((const volatile char *)0xC235CAD0u)        /* its record: +4 MY, +0xC suffix, +0x10 / +0x18 RPT1 / 2,
                                                                     +0x20 UR (8 each, suffix 4), +0x28 message (20) */
#define DISP_OVERLAY  (*(volatile uint8_t *)0xC235E2FEu)   /* 1 while stock shows something on top (F / lock / lists) */
#define LAYOUT(b)     (*(volatile uint8_t *)(0xC235E1C0u + (b)))   /* 2/3 FM-type, 4..7 DV / DR, 1 hidden */
#define DISP_SEL      (*(volatile uint8_t *)0xC235E2F8u)
#define SINGLE_FLAG   (*(volatile uint8_t *)0xC235ABB6u)
#define CLOCK_12H     (*(volatile uint8_t *)0xC235DEE1u)
#define BAND_FREQ(b)  (*(volatile uint32_t *)(0xC235C1A0u + (b) * 0x28u))
#define BAND_SHIFT(b) (*(volatile uint32_t *)(0xC235C1A4u + (b) * 0x28u))
#define BAND_CLASS(b) (*(volatile uint8_t *)(0xC235D3C8u + (b) * 0x14u + 2u))   /* 0 FM 1 NFM 2 DR 3 DV 4 LSB 5 USB 6 CW 7 AM 8 WFM */
#define VM_STATE(b)   (*(volatile uint8_t *)(0xC235AB73u + (b) * 0x10u))
#define MEM_CH(b)     (*(volatile uint16_t *)(0xC235D30Cu + (b) * 2u))
#define MEM_NAME(i)   ((const volatile uint8_t *)(0xC0C10000u + (i) * 16u))
#define MEM_COUNT     0x471u
#define BAND_ICON(b, i) (*(volatile uint16_t *)(0xC235A324u + (b) * 0x6Eu + (i) * 2u))   /* bits 1-2: 1 on, 2 blink */
#define STAT_ICON(i)  (*(volatile uint16_t *)(0xC235D45Cu + (i) * 2u))
#define BATT_ICON     (*(volatile uint8_t *)0xC235E1C5u)                  /* status image slot 18..33 */
#define SMETER(b)     (*(volatile uint16_t *)(0xC235E1C8u + (b) * 2u))    /* level in the high byte (0..9) */

/* settings (Digital > 65x OpenD74), unused settings bytes 0x1C00.. (erased = 0xFF = default): [0] 650 Clock Format
   1 = 12 hour, [1] 651 Main Screen 1 = stock */
#define SET_WR        ((int (*)(uint32_t, uint32_t, const void *))0xc00108dbu)
#define UI_ADDR       0x1C00u
#define UI_SET(o)     (*(volatile const uint8_t *)(0xC0C00000u + UI_ADDR + (o)))
void skin_poke(void);
uint32_t ui_clock_get(void) { return UI_SET(0) == 1; }
void ui_clock_set(uint32_t v) { uint8_t b = v == 1; SET_WR(UI_ADDR, 1, &b); skin_poke(); }
uint32_t ui_screen_get(void) { return UI_SET(1) == 1; }
void ui_screen_set(uint32_t v) { uint8_t b = v == 1; SET_WR(UI_ADDR + 1, 1, &b); skin_poke(); }

uint8_t skin_on = 1;                  /* poke 0 to get the stock main screen back (651 Main Screen = Stock does too) */
uint32_t skin_block;                  /* debug: DISP_MODE values (bit n) that stay stock */
int8_t skin_tx_band = -1;             /* trim.c: band transmitting, -1 = none */
uint32_t skin_frames, skin_blits, skin_rows;   /* debug counters (peek): renders, our blits, rows sent */
uint32_t skin_gathers, skin_other;     /* debug: frame() calls; stock blits from other images swallowed */
uint32_t skin_pass_other;              /* debug (poke 1): let stock blits from other images through */
uint32_t skin_mpass, skin_mflush, skin_mhold_to;   /* debug: stock blits passed to the LCD in a menu session; held
                                                     redraws flushed as stock frames; held redraws that timed out */
uint32_t skin_mpass_id[8];             /* debug: message id | mode << 24 being handled when such a blit passed */
uint16_t skin_mpass_r[8][4];           /* debug: its rect x, y, w, h */
uint32_t skin_mflush_why[8];           /* debug: why a held redraw went stock: bit 0 other, 1 title seen, 2 list, 3 item
                                          list, 4 rows, 5 text entry; mode << 8; message id low 16 << 16 */
static uint32_t cur_id;                /* the display message being handled */
struct skin_olog { uint32_t img; uint16_t x, y, w, h; } skin_olog[16];   /* debug: the last such blits */
uint8_t skin_dv_live[2];              /* D-STAR call being received per band (dualdv.c events) */
static struct { char my[14], ur[9], msg[21]; } dv[2];
static uint8_t nm_vm[2];                /* VFO / memory state and channel of each band when its name line was posted */
static uint16_t nm_ch[2];   /* from the ED0102 payloads (research/arm_modes_ui.md Q3) */

static uint16_t buf[2][SK_W * SK_H] __attribute__((aligned(4)));
static int cur, lcd_ours, in_refresh, in_own, queued, fb_dirty;
static sk_state_t st, last_st;
static sk_menu_t mn, last_mn;
static int last_sc;

/* ---- copies of the stock text widgets (main screen, types 0..13; for the screen and for mapping them) ---- */
#define SKW_COLS 32
char skin_wtxt[14][2][SKW_COLS + 1];
struct skw_log { uint8_t type, col, row, flags; uint16_t len, mode; char t[24]; };
struct skw_log skin_wlog[32];
uint32_t skin_wlog_n;

/* ---- menus (stock display modes 5 group grid, 1 one-line lists: subgroups / value editor, 4 item list) ----
 * The stock menu logic stays; we draw it. Item list: the UI-task builder c012ef30 posts 3 rows (msg 0x600101, texts
 * on its stack); skin_mlist (bl @ c012f006) formats a 6-row window with the stock label / value functions first.
 * One-line lists (0x600191) carry 6 rows: copied while the message is handled. Headers: text widgets 0..2. */
#define MENU_CUR    ((volatile const uint8_t *)0xC235DE43u)   /* [0] subgroup, [2] cursor, [3] first row shown */
#define MENU_GROUP  (*(volatile const uint8_t *)0xC235E332u)
#define MENU_ITEM   (*(volatile const uint16_t *)0xC235ABACu)  /* current menu item */
#define MENU_GTAB   0xC012F07Cu       /* 12 B per group, +8: its subgroup table (8 B each: u16 first item, +4 u8 count) */
#define MENU_ITEMS  (*(const uint32_t *)0xC012EF2Cu)            /* literal: the item table (menu.c), 16 B per item */
#define ITEM_LABEL  ((void (*)(int, char *))0xc012f0e9u)
#define ITEM_VALUE  ((void (*)(int, char *))0xc012f101u)
#define MODEL       ((uint32_t (*)(void))0xc0027a01u)
#define LIST_POST   ((void (*)(void *))0xc00385c1u)

static char *put_s(char *p, const char *q);
static char *put_u(char *p, uint32_t v, int min);
static char *put_hm(char *p, unsigned hh, unsigned mm);
static char *put_s(char *p, const char *q);
static int starts(const char *t, const char *p);
struct sk_call_s { uint8_t live, band, kind, hh, mm; char call[12], sub[32], dst[24]; uint32_t secs; };
extern struct sk_call_s sk_call;
static void copy_s(char *d, const char *s, int n) { int i; for (i = 0; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
/* stock soft-key ids (msg 0x6000e1, u16 left / right; images 0xC0132FF8[id]) as text; 0x44 bar only, 0x45 none */
static const char *const softkey[0x44] = {
    "Back", "Hira", "Kata", "A", "Kana", "A", "Kanji", "Move", "Clear", "Cancel", "Space", "Edit", "My Pos.", "Copy",
    "Stop", "Send", "Always", "M/V", "Auto", "", "Start", "Digi", "DigiSearch", "Top", "No", "<", "ESC",
    "Check", "Clear", "Edit", "Add", "Write", "OK", "Lockout", "Name", "Callsign", "Select", "Detail", "Position",
    "Apply", "Display", "Use", "PosMem", "Time", "TP.", "Yes", "Detect", "Connect", "Info", "Disconnect", "Start",
    "Reset", "REC", "Once", "Exit", "Seek", "Pause", "Cancel", "Enter", "No", "Split", "Back", "", "My", "Send",
    "Input", ">", "Copy",
};
/* menu screen contents, gathered in the display task: text widgets (type 0 title, 1 number, 2 name, 3 body rows,
   4 footer text) by row, and the list messages */
#define MW_T 6                        /* types 0..5 (5: the Programmable VFO range "410 - 469") */
#define MW_R 6
static struct {
    char t[MW_T][MW_R][40];           /* printable, blanks kept */
    uint8_t hl[MW_T][MW_R], fl[MW_T][MW_R];
    uint8_t seen[MW_T];               /* rows posted on this screen */
    uint8_t use[MW_T];                /* rows whose text ends in '\r': stock's "USE" badge (Packet Path) */
} mw;
static struct {
    uint8_t mode, session, other, chk_set, chk, dfm;   /* dfm: the session is the Digital Function Menu */
    uint8_t from_main;                /* the session began on a list / editor of the main screen, not in the menu */
    uint16_t key[2];                  /* soft-key ids (0x6000e1) */
    uint8_t l_have, l_lines, l_kind, l_align[6], l_attr[6];   /* one-line list 0x600191 */
    uint16_t l_total, l_top, l_cursor;
    char l_row[6][40];
    uint8_t i_have, i_ours;           /* item list 0x600101: ours (skin_mlist) or another two-line list */
    uint16_t i_total, i_top, i_cursor;
    char i_lab[3][40], i_val[3][40];
    uint8_t r_have;                   /* range (0x600231, Programmable VFO): +8 / +12 band limits high / low, +16 / +20
                                         the range high / low (kHz), +24 texts unit, low limit, high limit; the range
                                         itself is text widget type 5 ("410 - 469") */
    char r_txt[3][16];
    uint32_t r_val[4];
    uint8_t bal_have, bal_a, bal_b, batt_have;   /* Balance (0x600241: [1] A, [2] B), Battery Level (0x600201) */
    uint8_t t_have, t_cur;            /* text entry (0x600281: +4 cursor, +8 text) */
    uint8_t pop;                      /* a message pop-up (mode 0x20, its first row has the message icon 0x1c) */
    uint8_t g_have, g_centre;         /* message (0x6001d1: +4 align per line, 2 = centred (bit n), +28 six line texts) */
    char g_line[6][28];
    char t_text[64];
    char group[33];                   /* group name from the grid (the subgroup list has it as its title) */
    char num[8];                      /* number of the last item list, for an editor's header */
    uint8_t l_use;                    /* one-line list rows with the "USE" badge ('\r') */
    uint8_t img_have;                 /* a list image (0x600191 +12): copied from stock's frame into mimg */
    uint32_t img_sum;
    uint8_t hold, flush;              /* a stock redraw (0x600151 .. soft keys 0x6000e1) is under way: the LCD keeps our
                                         last frame; flush: it ended on a screen we do not draw, show stock's frame */
    uint32_t hold_t;
} mc;
static uint16_t mimg[SK_IMG_W * SK_IMG_H];
/* stock list layout 3 (as the 0x600191 handler): +0 x, +2 y, +6 column gap, +7 line gap, +11 font; font cell w / h */
#define LIST_LAYOUT ((const uint8_t *(*)(int))0xc00789c9u)
#define FONT_CW     ((int (*)(int))0xc0077c17u)
#define FONT_CH     ((int (*)(int))0xc0077c4du)
static struct { uint32_t tag; uint16_t total, top, cursor; uint8_t ok, g, sub; sk_mrow_t row[SK_MROWS]; } ml;

static void zero(void *d, unsigned n) { uint8_t *p = d; while (n--) *p++ = 0; }
static int strlen_s(const char *a) { int n = 0; while (a[n]) n++; return n; }
static int str_eq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int has_cr(const char *t, int n) { int i; for (i = 0; i < n && t[i]; i++) if (t[i] == '\r') return 1; return 0; }
static int printable(unsigned char c) { return (c >= 0x20 && c < 0x7F) || c == 0xB0 || c == 0xB1 || c == 0xB7; }
static void raw_copy(char *d, const char *s, int n)      /* printable, everything else as a blank */
{
    int i;
    for (i = 0; i < n - 1 && s[i]; i++) d[i] = printable((unsigned char)s[i]) ? s[i] : ' ';
    d[i] = 0;
}
static void trim_copy(char *d, const char *s, int n)     /* printable, blanks trimmed and runs of them as one */
{
    int i = 0, k;
    while (*s == ' ') s++;
    for (k = 0; s[k] && i < n - 1; k++) {
        char c = printable((unsigned char)s[k]) ? s[k] : ' ';
        if (c == ' ' && i > 0 && d[i - 1] == ' ') continue;
        d[i++] = c;
    }
    while (i > 0 && d[i - 1] == ' ') i--;
    d[i] = 0;
}
/* "0.4 kHz          +-0", "Free     : 29.6GB": label and value, split at the first run of 3+ blanks (a leading ':'
   of the value dropped) */
static void split_row(sk_mrow_t *r, const char *s)
{
    char a[40];
    const char *v;
    int k;
    raw_copy(a, s, sizeof a);
    for (k = 1; a[k] && !(a[k] == ' ' && a[k + 1] == ' ' && a[k + 2] == ' ' && a[k - 1] != ' '); k++) ;
    if (a[k]) {
        a[k] = 0;
        for (v = a + k + 1; *v == ' '; v++) ;
        if (*v == ':') v++;
        trim_copy(r->value, v, sizeof r->value);
    } else r->value[0] = 0;
    trim_copy(r->label, a, sizeof r->label);
}

static void screen_reset(void)
{
    int k;
    for (k = 1; k < MW_T; k++) mw.seen[k] = 0;
    mc.other = mc.chk_set = mc.l_have = mc.i_have = mc.i_ours = mc.bal_have = mc.batt_have = mc.t_have = 0;
    mc.l_use = mc.img_have = mc.g_have = mc.r_have = mc.pop = 0;
    mc.key[0] = mc.key[1] = 0x45;
}

static void menu_widget(const uint8_t *w, const char *t)
{
    unsigned type = w[0], row = w[6];
    int k;
    char b[40];
    if (type >= MW_T || row >= MW_R) return;
    raw_copy(b, t, sizeof b);
    if (type == 0 && row == 0 && !str_eq(b, mw.t[0][0])) screen_reset();   /* another screen */
    if (type == 2 && row == 0 && DISP_MODE == 5) trim_copy(mc.group, b, sizeof mc.group);   /* the grid's group: a
                                                  typed number can leave the grid before a frame of it is drawn */
    copy_s(mw.t[type][row], b, sizeof mw.t[type][row]);
    mw.hl[type][row] = w[15]; mw.fl[type][row] = w[4];
    mw.seen[type] |= (uint8_t)(1u << row);
    if (has_cr(t, 40)) mw.use[type] |= (uint8_t)(1u << row); else mw.use[type] &= (uint8_t)~(1u << row);
    if (type == 3 && row == 0 && DISP_MODE == 0x20) {   /* message pop-up: " \x1c\x1aPG12345   14:14" */
        for (k = 0; k < 4 && t[k] && t[k] != 0x1c; k++) ;
        mc.pop = k < 4 && t[k] == 0x1c;
    }
}

static int hidden(int it)                                 /* as c012ecb4: model-only items */
{
    const uint8_t *e = (const uint8_t *)(MENU_ITEMS + (uint32_t)it * 16u);
    uint32_t m = MODEL();
    return (e[3] == 0x7f && m != 2 && m != 3 && m != 4) || (e[4] == 0x7f && m != 0 && m != 1);
}

/* UI task, instead of c012ef30's post of the item list: our 6-row window first */
void skin_mlist(uint8_t *p)
{
    int g = MENU_GROUP, sub = MENU_CUR[0], cursor = MENU_CUR[2], raw, it, idx, k, n = 0;
    const uint8_t *se = (const uint8_t *)*(const uint32_t *)(MENU_GTAB + (uint32_t)g * 12u + 8u) + sub * 8;
    static char lb[48], vb[48];       /* UI task only; off its stack (we run inside c012ef30's frame) */
    ml.ok = 0;
    raw = se[4];
    for (k = 0, it = *(const uint16_t *)se; k < raw; k++) if (!hidden(it + k)) n++;
    if (skin_on && n > 0 && cursor < n) {
        int top = (ml.g == g && ml.sub == sub) ? ml.top : 0;
        if (cursor < top) top = cursor;
        if (cursor > top + SK_MROWS - 1) top = cursor - (SK_MROWS - 1);
        if (top > n - SK_MROWS) top = n - SK_MROWS;
        if (top < 0) top = 0;
        for (k = 0, idx = 0, it = *(const uint16_t *)se; k < raw; k++, it++) {
            if (hidden(it)) continue;
            if (idx == cursor && it != MENU_ITEM) break;     /* not the list we think it is: stock draws it */
            if (idx >= top && idx < top + SK_MROWS) {
                sk_mrow_t *r = &ml.row[idx - top];
                zero(lb, sizeof lb); zero(vb, sizeof vb);
                ITEM_LABEL(it, lb); ITEM_VALUE(it, vb);
                lb[sizeof lb - 1] = vb[sizeof vb - 1] = 0;
                trim_copy(r->label, lb, sizeof r->label); trim_copy(r->value, vb, sizeof r->value);
                r->flags = 0;
            }
            idx++;
        }
        if (k == raw) {
            ml.total = (uint16_t)n; ml.top = (uint16_t)top; ml.cursor = (uint16_t)cursor;
            ml.g = (uint8_t)g; ml.sub = (uint8_t)sub; ml.tag = *(uint32_t *)(p + 20); ml.ok = 1;
        }
    }
    LIST_POST(p);
}

/* display task, before each message: which menu screen is up; after it: what it showed */
static int menu_up(uint32_t m);
static uint32_t flush_n;
static void to_stock(uint32_t m)       /* a held redraw ended on a screen we do not draw: stock's frame goes out */
{
    mc.flush = 1;
    skin_mflush_why[flush_n++ & 7u] = (uint32_t)mc.other | (mw.seen[0] & 1u) << 1 | (uint32_t)mc.l_have << 2 |
        (uint32_t)mc.i_have << 3 | (mw.seen[3] ? 1u : 0u) << 4 | (uint32_t)mc.t_have << 5 | (m & 0xFFu) << 8 |
        (cur_id & 0xFFFFu) << 16;
}
static void menu_pre(uint32_t m)
{
    if (m == 5) { mc.session = 1; mc.from_main = 0; }   /* the menu grid / Digital Function Menu */
    else if (m == 0) mc.session = mc.hold = mc.flush = 0;
    else if (!mc.session && (m == 1 || m == 2 || m == 4 || m == 0x20)) { mc.session = 1; mc.from_main = 1; }   /* a list or editor
                                                  opened from the main screen (Memory Channel List: OK on a channel) */
    if (m != mc.mode) {
        mc.mode = (uint8_t)m; screen_reset(); mw.seen[0] = 0; mw.t[0][0][0] = 0;
        if (mc.session && m != 0) { mc.hold = 1; mc.hold_t = TICK; }   /* another menu screen comes */
    }
}

static void menu_post(const uint8_t *msg, uint32_t m)
{
    uint32_t id = *(const uint32_t *)(msg + 4);
    const uint8_t *pl = msg + 12;
    int k;
    if (!mc.session || (id >> 16) != 0x60u) return;
    switch (id) {
    case 0x6000e1u:                   /* the soft keys: the last message of a stock redraw */
        mc.key[0] = *(const uint16_t *)pl; mc.key[1] = *(const uint16_t *)(pl + 2);
        if (mc.hold) { mc.hold = 0; if (!menu_up(m)) to_stock(m); }
        return;
    case 0x600191u:
        mc.l_total = *(const uint16_t *)pl; mc.l_top = *(const uint16_t *)(pl + 2);
        mc.l_cursor = *(const uint16_t *)(pl + 4); mc.l_lines = pl[6] == 2 ? 2 : 1; mc.l_kind = pl[10];
        for (k = 0; k < 6; k++) {
            const char *t = *(const char *const *)(pl + 28 + 4 * k);
            mc.l_align[k] = pl[16 + k]; mc.l_attr[k] = pl[22 + k];
            if (t && k < mc.l_total - mc.l_top) raw_copy(mc.l_row[k], t, sizeof mc.l_row[k]); else mc.l_row[k][0] = 0;
            if (t && k < mc.l_total - mc.l_top && has_cr(t, 40)) mc.l_use |= (uint8_t)(1u << k);
            else mc.l_use &= (uint8_t)~(1u << k);
        }
        mc.l_have = 1;
        mc.img_have = 0;
        if (pl[12] && pl[14] < 6) {   /* an image in row +14 at column +13 (c0075088): stock just drew it into FB */
            const uint8_t *L = LIST_LAYOUT(3);
            int x = *(const uint16_t *)L + (FONT_CW(L[11]) + L[6]) * pl[13];
            int y = *(const uint16_t *)(L + 2) + (FONT_CH(L[11]) + L[7]) * (pl[14] + pl[8]), i, j;
            uint32_t sum = 0;
            if (x >= 0 && y >= 0 && x + SK_IMG_W <= SK_W && y + SK_IMG_H <= SK_H) {
                for (j = 0; j < SK_IMG_H; j++)
                    for (i = 0; i < SK_IMG_W; i++) {
                        uint16_t v = FB[(y + j) * SK_W + x + i];
                        mimg[j * SK_IMG_W + i] = v; sum = (sum << 5 | sum >> 27) + v;
                    }
                mc.img_have = 1; mc.img_sum = sum;
            }
        }
        if (!mc.chk_set) { mc.chk = (uint8_t)mc.l_cursor; mc.chk_set = 1; }
        return;
    case 0x600101u:
        mc.i_ours = m == 4 && ml.ok && *(const uint32_t *)(pl + 20) == ml.tag;
        mc.i_total = *(const uint16_t *)pl; mc.i_top = *(const uint16_t *)(pl + 2); mc.i_cursor = *(const uint16_t *)(pl + 4);
        for (k = 0; k < 3; k++) {
            const char *a = *(const char *const *)(pl + 20 + 4 * k), *v = *(const char *const *)(pl + 36 + 4 * k);
            if (a) raw_copy(mc.i_lab[k], a, sizeof mc.i_lab[k]); else mc.i_lab[k][0] = 0;
            if (v) raw_copy(mc.i_val[k], v, sizeof mc.i_val[k]); else mc.i_val[k][0] = 0;
        }
        mc.i_have = 1;
        if (mc.i_ours && (mw.seen[1] & 1u)) trim_copy(mc.num, mw.t[1][0], sizeof mc.num);
        return;
    case 0x600231u:
        for (k = 0; k < 3; k++) {
            const char *t = *(const char *const *)(pl + 24 + 4 * k);
            if (t) trim_copy(mc.r_txt[k], t, sizeof mc.r_txt[k]); else mc.r_txt[k][0] = 0;
        }
        for (k = 0; k < 4; k++) mc.r_val[k] = *(const uint32_t *)(pl + 8 + 4 * k);
        mc.r_have = 1;
        return;
    case 0x600241u: mc.bal_have = 1; mc.bal_a = pl[1]; mc.bal_b = pl[2]; return;
    case 0x6001d1u:                   /* a message: "Are you sure you want to format the microSD card?" (c0070b85) */
        for (k = 0; k < 6; k++) {
            const char *t = *(const char *const *)(pl + 28 + 4 * k);
            if (t) trim_copy(mc.g_line[k], t, sizeof mc.g_line[k]); else mc.g_line[k][0] = 0;
        }
        for (k = 0, mc.g_centre = 0; k < 6; k++) if (pl[4 + k] == 2) mc.g_centre |= (uint8_t)(1u << k);
        mc.g_have = 1;
        return;
    case 0x600201u: mc.batt_have = 1; return;
    case 0x600281u: {
        const char *t = *(const char *const *)(pl + 8);
        mc.t_cur = (uint8_t)*(const uint16_t *)(pl + 4);
        if (t) raw_copy(mc.t_text, t, sizeof mc.t_text); else mc.t_text[0] = 0;
        mc.t_have = 1;
        return;
    }
    case 0x6002e1u:                   /* microSD View: its usage chart (not drawn; the text rows are) */
    case 0x6000f1u: case 0x600031u: case 0x600071u: case 0x600081u: case 0x6000b1u: case 0x6000c1u:
    case 0x600151u: case 0x600131u: case 0x600021u:
        return;
    case 0x600011u: case 0x600041u: case 0x600141u:   /* the pop-up's layers and icons (envelope, arrow) */
        if (m == 0x20) return;
        mc.other = 1;
        return;
    default:                          /* something we do not draw (text entry 0x600281, graphics, ...): stock */
        mc.other = 1;
        return;
    }
}

static int menu_up(uint32_t m)
{
    if (!mc.session) return 0;
    if (m == 5) { const char *q = mw.t[1][0]; while (*q == ' ') q++; return *q >= '1' && *q <= '9'; }
    if (m == 0x20) return !mc.other && mc.pop && (mw.seen[3] & 1u);
    if (m != 1 && m != 2 && m != 4) return 0;
    return !mc.other && (mw.seen[0] & 1u) && (mc.l_have || mc.i_have || mw.seen[3] || mc.batt_have || mc.t_have ||
                                              mc.g_have || mc.r_have);
}

static int is_editor(const char *title)   /* a value editor has the current item's label as its title */
{
    static char lb[48];                    /* display task only */
    char a[40], b[40];
    zero(lb, sizeof lb);
    ITEM_LABEL(MENU_ITEM, lb);
    lb[sizeof lb - 1] = 0;
    trim_copy(a, lb, sizeof a); trim_copy(b, title, sizeof b);
    return a[0] && str_eq(a, b) && ((const uint8_t *)(MENU_ITEMS + (uint32_t)MENU_ITEM * 16u))[2] == 0;   /* kind 0 */
}

static uint16_t pop_key[2] = { 0x45, 0x45 };   /* soft keys stock posted on the main screen (its call pop-up's) */
static uint8_t pop_t[3];                        /* the pop-up's time: [0] set, hour, minute */
static void fld(char *d, const volatile char *q, int n)   /* a blank-padded record field, trimmed */
{
    int i;
    for (i = 0; i < n && q[i] >= ' ' && q[i] <= '~'; i++) d[i] = q[i];
    while (i && d[i - 1] == ' ') i--;
    d[i] = 0;
}
/* stock's call pop-up (a D-STAR call to our callsign, or one of our modes' calls ui.c puts in the stock call record) */
static void call_build(sk_menu_t *o)
{
    static const char *const ours[5] = { "DMR", "YSF", "NXDN", "M17", "P25" };
    char my[9], sfx[5], ur[9], r1[9], r2[9], msg[21], *p;
    int k, kind = -1;
    uint8_t t[16];
    fld(my, CALL_REC + 4, 8); fld(sfx, CALL_REC + 0xC, 4); fld(r1, CALL_REC + 0x10, 8); fld(r2, CALL_REC + 0x18, 8);
    fld(ur, CALL_REC + 0x20, 8); fld(msg, CALL_REC + 0x28, 20);
    for (k = 0; k < 5; k++) if (starts(sfx, ours[k]) && (sfx[3] == 0 || k == 2)) kind = k;
    o->kind = SK_M_CALL; o->sel = 0xFF;
    p = put_s(o->title, "Call  \xb7  "); put_s(p, kind >= 0 ? ours[kind] : "D-STAR");
    if (!pop_t[0] && RTC_GET(t) == 0 && t[3] < 24 && t[4] < 60) { pop_t[0] = 1; pop_t[1] = t[3]; pop_t[2] = t[4]; }
    if (pop_t[0]) put_hm(o->num, pop_t[1], pop_t[2]);
    p = put_s(o->row[0].label, my);
    if (kind < 0 && sfx[0]) { *p++ = '/'; put_s(p, sfx); }
    copy_s(o->row[0].value, msg, sizeof o->row[0].value);
    if (kind >= 0) {                              /* our modes: name and target as the main screen shows them (the
                                                     record holds them upper-case, the name cut at 20) */
        int same = sk_call.call[0] && starts(sk_call.call, my);
        if (same && sk_call.sub[0]) copy_s(o->row[0].value, sk_call.sub, sizeof o->row[0].value);
        if (same && sk_call.dst[0]) copy_s(o->row[1].label, sk_call.dst, sizeof o->row[1].label);
        else if (ur[0]) { p = put_s(o->row[1].label, "UR  "); put_s(p, ur); }
    } else {
        if (ur[0]) { p = put_s(o->row[1].label, "UR  "); put_s(p, ur); }
        if (r1[0] && !(starts(r1, "DIRECT") && starts(r2, "DIRECT"))) {
            p = put_s(o->row[2].label, "RPT  "); p = put_s(p, r1);
            if (r2[0]) { p = put_s(p, "  \xb7  "); put_s(p, r2); }
        }
    }
    o->nrow = 3;
    for (k = 0; k < 2; k++)
        if (pop_key[k] < 0x44) copy_s(k ? o->key_r : o->key_l, softkey[pop_key[k]], sizeof o->key_l);
    if (!o->key_l[0] && !o->key_r[0]) copy_s(o->key_l, "Back", sizeof o->key_l);
}

static void menu_build(sk_menu_t *o)
{
    uint32_t m = DISP_MODE;
    char title[40], *p;
    int k, n;
    zero(o, sizeof *o);
    if (m == 0) { call_build(o); return; }    /* screen() 2 on the main screen: stock's call pop-up */
    pop_t[0] = 0;
    for (k = 0; k < 2; k++)
        if (mc.key[k] < 0x44) copy_s(k ? o->key_r : o->key_l, softkey[mc.key[k]], sizeof o->key_l);
    trim_copy(title, mw.t[0][0], sizeof title);
    if (mw.seen[1] & 1u) trim_copy(o->num, mw.t[1][0], sizeof o->num);
    if (!o->num[0] && m != 5 && m != 0x20 && !mc.dfm && !mc.from_main && MENU_GROUP < 9 && MENU_CUR[0] < 10 && MENU_CUR[2] < 10) {   /* the item's menu number */
        o->num[0] = (char)('1' + MENU_GROUP); o->num[1] = (char)('0' + MENU_CUR[0]); o->num[2] = (char)('0' + MENU_CUR[2]);
        o->num[3] = 0;
    }
    if (mw.seen[4] & 1u) trim_copy(o->foot, mw.t[4][0], sizeof o->foot);
    if (m == 0x20) {                           /* a received message / page: sender and time from the first row, the
                                                  text from rows 1..5 (stock cuts it every 19 characters) */
        char h[40], *q = o->text, *e = o->text + sizeof o->text - 1;
        const char *w, *last = 0;
        o->kind = SK_M_POP; o->sel = 0xFF;
        trim_copy(h, mw.t[3][0], sizeof h);
        for (k = 0; h[k] && h[k] != ' '; k++) ;
        w = h + k; while (*w == ' ') w++;
        if (h[k]) h[k] = 0;
        for (; *w; w++) if (w[0] == ':' && w[-1] >= '0' && w[-1] <= '9') last = w;   /* "14:14" */
        if (h[0] == 'P' && h[1] == 'G' && h[2] >= '0' && h[2] <= '9') { p = put_s(o->title, "Page  \xb7  "); copy_s(p, h + 2, 20); }
        else { p = put_s(o->title, "Message  \xb7  "); copy_s(p, h, 24); }
        if (last && last[1] >= '0' && last[1] <= '9' && last[2] >= '0' && last[2] <= '9') {   /* in the clock's own style */
            const char *d = last;
            unsigned hh = 0, mul = 1;
            while (d > h && d[-1] >= '0' && d[-1] <= '9' && mul < 100u) { hh += (unsigned)(d[-1] - '0') * mul; mul *= 10u; d--; }
            if (hh < 24) put_hm(o->num, hh, (unsigned)(last[1] - '0') * 10u + (unsigned)(last[2] - '0'));
        }
        for (k = 1; k < MW_R; k++) {
            const char *r = mw.t[3][k];
            if (!(mw.seen[3] & (1u << k))) continue;
            while (*r && q < e) { if (!(*r == ' ' && (q == o->text || q[-1] == ' '))) *q++ = *r; r++; }
        }
        while (q > o->text && q[-1] == ' ') q--;
        *q = 0;
        return;
    }
    if (m == 5) mc.dfm = str_eq(title, "Digital Function Menu");
    if (m == 5 && mc.dfm) {                    /* F, MODE on a DV / DR channel */
        uint32_t b = DISP_SEL & 1u;
        o->kind = SK_M_GRID; o->grid = 1; o->sel = (uint8_t)(o->num[0] - '1');
        if (BAND_CLASS(b) != 2) o->off = (1u << 1) | (1u << 2) | (1u << 7);   /* Route, Repeater, DR Scan: DR only */
        p = put_s(o->title, "Digital  \xb7  "); trim_copy(p, mw.t[2][0], (int)(sizeof o->title - (unsigned)(p - o->title)));
        return;
    }
    if (m == 5) {
        o->kind = SK_M_GRID; o->sel = (uint8_t)(o->num[0] - '1');
        p = put_s(o->title, "Menu  \xb7  "); copy_s(p, mc.group, (int)(sizeof o->title - (unsigned)(p - o->title)));
        return;
    }
    o->kind = SK_M_LIST;
    copy_s(o->title, title, sizeof o->title);
    if (m == 4 && mc.i_ours) {                 /* the menu's item list: our 6 rows */
        char nm[40];
        const char *q = nm;
        trim_copy(nm, mw.t[2][0], sizeof nm);
        if (*q == '<') q++;
        if (*q) {
            p = put_s(o->title, title);
            p = put_s(p, "  \xb7  ");
            for (k = 0; q[k] && q[k] != '>' && p < o->title + sizeof o->title - 1; k++) *p++ = q[k];
            *p = 0;
        }
        o->total = ml.total; o->first = ml.top; o->sel = (uint8_t)(ml.cursor - ml.top);
        n = ml.total - ml.top; if (n > SK_MROWS) n = SK_MROWS;
        for (k = 0; k < n; k++) o->row[k] = ml.row[k];
        o->nrow = (uint8_t)n;
        return;
    }
    if (mc.l_have) {
        int L = mc.l_lines, te = mc.l_total / L, top = mc.l_top / L, cur = mc.l_cursor / L, vis = SK_MROWS / L;
        int sub = !mc.dfm && !mc.from_main && m == 1 && (MENU_CUR[4] == 0x5F || (str_eq(title, mc.group) && mc.group[0]));   /* subgroup
                                                  list (0x5F: subgroup level; a typed number can skip the grid) */
        int box = mc.l_kind == 2, ed = 0;
        if (!sub && !box && L == 1) ed = is_editor(title);
        if (ed) o->kind = SK_M_EDIT;
        o->two = L == 2;
        for (n = 0; n < vis && top + n < te; n++) {
            sk_mrow_t *r = &o->row[n];
            if (!mc.l_row[n * L][0] && (L == 1 || !mc.l_row[n * L + 1][0])) break;   /* padding */
            if (L == 2) {
                trim_copy(r->label, mc.l_row[n * L], sizeof r->label);
                trim_copy(r->value, mc.l_row[n * L + 1], sizeof r->value);
            } else if (mc.from_main) split_row(r, mc.l_row[n * L]);   /* "108:151.250   NFM": the mode on the right */
            else trim_copy(r->label, mc.l_row[n * L], sizeof r->label);   /* menu options ("3   sec") stay whole */
            if (sub) r->flags = SK_R_MORE;
            else if (box && mc.l_attr[n * L] != 7) r->flags = mc.l_attr[n * L] == 1 ? SK_R_BOX_ON : SK_R_BOX_OFF;
            else if (ed && top + n == mc.chk) r->flags = SK_R_CHECK;
            if (mc.l_use & (1u << (n * L))) r->flags |= SK_R_USE;
        }
        if (mc.img_have) { o->img = mimg; o->img_sum = mc.img_sum; }
        o->nrow = (uint8_t)n;
        o->first = (uint16_t)top; o->total = (uint16_t)(n < vis && top + n < te ? top + n : te);
        o->sel = (uint8_t)(cur - top);
        return;
    }
    if (mc.i_have) {                           /* another two-line list (3 entries) */
        o->two = 1;
        if (mc.from_main && (mw.seen[2] & 1u)) {   /* Set Property: "<title>  .  108:151.250 NFM" */
            char nm[40];
            trim_copy(nm, mw.t[2][0], sizeof nm);
            if (nm[0] && strlen_s(o->title) < 30) { p = put_s(o->title + strlen_s(o->title), "  \xb7  "); copy_s(p, nm, (int)(sizeof o->title - (unsigned)(p - o->title))); }
        }
        for (n = 0; n < 3 && mc.i_top + n < mc.i_total && (mc.i_lab[n][0] || mc.i_val[n][0]); n++) {
            trim_copy(o->row[n].label, mc.i_lab[n], sizeof o->row[n].label);
            trim_copy(o->row[n].value, mc.i_val[n], sizeof o->row[n].value);
        }
        o->nrow = (uint8_t)n; o->first = mc.i_top; o->total = mc.i_total < mc.i_top + n ? (uint16_t)(mc.i_top + n) : mc.i_total;
        o->sel = (uint8_t)(mc.i_cursor - mc.i_top);
        return;
    }
    if (mc.g_have) {                           /* a message: its non-empty lines */
        o->kind = SK_M_MSG; o->sel = 0xFF;
        for (k = 0, n = 0; k < 6; k++) {
            if (!mc.g_line[k][0]) continue;
            copy_s(o->row[n].label, mc.g_line[k], sizeof o->row[n].label);
            o->row[n].flags = (mc.g_centre >> k & 1u) ? 2 : 0;
            n++;
        }
        o->nrow = (uint8_t)n;
        return;
    }
    if (mc.t_have) {                           /* text entry */
        o->kind = SK_M_TEXT; o->sel = 0xFF;
        copy_s(o->text, mc.t_text, sizeof o->text);
        for (k = (int)strlen_s(o->text); k > 0 && o->text[k - 1] == ' ' && k > mc.t_cur + 1; k--) o->text[k - 1] = 0;
        o->cur = mc.t_cur;
        return;
    }
    if (mc.r_have) {                           /* a range (Programmable VFO): "410 - 469" MHz, a bar in the band */
        uint32_t lmax = mc.r_val[0], lmin = mc.r_val[1], hi = mc.r_val[2], lo = mc.r_val[3], span;
        char t[40];
        o->kind = SK_M_VALUE; o->gauge = 3; o->sel = 0xFF; o->nrow = 3;
        trim_copy(t, mw.t[5][0], sizeof t);
        for (k = 0; t[k] && !(t[k] == ' ' && t[k + 1] == '-' && t[k + 2] == ' '); k++) ;
        if (t[k]) { t[k] = 0; copy_s(o->row[1].label, t + k + 3, sizeof o->row[1].label); }
        copy_s(o->row[0].label, t, sizeof o->row[0].label);
        copy_s(o->row[2].label, mc.r_txt[0], sizeof o->row[2].label);
        if (lmax <= lmin) { lmax = lmin + 1; }
        span = lmax - lmin;
        if (lo > hi) { uint32_t x = lo; lo = hi; hi = x; }   /* while editing, the low end can pass the high one */
        if (lo < lmin) lo = lmin;
        if (hi > lmax) hi = lmax;
        o->level = (uint8_t)((lo - lmin) * 100u / span); o->level2 = (uint8_t)((hi - lmin) * 100u / span);
        copy_s(o->row[0].value, mc.r_txt[1], sizeof o->row[0].value);
        copy_s(o->row[1].value, mc.r_txt[2], sizeof o->row[1].value);
        return;
    }
    if (mc.batt_have) {                        /* Battery Level: the level we show in the top bar */
        uint32_t bi = BATT_ICON, lv = bi >= 18 && bi <= 29 ? (29 - bi) * 100 / 11 : bi >= 30 && bi <= 33 ? 100 : 0;
        o->kind = SK_M_VALUE; o->gauge = 2; o->level = (uint8_t)lv; o->sel = 0xFF; o->nrow = 1;
        p = put_u(o->row[0].label, lv, 1); put_s(p, bi >= 30 && bi <= 33 ? " %  charging" : " %");
        return;
    }
    /* text rows (widget type 3): one row = a value screen; else rows, a value line (flag 0x01) joined to the row
       above it as its second line; one row highlighted */
    p = mw.t[3][0];
    for (k = 0, n = 0; k < MW_R; k++) {
        char t[40];
        if (!(mw.seen[3] & (1u << k))) continue;
        trim_copy(t, mw.t[3][k], sizeof t);
        if (t[0]) { n++; p = (char *)mw.t[3][k]; }
    }
    if (n == 1 || mc.bal_have) {
        o->kind = SK_M_VALUE; o->sel = 0xFF; o->nrow = 1;
        trim_copy(o->row[0].label, p, sizeof o->row[0].label);
        if (mc.bal_have) {
            unsigned a = mc.bal_a, b = mc.bal_b;
            o->gauge = 1; o->level = (uint8_t)(a + b ? b * 100 / (a + b) : 50);   /* 0 = all A, 100 = all B */
        }
        return;
    }
    o->sel = 0xFF;
    for (k = 0, n = 0; k < MW_R && n < SK_MROWS; k++) {
        if (!(mw.seen[3] & (1u << k))) continue;
        if ((mw.fl[3][k] & 0x01u) && n > 0 && !o->row[n - 1].value[0]) {   /* a value line */
            trim_copy(o->row[n - 1].value, mw.t[3][k], sizeof o->row[n - 1].value);
            if (mw.hl[3][k]) o->sel = (uint8_t)(n - 1);
            o->two = 1;
            continue;
        }
        split_row(&o->row[n], mw.t[3][k]);
        if (!o->row[n].label[0] && !o->row[n].value[0]) continue;
        if (mw.use[3] & (1u << k)) o->row[n].flags |= SK_R_USE;
        if (mw.hl[3][k]) o->sel = (uint8_t)n;
        n++;
    }
    if (o->two && n > SK_MROWS / 2) o->two = 0;   /* too many rows for two lines each */
    o->nrow = (uint8_t)n; o->total = (uint16_t)n;
}

int ui_ur_label(uint32_t band, char *t);   /* ui.c: the band's target label ("DMR TG91 TS2"), t[40]; 0 = none */
int ui_is_ur_txt(const char *t);             /* ui.c: t is its posted target label */

void skin_widget(uint8_t *w, const uint8_t *rg)
{
    const char *t = *(const char *const *)(w + 20);
    unsigned type = w[0], col = w[1], row = w[6], len = *(uint16_t *)(w + 2), i;
    struct skw_log *l = &skin_wlog[skin_wlog_n++ & 31u];
    WIDGET_DRAW(w, rg);
    l->type = (uint8_t)type; l->col = (uint8_t)col; l->row = (uint8_t)row; l->flags = w[4];
    l->len = (uint16_t)len; l->mode = DISP_MODE;
    for (i = 0; i < sizeof l->t - 1 && t && t[i]; i++) l->t[i] = t[i];
    l->t[i] = 0;
    if (DISP_MODE != 0) { if (t) menu_widget(w, t); return; }
    if (type >= 14 || row >= 2 || !t) return;
    if (ui_is_ur_txt(t)) return;             /* ui.c's target label over the stock name line ("YSF ALL" after the
                                                memory name): that is for the stock screen; ours keeps the name and
                                                shows the label in the footer (gather), or each channel change
                                                flashed the name first */
    if (!len) for (len = 0; t[len] && len < SKW_COLS; len++) ;
    for (i = 0; i < len && col + i < SKW_COLS; i++) skin_wtxt[type][row][col + i] = t[i] ? t[i] : ' ';
    /* a post from column 0 is the whole line: cut the tail of a longer earlier text ("Ch 2" after
       "Group Link Scan" showed "Ch 2up Link Scan") */
    if (col == 0 || !skin_wtxt[type][row][col + i]) skin_wtxt[type][row][col + i] = 0;
    if (row == 0 && (type == 1 || type == 4 || type == 6 || type == 10)) {   /* a band's name line: what it was for */
        unsigned b = type == 4 || type == 10;
        nm_vm[b] = VM_STATE(b); nm_ch[b] = MEM_CH(b);
    }
}

/* ---- text helpers ---- */
static char *put_s(char *p, const char *q) { while (*q) *p++ = *q++; *p = 0; return p; }
static char *put_u(char *p, uint32_t v, int min)
{
    char t[10];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v || n < min);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}
/* "16:16", or "4:16 PM" with the 12 hour clock; at most 8 characters */
static char *put_hm(char *p, unsigned hh, unsigned mm)
{
    unsigned h = hh, h12 = UI_SET(0) == 1 || CLOCK_12H;
    if (h12) { h %= 12u; if (!h) h = 12; }
    p = put_u(p, h, h12 ? 1 : 2); *p++ = ':'; p = put_u(p, mm, 2);
    if (h12) p = put_s(p, hh < 12 ? " AM" : " PM");
    return p;
}
static char *put_n(char *p, const volatile uint8_t *q, int n)                 /* trimmed, printable */
{
    int i, k = n;
    while (k > 0 && (q[k - 1] == ' ' || q[k - 1] == 0)) k--;
    for (i = 0; i < k && q[i]; i++) *p++ = (q[i] >= 0x20 && q[i] < 0x7F) ? (char)q[i] : ' ';
    *p = 0;
    return p;
}
static void copy(char *d, const char *s, int n) { int i; for (i = 0; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }

static void freq_txt(char *p, uint32_t hz)
{
    uint32_t f = hz % 1000000u;
    p = put_u(p, hz / 1000000u, 1); *p++ = '.';
    p = put_u(p, f / 1000u, 3);
    if (f % 1000u) { *p++ = (char)('0' + f / 100u % 10u); if (f % 100u) *p++ = (char)('0' + f / 10u % 10u); }
    *p = 0;
}

/* icon state: bit 0 suppressed, bits 1-2: 1 on, 2 blinking (0 / 3 off) */
static int icon_st(uint16_t v) { uint32_t k = (v >> 1) & 3u; return (v & 1u) ? 0 : k == 1u ? 1 : k == 2u ? 2 : 0; }
static int icon_on(uint32_t band, int i) { return icon_st(BAND_ICON(band, i)) != 0; }
static int stat_on(int i) { return icon_st(STAT_ICON(i)) != 0; }

/* stock name line of a band: widget type 1 / 4 on FM-type layouts, 6 / 10 on DV / DR layouts. While scanning,
   stock writes the scan kind there ("Band Scan", "Program Scan", "Group Link Scan", "MHz Scan", ...) */
static const char *stock_name(uint32_t b)
{
    const char *t = skin_wtxt[LAYOUT(b) >= 4 ? (b ? 10 : 6) : (b ? 4 : 1)][0];
    while (*t == ' ') t++;
    return t;
}
static int starts(const char *t, const char *p)
{
    while (*p && *t == *p) { t++; p++; }
    return !*p;
}

static int is_scan(const char *t)
{
    int n = 0;
    while (t[n]) n++;
    while (n && t[n - 1] == ' ') n--;
    return n >= 4 && t[n - 4] == 'S' && t[n - 3] == 'c' && t[n - 2] == 'a' && t[n - 1] == 'n';
}

static void add_pill(sk_band_t *b, const char *t, uint16_t bg, uint16_t fg)
{
    if (b->npill >= SK_PILLS) return;
    copy(b->pill[b->npill].t, t, sizeof b->pill[0].t);
    b->pill[b->npill].bg = bg; b->pill[b->npill].fg = fg;
    b->npill++;
}

/* ---- from ui.c ---- */
uint32_t ui_rx_mode(uint32_t band);   /* 1 DMR 2 YSF 3 NXDN 4 M17 5 D-STAR 6 FM 7 P25 */

static const char *const kind_txt[] = { "DMR", "YSF", "NXDN", "M17", "P25", "PAGE" };

static const char *mode_txt(uint32_t b, int *digital)
{
    static const char *const cls[] = { "FM", "NFM", "DR", "DV", "LSB", "USB", "CW", "AM", "WFM" };
    static const char *const rxm[] = { 0, "DMR", "YSF", "NXDN", "M17", 0, 0, "P25" };
    uint32_t m = ui_rx_mode(b), c = BAND_CLASS(b);
    *digital = 0;
    if (m < 8 && rxm[m]) { *digital = 1; return rxm[m]; }
    return c < 9 ? cls[c] : "?";
}

void skin_poke(void);
static int freq_like(const char *t) { return t[0] >= '0' && t[0] <= '9'; }

static void band_state(sk_band_t *o, uint32_t b, int top)
{
    static const char *const pw[] = { "H", "M", "L", "EL" };
    static const char *const tone[] = { "T", "CT", "DCS", "D/O", "T/D", "D/C", "T/C" };
    static const char *const sm[] = { "", "S1", "S3", "S5", "S7", "S9", "+10", "+20", "+40", "+60" };
    const char *m, *nm = stock_name(b);
    char t[12], *p;
    int scan = is_scan(nm);
    uint16_t smv = SMETER(b);
    int i, dig, lvl = ((smv >> 1) & 3u) == 1u ? smv >> 8 : 0;   /* state 1 = meter drawn (c0076678), 0 = erased */
    uint32_t ch = MEM_CH(b), mem = VM_STATE(b) == 1 && ch < MEM_COUNT;

    if (!scan && (nm_vm[b] != VM_STATE(b) || (VM_STATE(b) == 1 && nm_ch[b] != MEM_CH(b))))
        nm = "";                             /* stale: posted for another channel or mode (stock does not redraw the name
                                                line in VFO, the last channel's name stayed); ui.c's VFO target label and
                                                a scan's kind are kept */
    if (!scan && VM_STATE(b) != 1 && starts(nm, "Program No."))
        nm = "";                             /* stock's label in VFO when the frequency lies in a program-scan range
                                                ("Program No.0"); not a scan: shown as VFO */
    p = put_s(o->label, b ? "B" : "A");
    /* stock's frequency text (TX frequency while transmitting, direct entry), else the channel record */
    if (freq_like(skin_wtxt[b ? 3 : 0][0])) copy(o->freq, skin_wtxt[b ? 3 : 0][0], sizeof o->freq);
    else freq_txt(o->freq, BAND_FREQ(b));
    m = mode_txt(b, &dig);
    if (top) {
        p = put_s(p, "  \xb7  ");
        if (*nm) { int k; for (k = 0; nm[k] && k < 24; k++) *p++ = nm[k]; *p = 0; }
        else if (mem && MEM_NAME(ch)[0]) put_n(p, MEM_NAME(ch), 16);
        else put_s(p, mem ? "MEMORY" : "VFO");
        if (scan) add_pill(o, "SCAN", SK_ORANGE, SK_BG);
        if (mem) { p = put_s(t, "CH "); put_u(p, ch, 3); add_pill(o, t, SK_BLUE, SK_TXT); }
        add_pill(o, m, dig ? SK_TEAL : SK_GREEN, dig ? SK_BG : SK_TXT);
        for (i = 0; i < 4; i++) if (icon_on(b, 3 + i)) { add_pill(o, pw[i], SK_ORANGE, SK_TXT); break; }
        if (icon_on(b, 29) || icon_on(b, 30)) {
            uint32_t s = BAND_SHIFT(b);
            p = put_s(t, icon_on(b, 29) ? "+" : "-");
            if (s >= 1000000u) {                        /* 5M, 1.6M, 6.29M, 7.6125M */
                uint32_t f = s % 1000000u; int d = 6;
                p = put_u(p, s / 1000000u, 1);
                if (f) {
                    while (f % 10u == 0) { f /= 10u; d--; }
                    *p++ = '.'; p = put_u(p, f, d);
                }
                put_s(p, "M");
            } else { p = put_u(p, s / 1000u, 1); put_s(p, "k"); }
            add_pill(o, t, SK_CARD_HI, SK_TXT);
        }
        for (i = 0; i < 7; i++) if (icon_on(b, 17 + i)) { add_pill(o, tone[i], SK_PURPLE, SK_TXT); break; }
        if (icon_on(b, 42)) add_pill(o, "CCS", SK_PURPLE, SK_TXT);
        if (icon_on(b, 43)) add_pill(o, "DCS", SK_PURPLE, SK_TXT);
        if (icon_on(b, 35)) add_pill(o, "ATT", SK_CARD_HI, SK_TXT);
        if (icon_on(b, 33)) add_pill(o, "REV", SK_CARD_HI, SK_TXT);
        if (icon_on(b, 49) || icon_on(b, 50)) add_pill(o, "APRS", SK_CARD_HI, SK_TXT);
        if (icon_on(b, 51) || icon_on(b, 52)) add_pill(o, "NAVITRA", SK_CARD_HI, SK_TXT);
        if (icon_on(b, 53) || icon_on(b, 54)) add_pill(o, "KISS", SK_CARD_HI, SK_TXT);
        if (icon_on(b, 37)) add_pill(o, "BCON", SK_CARD_HI, SK_TXT);
        if (icon_on(b, 44)) add_pill(o, "DATA", SK_CARD_HI, SK_TXT);
    } else {
        if (*nm) copy(o->name, nm, sizeof o->name);
        else if (mem && MEM_NAME(ch)[0]) put_n(o->name, MEM_NAME(ch), 16);
        copy(o->tag, scan ? "SCAN" : m, sizeof o->tag);
        copy(o->tag2, icon_on(b, 49) || icon_on(b, 50) ? "APRS" : icon_on(b, 51) || icon_on(b, 52) ? "NAVITRA" :
                      icon_on(b, 53) || icon_on(b, 54) ? "KISS" : "", sizeof o->tag2);
    }
    if (lvl > 9) lvl = 9;
    o->meter = (uint8_t)((lvl * 13 + 8) / 9);
    copy(o->meter_txt, sm[lvl], sizeof o->meter_txt);
    o->state = skin_tx_band == (int)b ? SK_TX : lvl ? SK_RX : SK_IDLE;
    if (o->state == SK_TX) copy(o->meter_txt, "TX", sizeof o->meter_txt);
    if (skin_dv_live[b] && o->state == SK_IDLE) o->state = SK_RX;
    if (skin_dv_live[b] && dv[b].my[0] && !(sk_call.live && sk_call.band == b)) {
        if (top) {
            copy(o->call, dv[b].my, sizeof o->call);
            p = put_s(o->label, b ? "B" : "A"); p = put_s(p, "  \xb7  D-STAR");
            if (dv[b].ur[0]) { p = put_s(p, "  \xb7  UR "); put_s(p, dv[b].ur); }
            copy(o->sub, dv[b].msg, sizeof o->sub);
        } else copy(o->name, dv[b].my, sizeof o->name);
    }
    if (sk_call.live && sk_call.band == b) {
        if (o->state == SK_IDLE) o->state = SK_RX;
        if (top) {
            copy(o->call, sk_call.call, sizeof o->call);
            p = put_s(o->label, b ? "B" : "A"); p = put_s(p, "  \xb7  "); p = put_s(p, kind_txt[sk_call.kind % 6u]);
            if (sk_call.dst[0]) { p = put_s(p, "  \xb7  "); put_s(p, sk_call.dst); }
            copy(o->sub, sk_call.sub, sizeof o->sub);
        } else {
            p = put_s(o->name, sk_call.call);
            if (sk_call.dst[0]) { *p++ = ' '; put_s(p, sk_call.dst); }
        }
    }
}


static void gather(sk_state_t *s)
{
    uint8_t t[16];
    uint32_t sel = DISP_SEL & 1u;
    int bi = BATT_ICON;
    zero(s, sizeof *s);
    if (CALL_POP < 2) pop_t[0] = 0;              /* the call pop-up closed: the next one takes its own time */
    if (RTC_GET(t) == 0 && t[3] < 24 && t[4] < 60) {
        put_hm(s->clock, t[3], t[4]);
    }
    /* stock battery image slot (status table 0xC0132C64): 18 full .. 29 empty, 30..33 charging */
    if (bi >= 18 && bi <= 29) s->batt = (uint8_t)((29 - bi) * 100 / 11);
    else if (bi >= 30 && bi <= 33) { s->batt = (uint8_t)((33 - bi) * 100 / 3); s->chg = 1; }
    else s->batt = 0xFF;
    s->gps = (uint8_t)icon_st(STAT_ICON(5));                     /* 1 fix, 2 blinking: searching */
    s->lock = (uint8_t)stat_on(13);
    s->mail = (uint8_t)stat_on(0);
    s->bt = (uint8_t)(stat_on(8) || stat_on(9));
    s->sd = (uint8_t)(stat_on(10) || stat_on(11));
    band_state(&s->top, sel, 1);
    if (SINGLE_FLAG) {
        char *p;
        s->low_kind = SK_RECENT;
        put_s(s->low.label, "RECENT");
        if (sk_call.call[0]) {
            p = put_s(s->low.name, sk_call.call); p = put_s(p, "  "); p = put_s(p, kind_txt[sk_call.kind % 6u]);
            if (!sk_call.live && sk_call.kind != 5u) {   /* a call's length (a page has none) */
                p = put_s(p, "  "); p = put_u(p, sk_call.secs / 60u, 1); *p++ = ':'; put_u(p, sk_call.secs % 60u, 2);
            }
            put_hm(s->low.freq, sk_call.hh, sk_call.mm);
        } else put_s(s->low.name, "No calls yet");
    } else band_state(&s->low, sel ^ 1u, 0);
    if (sk_call.live && sk_call.band == sel && sk_call.dst[0]) {
        char *p = put_s(s->foot, kind_txt[sk_call.kind % 6u]); p = put_s(p, "  \xb7  "); put_s(p, sk_call.dst);
    } else if (BAND_CLASS(sel) == 2 || BAND_CLASS(sel) == 3) {
        /* D-STAR routing as stock shows it: UR (widget idx 5) and RPT (idx 6) of the active side */
        const char *ur = skin_wtxt[sel ? 12 : 8][0], *rp = skin_wtxt[sel ? 13 : 9][0];
        char *p = s->foot, lb[40];
        int i;
        while (*ur == ' ') ur++;
        while (*rp == ' ') rp++;
        if (ui_ur_label(sel, lb)) { for (i = 0; lb[i] && i < 20; i++) *p++ = lb[i]; *p = 0; }   /* our mode's target
                                                  ("YSF ALL") for the UR it is made from */
        else if (*ur) { p = put_s(p, "UR "); for (i = 0; ur[i] && i < 8; i++) *p++ = ur[i]; *p = 0; }
        if (*rp) { if (p != s->foot) p = put_s(p, "    "); p = put_s(p, "RPT "); for (i = 0; rp[i] && i < 9; i++) *p++ = rp[i]; *p = 0; }
    }
}

/* ---- frame ---- */
/* what we draw now: 0 nothing (stock), 1 the main screen, 2 a menu screen */
static int screen(void)
{
    uint32_t m = DISP_MODE;
    if (!skin_on || UI_SET(1) == 1 || TASK_ID() != 6 || (m < 32 && (skin_block >> m & 1u))) return 0;
    if (m == 0) return DISP_OVERLAY ? 0 : CALL_POP >= 2 ? 2 : 1;   /* the call pop-up: our card (menu_build) */
    if (mc.hold) {                             /* stock is redrawing a menu screen: wait for all of it (a refresh
                                                  in between showed its half-drawn screen for a moment) */
        if (TICK - mc.hold_t < HOLD_MAX) return 3;
        mc.hold = 0; skin_mhold_to++;
        if (!menu_up(m)) to_stock(m);
    }
    return menu_up(m) ? 2 : 0;                 /* menus set 0xC235E2FE too */
}

/* image descriptor as the stock flush helpers build it (c0075b6c): +4 image, +12 stride, +14 height,
   +16/+18 source x/y of the rectangle (the LCD rect is the destination) */
static struct { uint32_t z0, img, z1; uint16_t stride, height, sx, sy; uint8_t b[4]; } desc =
    { 0, FB_ADDR, 0, SK_W, SK_H, 0, 0, { 0, 0, 0, 0 } };

/* the framebuffer's rows y0..y1 to the LCD */
static void blit_fb(int y0, int y1)
{
    struct { uint16_t x, y, w, h; } rect;
    desc.sx = 0; desc.sy = (uint16_t)y0;
    rect.x = 0; rect.y = (uint16_t)y0; rect.w = SK_W; rect.h = (uint16_t)(y1 - y0 + 1);
    in_own = 1;
    RECT_BLIT(&desc, &rect);
    in_own = 0;
    skin_blits++; skin_rows += (uint32_t)rect.h;
}

/* a held redraw ended on a screen we do not draw: stock's whole frame (it drew all of it into FB) */
static void flush_stock(void)
{
    mc.flush = 0;
    skin_mflush++;
    blit_fb(0, SK_H - 1);
    lcd_ours = 0; fb_dirty = 0;
}

#ifdef ENC_LOG
static void enc_mark(int kind);
static void frame_body(void);
static void frame(void) { enc_mark(5); frame_body(); enc_mark(6); }
static void frame_body(void)
#else
static void frame(void)
#endif
{
    uint16_t *nb = buf[cur], *ob = buf[cur ^ 1];
    const uint32_t *a, *b;
    int y, y0 = -1, y1 = -1, i, sc = screen();
    skin_gathers++;
    if (sc == 1) {
        gather(&st);
        if (lcd_ours && last_sc == 1) {        /* nothing we show changed: no render (the S-meter, icons, ... are
                                                  posted many times a second, a scan step several times) */
            const uint8_t *p = (const uint8_t *)&st, *q = (const uint8_t *)&last_st;
            for (i = 0; i < (int)sizeof st && p[i] == q[i]; i++) ;
            if (i == (int)sizeof st) goto same;
        }
        last_st = st;
        sk_render(nb, &st);
    } else {
        menu_build(&mn);
        if (lcd_ours && last_sc == 2) {
            const uint8_t *p = (const uint8_t *)&mn, *q = (const uint8_t *)&last_mn;
            for (i = 0; i < (int)sizeof mn && p[i] == q[i]; i++) ;
            if (i == (int)sizeof mn) goto same;
        }
        last_mn = mn;
        sk_menu_render(nb, &mn);
    }
    last_sc = sc;
    skin_frames++;
    a = (const uint32_t *)nb; b = (const uint32_t *)ob;
    if (!lcd_ours) { y0 = 0; y1 = SK_H - 1; }
    else for (y = 0; y < SK_H; y++, a += SK_W / 2, b += SK_W / 2) {
        for (i = 0; i < SK_W / 2 && a[i] == b[i]; i++) ;
        if (i < SK_W / 2) { if (y0 < 0) y0 = y; y1 = y; }
    }
    {   /* the whole frame, also when nothing changed: stock drawing since the last frame is overwritten, so the
           framebuffer (and a screenshot of it) matches the LCD */
        uint32_t *d = (uint32_t *)FB;
        const uint32_t *sp = (const uint32_t *)nb;
        for (i = 0; i < SK_W * SK_H / 2; i++) d[i] = sp[i];
        fb_dirty = 0;
    }
    mc.flush = 0;
    if (y0 < 0) { cur ^= 1; return; }
    blit_fb(y0, y1);
    lcd_ours = 1;
    cur ^= 1;
    return;
same:                                          /* no render: put our last frame back where stock drew into the
                                                  framebuffer (its blits were swallowed), so screenshots match */
    if (fb_dirty) {
        uint32_t *d = (uint32_t *)FB;
        const uint32_t *sp = (const uint32_t *)buf[cur ^ 1];
        for (i = 0; i < SK_W * SK_H / 2; i++) d[i] = sp[i];
        fb_dirty = 0;
    }
}

static void queue_refresh(void);

struct skin_ovl { uint32_t id, img; uint16_t ref, x, y, w, h; } skin_ovl[32];   /* debug: stock blits under a
                                                  main-screen overlay */
uint32_t skin_ovl_n;

/* c007907e's post of a rect blit (msg: +12 image descriptor, +16 image address, +36 rect) */
void skin_post(uint8_t *msg, int len)
{
    if (!in_own) {
        uint32_t img = *(uint32_t *)(msg + 16);
        if (screen() && (img == FB_ADDR || !skin_pass_other)) {
            if (img != FB_ADDR) {              /* stock main-screen part drawn from another buffer (the black box
                                                  over the lower card during a scan) */
                struct skin_olog *l = &skin_olog[skin_other++ & 15u];
                const uint16_t *r = (const uint16_t *)(msg + 36);
                l->img = img; l->x = r[0]; l->y = r[1]; l->w = r[2]; l->h = r[3];
            }
            if (img == FB_ADDR) fb_dirty = 1;
            if (!in_refresh) queue_refresh();  /* outside a refresh (blink, clock): one refresh behind it */
            return;                            /* in a refresh: skin_refresh draws once at its end */
        }
        if (DISP_MODE == 0 && DISP_OVERLAY) {  /* a main-screen overlay (APRS banner, lock message) stays stock */
            const uint16_t *r = (const uint16_t *)(msg + 36);
            struct skin_ovl *l = &skin_ovl[skin_ovl_n++ & 31u];
            l->id = cur_id; l->img = img; l->ref = (uint16_t)in_refresh; l->x = r[0]; l->y = r[1]; l->w = r[2]; l->h = r[3];
            if (img == FB_ADDR && r[0] == 4 && r[2] == 146 && r[3] == 12 && skin_on && UI_SET(1) != 1 && TASK_ID() == 6) {
                uint16_t *d = (uint16_t *)FB;  /* but not stock's S-meter row of a band (the data band during a
                                                  repeated APRS message: a black bar, then "5 7 9" over our card):
                                                  our last frame back in its place, so screenshots match the LCD */
                const uint16_t *sp = buf[cur ^ 1];
                int y, x;
                if (lcd_ours)
                    for (y = r[1]; y < r[1] + r[3] && y < SK_H; y++)
                        for (x = r[0]; x < r[0] + r[2] && x < SK_W; x++) d[y * SK_W + x] = sp[y * SK_W + x];
                return;
            }
        }
        if (mc.flush && TASK_ID() == 6) { flush_stock(); return; }   /* its rect is in the whole frame */
        if (mc.session) {
            const uint16_t *r = (const uint16_t *)(msg + 36);
            uint32_t k = skin_mpass++ & 7u;
            skin_mpass_id[k] = cur_id | (uint32_t)DISP_MODE << 24;
            skin_mpass_r[k][0] = r[0]; skin_mpass_r[k][1] = r[1]; skin_mpass_r[k][2] = r[2]; skin_mpass_r[k][3] = r[3];
        }
        lcd_ours = 0;                          /* the LCD now shows stock pixels */
    }
    MSG_POST(msg, len);
}

/* display msg 0x600021 (refresh): stock flushes its dirty regions (swallowed above), then our frame */
uint32_t skin_refresh(uint8_t *msg)
{
    uint32_t r;
    int sc, ours = queued;            /* our queued refresh pending: this is it (posted before any held redraw) */
    queued = 0;
    in_refresh = 1;
    r = REFRESH_STOCK(msg);
    in_refresh = 0;
    if (mc.hold && !ours && TASK_ID() == 6) {  /* stock's own refresh: its redraw is done (screens without soft keys,
                                                  "Detecting..." of Device Search, end here) */
        mc.hold = 0;
        if (!menu_up(DISP_MODE)) to_stock(DISP_MODE);
    }
    sc = screen();
    if (sc == 1 || sc == 2) frame();
    else if (sc == 0 && mc.flush && TASK_ID() == 6) flush_stock();
    return r;
}

/* display task, every group-6 message: after a state change (icons, S-meter, widgets...) queue one refresh behind
   it in our own mailbox, as c007833e posts from other tasks; the queued refreshes of a burst collapse into one */
static void queue_refresh(void)
{
    uint8_t *b = 0;
    if (queued || mc.hold) return;    /* in a held redraw: no frame to draw; the next refresh is then stock's */
    MB_CHECK(MB_ALLOC(POOL_OF(6), 12, (void **)&b));
    if (!b || b == (uint8_t *)-1) return;
    *(uint16_t *)b = 6; *(uint16_t *)(b + 2) = 6; *(uint32_t *)(b + 4) = 0x600021u;
    *(uint16_t *)(b + 8) = 0; *(uint16_t *)(b + 10) = 0;
    MB_CHECK(MB_SEND(6, b));
    queued = 1;
}

/* debug: every display message off the main screen (menus, lists) - mode byte and the first 48 bytes */
struct skin_dlog { uint32_t mode; uint8_t m[48]; } skin_dlog[64];
uint32_t skin_dlog_n, skin_dlog_on;   /* poke 1 to log */
/* debug: the menu list messages (0x600101 item list, 0x600191 one-line list) with the texts their pointers name:
   the texts live on the sender's stack, valid only while the message is handled */
struct skin_llog { uint32_t id, mode; uint8_t m[64]; uint32_t p[6]; char s[6][80]; } skin_llog[4];
uint32_t skin_llog_n;

void skin_dispatch(uint8_t *msg)
{
    if (skin_dlog_on && DISP_MODE != 0 && *(uint32_t *)(msg + 4) != 0x600021u) {
        struct skin_dlog *l = &skin_dlog[skin_dlog_n++ & 63u];
        int i;
        l->mode = *(volatile const uint32_t *)0xC235E2FCu;
        for (i = 0; i < 48; i++) l->m[i] = msg[i];
    }
    if (skin_dlog_on && (*(uint32_t *)(msg + 4) == 0x600101u || *(uint32_t *)(msg + 4) == 0x600191u ||
                        *(uint32_t *)(msg + 4) == 0x600281u || *(uint32_t *)(msg + 4) == 0x600241u)) {
        struct skin_llog *l = &skin_llog[skin_llog_n++ & 3u];
        int i, k, n = 0;
        l->id = *(uint32_t *)(msg + 4);
        l->mode = *(volatile const uint32_t *)0xC235E2FCu;
        for (i = 0; i < 64; i++) l->m[i] = msg[i];
        for (i = 0; i < 6; i++) l->p[i] = 0;
        for (i = 12; i + 4 <= 64 && n < 6; i += 4) {
            uint32_t a = (uint32_t)msg[i] | (uint32_t)msg[i + 1] << 8 | (uint32_t)msg[i + 2] << 16 | (uint32_t)msg[i + 3] << 24;
            if ((a >> 24) != 0xC2u) continue;
            l->p[n] = a;
            for (k = 0; k < 80; k++) l->s[n][k] = ((const char *)a)[k];
            n++;
        }
    }
    menu_pre(DISP_MODE);
    cur_id = *(uint32_t *)(msg + 4);
    if (mc.session && DISP_MODE != 0 && (cur_id == 0x600031u || cur_id == 0x600151u)) {   /* a redraw starts (0x600031:
                                                  the clear before a menu screen changes) */
        mc.hold = 1; mc.hold_t = TICK;
    }
    DISP_DISPATCH(msg);
    if (cur_id == 0x6000e1u && DISP_MODE == 0) { pop_key[0] = *(uint16_t *)(msg + 12); pop_key[1] = *(uint16_t *)(msg + 14); }
    menu_post(msg, DISP_MODE);
    if (*(uint32_t *)(msg + 4) != 0x600021u && (screen() || mc.flush)) queue_refresh();
}

/* UI task, D-STAR RX events (dualdv.c): 0 start, 1 ED0102 (pl: [1] subtype, [2] MY, [10] suffix, [0x1e] UR,
   [0x26] message), 3 end */
void skin_dstar(int band, int ev, const volatile uint8_t *pl)
{
    if (band < 0 || band > 1) return;
    if (ev == 0) { skin_dv_live[band] = 1; dv[band].my[0] = dv[band].ur[0] = dv[band].msg[0] = 0; }
    else if (ev == 3) skin_dv_live[band] = 0;
    else if (ev == 1 && pl) {
        uint8_t k = pl[1];
        skin_dv_live[band] = 1;
        if (k == 1 || k == 8) {
            char *p = put_n(dv[band].my, pl + 2, 8);
            if (pl[10] > ' ') { *p++ = '/'; put_n(p, pl + 10, 4); }
            put_n(dv[band].ur, pl + 0x1e, 8);
        } else if (k == 2) put_n(dv[band].msg, pl + 0x26, 20);
    }
    skin_poke();
}

/* any task: ask the display task for a frame (state changed) */
void skin_poke(void) { if (skin_on) DISP_REFRESH(); }

#ifdef ENC_LOG
/* debug (make ENCLOG=1): the dial's events in its task (Km, 0x16) and our frames, with the time, for the channel
   skips. Stock: the phase A edge interrupt posts 0xc02b02 {+12 A level}; Km reads phase B then (c00319c0), counts
   0xC235E304 up (B != A) or down, arms the next A edge; timer 0x1b posts the count (c0031a4a) */
#define ENC_STOCK   ((void (*)(uint8_t *))0xc0031a41u)
#define ENC_FLUSH   ((void (*)(uint8_t *))0xc0031a4bu)
#define ENC_WAKE    ((void (*)(void))0xc0031a05u)
#define ENC_SLEEP   ((void (*)(void))0xc0031a2du)
#define PIN_IN      ((int (*)(int))0xc00679b3u)
#define ENC_CNT     (*(volatile uint8_t *)0xC235E304u)
/* kind: 1 A edge, 2 count posted, 3 wake, 4 sleep, 5 frame start, 6 frame end */
struct enc_rec { uint32_t t; uint8_t kind, a0, a, b, c0, c1, task, busy; } enc_log[256];
volatile uint32_t enc_n;
static volatile uint8_t enc_busy;
static struct enc_rec *enc_rec(int kind)
{
    struct enc_rec *r = &enc_log[enc_n++ & 255u];
    r->t = TICK; r->kind = (uint8_t)kind; r->task = (uint8_t)TASK_ID(); r->busy = enc_busy;
    r->a0 = r->a = r->b = 0; r->c0 = r->c1 = ENC_CNT;
    return r;
}
static void enc_mark(int kind)   /* a frame: the channel of the band on top (a0 low, a high byte) */
{
    struct enc_rec *r;
    uint16_t ch = MEM_CH(DISP_SEL & 1u);
    enc_busy = kind == 5;
    r = enc_rec(kind);
    r->a0 = (uint8_t)ch; r->a = (uint8_t)(ch >> 8);
}
void enc_edge(uint8_t *msg)
{
    struct enc_rec *r = enc_rec(1);
    r->a0 = msg[12]; r->a = (uint8_t)PIN_IN(0x26); r->b = (uint8_t)PIN_IN(0x25);
    ENC_STOCK(msg);
    r->c1 = ENC_CNT;
}
void enc_flush(uint8_t *msg)
{
    struct enc_rec *r = enc_rec(2);
    uint16_t ch = MEM_CH(DISP_SEL & 1u);
    ENC_FLUSH(msg); r->c1 = ENC_CNT;
    r->a0 = (uint8_t)ch; r->a = (uint8_t)(ch >> 8);
}
void enc_wake(void) { struct enc_rec *r = enc_rec(3); ENC_WAKE(); r->c1 = ENC_CNT; }
void enc_sleep(void) { struct enc_rec *r = enc_rec(4); ENC_SLEEP(); r->c1 = ENC_CNT; }
#endif
