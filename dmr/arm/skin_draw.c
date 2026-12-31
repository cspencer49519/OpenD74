/* OpenD74 main screen renderer: draws an sk_state_t into a 240x180 RGB565 buffer (top-down rows, stride 240).
 * Dark cards with rounded corners, Inter text with 4-bit coverage, coloured pills, a segmented meter.
 * No radio dependencies (also built on the host by tools/skin_sim.c). */
#include "skin.h"
#include "skin_font.h"

static uint16_t *fb;

static inline uint16_t blend(uint16_t d, uint16_t s, unsigned a32)    /* a32: 0..32 */
{
    uint32_t dd = (d | ((uint32_t)d << 16)) & 0x07E0F81Fu;
    uint32_t ss = (s | ((uint32_t)s << 16)) & 0x07E0F81Fu;
    dd = (dd + (((ss - dd) * a32) >> 5)) & 0x07E0F81Fu;
    return (uint16_t)(dd | (dd >> 16));
}

static void px(int x, int y, uint16_t c, unsigned a32)
{
    uint16_t *p;
    if ((unsigned)x >= SK_W || (unsigned)y >= SK_H || !a32) return;
    p = fb + y * SK_W + x;
    *p = a32 >= 32 ? c : blend(*p, c, a32);
}

static void fill(int x0, int y0, int x1, int y1, uint16_t c)          /* inclusive */
{
    int x, y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SK_W) x1 = SK_W - 1;
    if (y1 >= SK_H) y1 = SK_H - 1;
    for (y = y0; y <= y1; y++) {
        uint16_t *p = fb + y * SK_W;
        for (x = x0; x <= x1; x++) p[x] = c;
    }
}

/* coverage (0..16) of pixel (x, y) by the disc of radius r centred on the pixel corner (cx, cy): 4x4 samples */
static unsigned disc(int x, int y, int cx, int cy, int r)
{
    int i, j, n = 0, r2 = 64 * r * r;
    for (j = 0; j < 4; j++) {
        int dy = 8 * y + 2 * j + 1 - 8 * cy;
        for (i = 0; i < 4; i++) {
            int dx = 8 * x + 2 * i + 1 - 8 * cx;
            if (dx * dx + dy * dy <= r2) n++;
        }
    }
    return (unsigned)n;
}

/* filled rectangle (inclusive) with anti-aliased corners of radius r */
static void rrect(int x0, int y0, int x1, int y1, int r, uint16_t c)
{
    int x, y;
    if (2 * r > x1 - x0 + 1) r = (x1 - x0 + 1) / 2;
    if (2 * r > y1 - y0 + 1) r = (y1 - y0 + 1) / 2;
    for (y = y0; y <= y1; y++) {
        int cy = y < y0 + r ? y0 + r : y > y1 - r ? y1 + 1 - r : -1;
        if (cy < 0) { fill(x0, y, x1, y, c); continue; }
        for (x = x0; x < x0 + r; x++) px(x, y, c, 2 * disc(x, y, x0 + r, cy, r));
        fill(x0 + r, y, x1 - r, y, c);
        for (x = x1 - r + 1; x <= x1; x++) px(x, y, c, 2 * disc(x, y, x1 + 1 - r, cy, r));
    }
}

static const sk_glyph_t *glyph(const sk_font_t *f, char ch)
{
    unsigned c = (uint8_t)ch;
    if (c < f->first || c > f->last) c = '?';
    return &f->g[c - f->first];
}

static int text_w(const sk_font_t *f, const char *s)
{
    int w = 0;
    for (; *s; s++) w += glyph(f, *s)->adv;
    return w;
}

/* text with its top of ascent at y (as Pillow's anchor "la"); stops at x_max; returns the width drawn */
static int text(const sk_font_t *f, int x, int y, const char *s, uint16_t c, int x_max)
{
    int x0 = x, base = y + f->ascent;
    for (; *s; s++) {
        const sk_glyph_t *g = glyph(f, *s);
        const uint8_t *b = f->bits + g->off;
        int i, n = g->w * g->h, gx = x + g->x, gy = base + g->y;
        if (x + g->adv > x_max) break;
        for (i = 0; i < n; i++) {
            unsigned v = (b[i >> 1] >> ((i & 1) ? 0 : 4)) & 15u;
            if (v) px(gx + i % g->w, gy + i / g->w, c, v * 32u / 15u);
        }
        x += g->adv;
    }
    return x - x0;
}

static int text_r(const sk_font_t *f, int xr, int y, const char *s, uint16_t c)     /* right-aligned at xr */
{
    int w = text_w(f, s);
    text(f, xr - w, y, s, c, SK_W);
    return w;
}

static void icon(const sk_icon_t *ic, int x, int y, uint16_t c)
{
    int i, n = ic->w * ic->h;
    for (i = 0; i < n; i++) {
        unsigned v = (ic->bits[i >> 1] >> ((i & 1) ? 0 : 4)) & 15u;
        if (v) px(x + i % ic->w, y + i / ic->w, c, v * 32u / 15u);
    }
}

static int pill(int x, int y, const sk_pill_t *p)
{
    const sk_font_t *f = &font_s11;
    int h = 16, w = text_w(f, p->t) + 12;
    rrect(x, y, x + w - 1, y + h - 1, h / 2, p->bg);
    text(f, x + 6, y + h / 2 - (f->ascent + f->descent) / 2, p->t, p->fg, SK_W);
    return x + w + 4;
}

static void meter(int x, int y, int lit, int tx)
{
    int i;
    for (i = 0; i < 13; i++) {
        uint16_t c = i >= lit ? SK_FAINT : tx ? SK_RED : i < 9 ? SK_GREEN : SK_ORANGE;
        rrect(x + i * 11, y, x + i * 11 + 8, y + 7, 2, c);
    }
}

static void status(const sk_state_t *s)
{
    int x = 234;
    if (s->clock[0]) text(&font_s13, 6, 2, s->clock, SK_TXT, 120);
    if (s->batt != 0xFF) {                    /* battery as a percentage: green while charging, red when low */
        char t[6], *p = t;
        unsigned v = s->batt > 100 ? 100 : s->batt;
        if (v >= 100) *p++ = '1';
        if (v >= 10) *p++ = (char)('0' + (v / 10) % 10);
        *p++ = (char)('0' + v % 10); *p++ = '%'; *p = 0;
        x = 234 - text_r(&font_s13, 234, 2, t, s->chg ? SK_GREEN : v <= 15 ? SK_RED : SK_TXT) - 8;
    }
    if (s->sd) { icon(&icon_sd, x - 12, 3, SK_DIM); x -= 18; }
    if (s->bt) { icon(&icon_bt, x - 9, 3, SK_BLUE); x -= 14; }
    if (s->gps) { icon(&icon_gps, x - 12, 3, s->gps == 1 ? SK_GREEN : SK_FAINT); x -= 18; }
    if (s->lock) { icon(&icon_lock, x - 11, 3, SK_ORANGE); x -= 17; }
    if (s->mail) icon(&icon_mail, x - 14, 3, SK_TEAL);
}

static void top_card(const sk_band_t *b)
{
    const int y0 = 20, y1 = y0 + 101;
    int i, x;
    rrect(3, y0, 236, y1, 10, b->state == SK_TX ? SK_RED : SK_CARD);
    if (b->state == SK_TX) rrect(5, y0 + 2, 234, y1 - 2, 8, SK_CARD);
    text(&font_s11, 12, y0 + 6, b->label, SK_DIM, 200);
    if (b->state != SK_IDLE) {
        uint16_t c = b->state == SK_TX ? SK_RED : SK_GREEN;
        rrect(222, y0 + 8, 229, y0 + 15, 4, c);
        text_r(&font_s11, 217, y0 + 6, b->state == SK_TX ? "TX" : "RX", c);
    }
    if (b->call[0]) {
        if (text_w(&font_call, b->call) <= 219) text(&font_call, 11, y0 + 17, b->call, SK_TXT, 230);
        else text(&font_mid, 12, y0 + 23, b->call, SK_TXT, 230);   /* a long one (8-character call + suffix) */
        x = text_r(&font_m12, 228, y0 + 47, b->freq, SK_DIM);
        text(&font_m12, 12, y0 + 47, b->sub, SK_TEAL, 228 - x - 6);
    } else {
        int w = text(&font_big, 9, y0 + 15, b->freq, SK_TXT, 230);
        if (w && 12 + w + text_w(&font_m11, "MHz") <= 230) text(&font_m11, 12 + w, y0 + 38, "MHz", SK_DIM, 236);
    }
    for (i = 0, x = 10; i < b->npill && i < SK_PILLS; i++)
        if (x + text_w(&font_s11, b->pill[i].t) + 12 <= 230) x = pill(x, y0 + 64, &b->pill[i]);
    meter(11, y0 + 86, b->meter, b->state == SK_TX);
    text_r(&font_s11, 228, y0 + 84, b->meter_txt, b->state == SK_TX ? SK_RED : SK_DIM);
}

static void low_card(const sk_band_t *b, int kind)
{
    const int y0 = 124;
    rrect(3, y0, 236, y0 + 37, 10, b->state == SK_TX ? SK_RED : SK_CARD);
    if (b->state == SK_TX) rrect(5, y0 + 2, 234, y0 + 35, 8, SK_CARD);
    if (kind == SK_RECENT) {
        int w;
        text(&font_s10, 12, y0 + 4, b->label, SK_DIM, 228);
        w = b->freq[0] ? text_r(&font_m12, 228, y0 + 18, b->freq, SK_DIM) : 0;
        text(&font_m13, 12, y0 + 18, b->name, SK_TXT, 228 - w - 6);
        return;
    }
    {
        int w, xr = 228;
        text(&font_s11, 12, y0 + 4, b->label, SK_DIM, 200);
        if (b->state != SK_IDLE) rrect(222, y0 + 4, 228, y0 + 10, 3, b->state == SK_TX ? SK_RED : SK_GREEN);
        const char *tg[2] = { b->tag, b->tag2 };
        int k;
        for (k = 0; k < 2; k++) if (tg[k][0]) {
            sk_pill_t p;
            int i, pw = text_w(&font_s11, tg[k]) + 12;
            for (i = 0; i < 9 && tg[k][i]; i++) p.t[i] = tg[k][i];
            p.t[i] = 0;
            p.bg = SK_CARD_HI; p.fg = SK_TXT;
            pill(xr - pw, y0 + 13, &p);
            xr -= pw + 6;
        }
        w = text(&font_mid, 12, y0 + 17, b->freq, SK_TXT, xr);
        text(&font_m13, 12 + w + 8, y0 + 21, b->name, SK_DIM, xr);
    }
}

void sk_render(uint16_t *buf, const sk_state_t *s)
{
    fb = buf;
    fill(0, 0, SK_W - 1, SK_H - 1, SK_BG);
    status(s);
    top_card(&s->top);
    low_card(&s->low, s->low_kind);
    if (s->foot[0]) {
        const sk_font_t *f = &font_m11;
        int w = text_w(f, s->foot);
        text(f, (SK_W - w) / 2, 172 - (f->ascent + f->descent) / 2, s->foot, SK_DIM, SK_W);
    }
}

/* ---------------------------------------------------------------- menus */
static const struct { const sk_icon_t *ic; const char *name; uint16_t c; } groups[9] = {
    { &icon_g_txrx, "TX/RX", SK_BLUE },     { &icon_g_mem, "Memory", SK_INDIGO }, { &icon_g_audio, "Audio", SK_PINK },
    { &icon_g_gps, "GPS", SK_GREEN },       { &icon_g_aprs, "APRS", SK_ORANGE },  { &icon_g_dig, "Digital", SK_PURPLE },
    { &icon_g_fm, "FM Radio", SK_RED },     { &icon_g_sd, "SD Card", SK_TEAL },   { &icon_g_cfg, "Settings", SK_GREY },
};

/* text clipped at x_max with "..." when it does not fit */
static void text_e(const sk_font_t *f, int x, int y, const char *s, uint16_t c, int x_max)
{
    char t[52];
    int n, dots = text_w(f, "...");
    if (x + text_w(f, s) <= x_max) { text(f, x, y, s, c, x_max); return; }
    for (n = 0; s[n] && n < (int)sizeof t - 4; n++) t[n] = s[n];
    for (; n > 0; n--) {
        t[n] = 0;
        if (x + text_w(f, t) + dots <= x_max) break;
    }
    while (n > 0 && t[n - 1] == ' ') n--;
    t[n] = '.'; t[n + 1] = '.'; t[n + 2] = '.'; t[n + 3] = 0;
    text(f, x, y, t, c, SK_W);
}

static const struct { const sk_icon_t *ic; const char *name; uint16_t c; } dfm[9] = {   /* Digital Function Menu */
    { &icon_d_dest, "Destination", SK_BLUE },  { &icon_d_route, "Route", SK_INDIGO },   { &icon_d_rpt, "Repeater", SK_TEAL },
    { &icon_d_cs, "TX Call", SK_GREEN },       { &icon_d_dvdr, "DV/DR", SK_PURPLE },    { &icon_d_data, "Data Mode", SK_ORANGE },
    { &icon_d_hist, "TX History", SK_PINK },   { &icon_d_scan, "DR Scan", SK_RED },     { &icon_d_reply, "Auto Reply", SK_GREY },
};

static void m_header(const sk_menu_t *m)
{
    int w = 0;
    if (m->num[0]) {
        sk_pill_t p;
        int i;
        for (i = 0; i < 9 && m->num[i]; i++) p.t[i] = m->num[i];
        p.t[i] = 0;
        p.bg = SK_CARD_HI; p.fg = SK_DIM;
        w = text_w(&font_s11, p.t) + 12;
        pill(236 - w, 3, &p);
    }
    text_e(&font_s13, 8, 4, m->title, SK_TXT, 236 - w - 6);
}

static void m_grid(const sk_menu_t *m)
{
    int g;
    for (g = 0; g < 9; g++) {
        int cx = 40 + 80 * (g % 3), y = 26 + 46 * (g / 3), x = cx - 15, on = g == m->sel, off = m->off >> g & 1;
        const sk_icon_t *ic = m->grid ? dfm[g].ic : groups[g].ic;
        const char *nm = m->grid ? dfm[g].name : groups[g].name;
        uint16_t c = off ? SK_CARD_HI : m->grid ? dfm[g].c : groups[g].c;
        if (on) { rrect(x - 3, y - 3, x + 32, y + 32, 11, SK_TXT); rrect(x - 1, y - 1, x + 30, y + 30, 9, SK_BG); }
        rrect(x, y, x + 29, y + 29, 8, c);
        icon(ic, x + 5, y + 5, off ? SK_FAINT : SK_TXT);
        text(&font_s10, cx - text_w(&font_s10, nm) / 2, y + 33, nm, on ? SK_TXT : off ? SK_FAINT : SK_DIM, 240);
    }
}

static void m_list(const sk_menu_t *m)
{
    const int y0 = 24, rh = m->two ? 46 : 23, x0 = 4, x1 = 235, vis = m->two ? SK_MROWS / 2 : SK_MROWS;
    int i, n = m->nrow, xr = x1 - 10;
    if (n == 0) return;
    if (n > vis) n = vis;
    rrect(x0, y0, x1, y0 + n * rh - 1, 10, SK_CARD);
    if (m->total > n) xr -= 4;
    for (i = 0; i < n; i++) {
        const sk_mrow_t *r = &m->row[i];
        int y = y0 + i * rh, on = i == m->sel, xv = xr, xl = x0 + 10, w;
        uint16_t vc = on ? SK_TXT : SK_DIM;
        if (on) rrect(x0 + 2, y + 2, xr + 6, y + rh - 3, 8, SK_BLUE);
        else if (i > 0 && i - 1 != m->sel) fill(x0 + 10, y, xr, y, SK_BG);
        if (r->flags & (SK_R_BOX_ON | SK_R_BOX_OFF)) {           /* checkbox */
            int by = y + (m->two ? 7 : 5);
            if (r->flags & SK_R_BOX_ON) {
                rrect(xl, by, xl + 13, by + 13, 4, on ? SK_TXT : SK_BLUE);
                icon(&icon_check, xl + 1, by + 2, on ? SK_BLUE : SK_TXT);
            } else {
                rrect(xl, by, xl + 13, by + 13, 4, on ? SK_TXT : SK_FAINT);
                rrect(xl + 2, by + 2, xl + 11, by + 11, 3, on ? SK_BLUE : SK_CARD);
            }
            xl += 20;
        }
        if (r->flags & SK_R_MORE) { icon(&icon_more, xv - 7, y + 7, on ? SK_TXT : SK_FAINT); xv -= 13; }
        if (r->flags & SK_R_USE) {                               /* stock's "USE" badge: this one is in use */
            sk_pill_t p = { "USE", 0, 0 };
            int bw = text_w(&font_s11, p.t) + 12;
            p.bg = on ? SK_TXT : SK_GREEN; p.fg = on ? SK_BLUE : SK_BG;
            pill(xv - bw, y + (m->two ? 5 : 3), &p);
            xv -= bw + 6;
        }
        if (r->flags & SK_R_CHECK) { icon(&icon_check, xv - 12, y + 7, on ? SK_TXT : SK_BLUE); xv -= 18; }
        if (m->two) {                                            /* label, the value below it on the right */
            text_e(on ? &font_s13 : &font_m13, xl, y + 6, r->label, SK_TXT, xv);
            if (r->value[0]) text_r(&font_m12, xv, y + 25, r->value, vc);
            continue;
        }
        w = r->value[0] ? text_r(&font_m12, xv, y + 6, r->value, vc) + 8 : 0;
        text_e(on ? &font_s13 : &font_m13, xl, y + 5, r->label, SK_TXT, xv - w);
    }
    if (m->img) {                             /* the stock image (APRS symbol), its own pixels on a black tile */
        int tx = 120 - (SK_IMG_W + 12) / 2, ty = y0 + n * rh + 8, j, k;
        rrect(tx, ty, tx + SK_IMG_W + 11, ty + SK_IMG_H + 11, 8, SK_CARD);
        rrect(tx + 2, ty + 2, tx + SK_IMG_W + 9, ty + SK_IMG_H + 9, 6, SK_BG);
        for (j = 0; j < SK_IMG_H; j++)
            for (k = 0; k < SK_IMG_W; k++) fb[(ty + 6 + j) * SK_W + tx + 6 + k] = m->img[j * SK_IMG_W + k];
    }
    if (m->total > n) {                       /* scroll bar */
        int th = n * rh - 12, ty = y0 + 6, h = th * n / m->total, yy;
        if (h < 10) h = 10;
        yy = ty + (th - h) * m->first / (m->total - n);
        rrect(x1 - 6, ty, x1 - 4, ty + th, 1, SK_FAINT);
        rrect(x1 - 6, yy, x1 - 4, yy + h, 1, SK_DIM);
    }
}

static void m_range(const sk_menu_t *m)       /* Programmable VFO: "410 - 469 MHz", the range as a bar in the band */
{
    const sk_mrow_t *a = &m->row[0], *b = &m->row[1];
    const sk_font_t *f = &font_call;
    int two = b->label[0] != 0, wd, wu, w, x, y = 66, x0 = 30, x1 = 210, xa, xb;
    wd = two ? text_w(f, " - ") : 0;
    w = text_w(f, a->label) + wd + (two ? text_w(f, b->label) : 0);
    if (w > 196) { f = &font_mid; wd = two ? text_w(f, " - ") : 0; w = text_w(f, a->label) + wd + (two ? text_w(f, b->label) : 0); }
    wu = m->row[2].label[0] ? text_w(&font_m13, m->row[2].label) + 6 : 0;
    rrect(4, 44, 235, 140, 12, SK_CARD);
    x = 120 - (w + wu) / 2;
    y -= (f->ascent + f->descent) / 2;
    x += text(f, x, y, a->label, (a->flags & 1) ? SK_BLUE : SK_TXT, 232);
    if (two) {
        x += text(f, x, y, " - ", SK_DIM, 232);
        x += text(f, x, y, b->label, (b->flags & 1) ? SK_BLUE : SK_TXT, 232);
    }
    if (wu) text(&font_m13, x + 6, y + f->ascent - font_m13.ascent, m->row[2].label,
                 (m->row[2].flags & 1) ? SK_BLUE : SK_DIM, 236);
    xa = x0 + (x1 - x0) * (m->level > 100 ? 100 : m->level) / 100;
    xb = x0 + (x1 - x0) * (m->level2 > 100 ? 100 : m->level2) / 100;
    if (xb < xa + 4) xb = xa + 4;
    rrect(x0, 104, x1, 109, 2, SK_FAINT);
    rrect(xa, 102, xb, 111, 4, SK_BLUE);
    text(&font_s11, x0, 118, a->value, SK_DIM, 240);
    text_r(&font_s11, x1, 118, b->value, SK_DIM);
}

static void m_value(const sk_menu_t *m)       /* one value, large, on a card; a slider or battery gauge below it */
{
    if (m->gauge == 3) { m_range(m); return; }
    const sk_font_t *f = text_w(&font_call, m->row[0].label) <= 200 ? &font_call : &font_mid;
    int w = text_w(f, m->row[0].label), cy = m->gauge ? 72 : 89, lv = m->level > 100 ? 100 : m->level;
    rrect(4, 44, 235, 140, 12, SK_CARD);
    text(f, 120 - w / 2, cy - (f->ascent + f->descent) / 2, m->row[0].label, SK_TXT, 232);
    if (m->gauge == 1) {                      /* slider: A at the left, B at the right */
        int x = 34 + 172 * lv / 100;
        text(&font_s11, 16, 106, "A", SK_DIM, 240);
        text(&font_s11, 216, 106, "B", SK_DIM, 240);
        rrect(30, 110, 210, 113, 2, SK_FAINT);
        rrect(x - 7, 104, x + 7, 118, 7, SK_BLUE);
    } else if (m->gauge == 2) {               /* battery */
        uint16_t c = lv <= 15 ? SK_RED : lv <= 35 ? SK_ORANGE : SK_GREEN;
        rrect(50, 100, 184, 124, 6, SK_FAINT);
        rrect(185, 106, 189, 118, 2, SK_FAINT);
        rrect(52, 102, 182, 122, 5, SK_CARD);
        if (lv > 0) rrect(54, 104, 54 + 126 * lv / 100, 120, 4, c);
    }
}

static void m_text(const sk_menu_t *m)        /* text entry: the text wrapped on a card, the cursor as a blue box */
{
    const sk_font_t *f = &font_mid;
    const int x0 = 14, xm = 226, lh = 23;
    int i, x = x0, y = 40, n = 0;
    rrect(4, 30, 235, 140, 12, SK_CARD);
    for (i = 0; ; i++) {
        char c[2] = { m->text[i], 0 };
        int w = m->text[i] ? text_w(f, c) : 9, on = i == m->cur;
        if (x + w > xm) { x = x0; y += lh; if (++n >= 4) break; }
        if (on) rrect(x - 1, y - 2, x + w, y + f->ascent + 3, 3, SK_BLUE);
        if (!m->text[i]) break;
        text(f, x, y, c, SK_TXT, SK_W);
        x += w;
    }
}

/* soft keys: the stock labels as key caps, left and right */
static void m_msg(const sk_menu_t *m)         /* a message (confirmations): its lines on a card, centred as a block */
{
    const sk_font_t *f = &font_mid;
    int i, lh, y;
    for (i = 0; i < m->nrow; i++) if (text_w(f, m->row[i].label) > 212) f = &font_s13;
    if (m->nrow > 4) f = &font_s13;
    lh = f->ascent + f->descent + 6;
    rrect(4, 30, 235, 156, 12, SK_CARD);
    y = 93 - (m->nrow * lh - 6) / 2;
    for (i = 0; i < m->nrow; i++, y += lh) {
        const char *t = m->row[i].label;
        int x = m->row[i].flags == 2 ? 120 - text_w(f, t) / 2 : 16;
        text(f, x, y, t, SK_TXT, 228);
    }
}

static void m_pop(const sk_menu_t *m)         /* a received message / page: the text word-wrapped on a card */
{
    const sk_font_t *f = text_w(&font_mid, m->text) <= 4 * 212 ? &font_mid : &font_m13;
    const int x0 = 14, xm = 226, lh = f->ascent + f->descent + 5;
    const char *s = m->text;
    int y = 40, lines = 0;
    rrect(4, 30, 235, 156, 12, SK_CARD);
    rrect(4, 30, 9, 156, 3, SK_BLUE);
    while (*s && y + lh <= 154 && lines < 7) {
        char ln[64];
        int n = 0, cut = -1, w;
        while (*s == ' ') s++;
        while (s[n] && n < 63) {                       /* the longest run of words that fits */
            ln[n] = s[n]; ln[n + 1] = 0;
            if (text_w(f, ln) > xm - x0) break;
            if (s[n] == ' ') cut = n;
            n++;
        }
        if (s[n] && cut > 0) n = cut;                  /* break at the last blank (a long word is cut) */
        if (n == 0) n = 1;
        ln[n] = 0;
        w = text(f, x0, y, ln, SK_TXT, xm);
        (void)w;
        s += n; y += lh; lines++;
    }
}

static void m_call(const sk_menu_t *m)        /* a call addressed to us (stock's call pop-up): caller, name / message,
                                                  UR / target, repeaters */
{
    const sk_font_t *f = text_w(&font_call, m->row[0].label) <= 212 ? &font_call : &font_mid;
    int i, y = 104;
    rrect(4, 30, 235, 156, 12, SK_CARD);
    rrect(4, 30, 9, 156, 3, SK_GREEN);
    text(f, 15, f == &font_call ? 38 : 44, m->row[0].label, SK_TXT, 228);
    if (m->row[0].value[0]) text(&font_m13, 16, 76, m->row[0].value, SK_TEAL, 228);
    for (i = 1; i <= 2; i++)
        if (m->row[i].label[0]) { text(&font_s11, 16, y, m->row[i].label, SK_DIM, 228); y += 20; }
}

static void m_keys(const sk_menu_t *m)
{
    sk_pill_t p;
    int i;
    if (m->foot[0]) text(&font_s11, 120 - text_w(&font_s11, m->foot) / 2, 167, m->foot, SK_DIM, 240);
    if (m->key_l[0]) {
        for (i = 0; i < 9 && m->key_l[i]; i++) p.t[i] = m->key_l[i];
        p.t[i] = 0; p.bg = SK_CARD_HI; p.fg = SK_TXT;
        pill(4, 164, &p);
    }
    if (m->key_r[0]) {
        for (i = 0; i < 9 && m->key_r[i]; i++) p.t[i] = m->key_r[i];
        p.t[i] = 0; p.bg = SK_BLUE; p.fg = SK_TXT;
        pill(236 - (text_w(&font_s11, p.t) + 12), 164, &p);
    }
}

void sk_menu_render(uint16_t *buf, const sk_menu_t *m)
{
    fb = buf;
    fill(0, 0, SK_W - 1, SK_H - 1, SK_BG);
    m_header(m);
    if (m->kind == SK_M_GRID) m_grid(m);
    else if (m->kind == SK_M_VALUE) m_value(m);
    else if (m->kind == SK_M_TEXT) m_text(m);
    else if (m->kind == SK_M_MSG) m_msg(m);
    else if (m->kind == SK_M_POP) m_pop(m);
    else if (m->kind == SK_M_CALL) m_call(m);
    else m_list(m);
    m_keys(m);
}
