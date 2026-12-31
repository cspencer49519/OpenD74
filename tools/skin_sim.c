/* Host preview of the OpenD74 main screen renderer (dmr/arm/skin_draw.c).
 *   cc -O2 -I dmr/arm tools/skin_sim.c dmr/arm/skin_draw.c build/skin_font.c -o build/skin_sim
 *   build/skin_sim OUTDIR      -> OUTDIR/sim1.raw .. sim4.raw (240x180 RGB565 little-endian, as the framebuffer)
 * tools/skin_sim.py turns them into PNGs. Callsigns here are placeholders. */
#include <stdio.h>
#include <string.h>
#include "skin.h"

static void pills(sk_band_t *b, const char *const *t, const uint16_t *bg, const uint16_t *fg, int n)
{
    int i;
    for (i = 0; i < n; i++) { strcpy(b->pill[i].t, t[i]); b->pill[i].bg = bg[i]; b->pill[i].fg = fg[i]; }
    b->npill = (uint8_t)n;
}

static void save(const char *dir, int k, const sk_state_t *s)
{
    static uint16_t fb[SK_W * SK_H];
    char p[512];
    FILE *f;
    sk_render(fb, s);
    snprintf(p, sizeof p, "%s/sim%d.raw", dir, k);
    f = fopen(p, "wb");
    fwrite(fb, 2, SK_W * SK_H, f);
    fclose(f);
}

static void msave(const char *dir, int k, const sk_menu_t *m)
{
    static uint16_t fb[SK_W * SK_H];
    char p[512];
    FILE *f;
    sk_menu_render(fb, m);
    snprintf(p, sizeof p, "%s/menu%d.raw", dir, k);
    f = fopen(p, "wb");
    fwrite(fb, 2, SK_W * SK_H, f);
    fclose(f);
}

static void rows(sk_menu_t *m, const char *const *lv, int n, int flags)
{
    int i;
    for (i = 0; i < n && i < SK_MROWS; i++) {
        strcpy(m->row[i].label, lv[2 * i]); strcpy(m->row[i].value, lv[2 * i + 1]); m->row[i].flags = (uint8_t)flags;
    }
    m->nrow = (uint8_t)i;
}

static void menus(const char *dir)
{
    sk_menu_t m;
    memset(&m, 0, sizeof m);           /* 1: group grid */
    m.kind = SK_M_GRID; strcpy(m.title, "Menu  \xb7  TX/RX"); strcpy(m.num, "1--"); m.sel = 0; strcpy(m.key_r, "OK");
    msave(dir, 1, &m);
    m.sel = 5; strcpy(m.title, "Menu  \xb7  Digital"); strcpy(m.num, "6--");
    msave(dir, 2, &m);

    memset(&m, 0, sizeof m);           /* 3: subgroups */
    {
        static const char *const lv[] = { "RX", "", "TX", "", "RX Filter", "", "Scan", "", "Repeater", "", "VOX", "" };
        m.kind = SK_M_LIST; strcpy(m.title, "TX/RX"); strcpy(m.num, "10-"); rows(&m, lv, 6, SK_R_MORE);
        m.sel = 0; m.first = 0; m.total = 8; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    }
    msave(dir, 3, &m);

    memset(&m, 0, sizeof m);           /* 4: items */
    {
        static const char *const lv[] = { "Beat Shift", "Type 1", "Detect Out Select", "Off(AF)", "FM Narrow", "Off",
                                          "SSB High-cut", "2.2 kHz", "CW Width", "0.5 kHz", "AM High-cut", "7.5 kHz" };
        m.kind = SK_M_LIST; strcpy(m.title, "TX/RX  \xb7  RX"); strcpy(m.num, "101"); rows(&m, lv, 6, 0);
        m.sel = 1; m.first = 0; m.total = 9; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    }
    msave(dir, 4, &m);

    memset(&m, 0, sizeof m);           /* 5: value editor */
    {
        static const char *const lv[] = { "Type 1", "", "Type 2", "", "Type 3", "", "Type 4", "", "Type 5", "",
                                          "Type 6", "" };
        m.kind = SK_M_EDIT; strcpy(m.title, "Beat Shift"); strcpy(m.num, "101"); rows(&m, lv, 6, 0);
        m.row[0].flags = SK_R_CHECK; m.sel = 2; m.first = 0; m.total = 8; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    }
    msave(dir, 5, &m);

    memset(&m, 0, sizeof m);           /* 6: our own group, long labels */
    {
        static const char *const lv[] = { "Digital Mode", "DMR", "DMR ID", "<ID>", "Color Code", "1",
                                          "Clock Format", "12 Hour", "Main Screen", "OpenD74", "Programmable VFO", "144.000-147.995" };
        m.kind = SK_M_LIST; strcpy(m.title, "Digital  \xb7  OpenD74"); strcpy(m.num, "651"); rows(&m, lv, 6, 0);
        m.sel = 4; m.first = 3; m.total = 12;
    }
    msave(dir, 6, &m);

    memset(&m, 0, sizeof m);           /* 7: value screen */
    m.kind = SK_M_VALUE; strcpy(m.title, "Offset Frequency"); strcpy(m.num, "140"); strcpy(m.row[0].label, "5.00 MHz");
    m.nrow = 1; m.sel = 0xFF; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    msave(dir, 7, &m);

    memset(&m, 0, sizeof m);           /* 8: checkboxes */
    strcpy(m.title, "LED Control"); strcpy(m.num, "181"); m.kind = SK_M_LIST;
    strcpy(m.row[0].label, "RX"); m.row[0].flags = SK_R_BOX_ON; strcpy(m.row[1].label, "FM Radio"); m.row[1].flags = SK_R_BOX_OFF;
    m.nrow = 2; m.sel = 1; m.total = 2; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    msave(dir, 8, &m);

    memset(&m, 0, sizeof m);           /* 9: two-line list */
    strcpy(m.title, "Digital Auto Reply"); strcpy(m.num, "312"); m.kind = SK_M_LIST; m.two = 1;
    strcpy(m.row[0].label, "1:"); strcpy(m.row[0].value, "-- sec"); strcpy(m.row[1].label, "2:"); strcpy(m.row[1].value, "-- sec");
    strcpy(m.row[2].label, "3:"); strcpy(m.row[2].value, "-- sec");
    m.nrow = 3; m.sel = 0; m.total = 4; strcpy(m.key_l, "Back"); strcpy(m.key_r, "Select");
    msave(dir, 9, &m);

    memset(&m, 0, sizeof m);           /* 10: text rows */
    strcpy(m.title, "RX EQ Level"); strcpy(m.num, "913"); m.kind = SK_M_LIST;
    {
        static const char *const lv[] = { "0.4 kHz", "\xb1" "0", "0.8 kHz", "\xb1" "0", "1.6 kHz", "+2", "3.2 kHz", "\xb1" "0",
                                          "6.4 kHz", "-1", "", "" };
        rows(&m, lv, 5, 0);
    }
    m.sel = 2; m.total = 5; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    msave(dir, 10, &m);

    memset(&m, 0, sizeof m);           /* 11: balance */
    m.kind = SK_M_VALUE; strcpy(m.title, "Balance"); strcpy(m.num, "910"); strcpy(m.row[0].label, "A:100/ B:100");
    m.nrow = 1; m.sel = 0xFF; m.gauge = 1; m.level = 50; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    msave(dir, 11, &m);
    memset(&m, 0, sizeof m);           /* 12: battery */
    m.kind = SK_M_VALUE; strcpy(m.title, "Battery Level"); strcpy(m.num, "922"); strcpy(m.row[0].label, "36 %");
    m.nrow = 1; m.sel = 0xFF; m.gauge = 2; m.level = 36; strcpy(m.key_l, "Back"); strcpy(m.foot, "1/3");
    msave(dir, 12, &m);
    memset(&m, 0, sizeof m);           /* 13: Digital Function Menu (DV: Route, Repeater, DR Scan off) */
    m.kind = SK_M_GRID; m.grid = 1; strcpy(m.title, "Digital Function  \xb7  Destination Select"); strcpy(m.num, "1");
    m.off = (1u << 1) | (1u << 2) | (1u << 7); strcpy(m.key_r, "OK");
    msave(dir, 13, &m);
    memset(&m, 0, sizeof m);           /* 14: text entry */
    m.kind = SK_M_TEXT; strcpy(m.title, "Message Group Code"); strcpy(m.num, "584"); strcpy(m.text, "ALL,QST,CQ,KWD");
    m.cur = 14; m.sel = 0xFF; strcpy(m.key_l, "Back"); strcpy(m.key_r, "Clear"); strcpy(m.foot, "14/59");
    msave(dir, 14, &m);
    strcpy(m.text, "The quick brown fox jumps over the lazy dog, 0123456789 ABC"); m.cur = 20; strcpy(m.foot, "59/59");
    msave(dir, 15, &m);
    memset(&m, 0, sizeof m);           /* 16: Packet Path, the type in use with stock's "USE" badge */
    strcpy(m.title, "Packet Path"); strcpy(m.num, "504"); m.kind = SK_M_LIST;
    strcpy(m.row[0].label, "Type:Others1"); m.row[0].flags = SK_R_USE; strcpy(m.row[1].label, "PATH:ARISS,WIDE2-1");
    m.nrow = 2; m.sel = 0; m.total = 2; strcpy(m.key_l, "Back"); strcpy(m.key_r, "Use");
    msave(dir, 16, &m);
    m.sel = 1; msave(dir, 17, &m);
    memset(&m, 0, sizeof m);           /* 18: Icon, with the symbol image (a test pattern here) */
    {
        static uint16_t im[SK_IMG_W * SK_IMG_H];
        int i;
        for (i = 0; i < SK_IMG_W * SK_IMG_H; i++) {
            int x = i % SK_IMG_W, y = i / SK_IMG_W;
            im[i] = (x > 6 && x < 28 && y > 4 && y < 28 && (x - y < 4 && y - x < 4 || x + y > 30 && x + y < 38)) ? SK_TXT : 0;
        }
        strcpy(m.title, "Icon"); strcpy(m.num, "501"); m.kind = SK_M_LIST;
        strcpy(m.row[0].label, "KENWOOD"); strcpy(m.row[1].label, "Symbol : K"); strcpy(m.row[2].label, "Table : \\");
        m.nrow = 3; m.sel = 0; m.total = 3; m.img = im; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
        msave(dir, 18, &m);
    }
    memset(&m, 0, sizeof m);           /* 19: a message (confirmation) */
    m.kind = SK_M_MSG; strcpy(m.title, "microSD Card"); m.sel = 0xFF;
    strcpy(m.row[0].label, "Are you sure"); strcpy(m.row[1].label, "you want to format"); strcpy(m.row[2].label, "the microSD card?");
    m.row[0].flags = m.row[1].flags = m.row[2].flags = 2; m.nrow = 3; strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    msave(dir, 19, &m);
    memset(&m, 0, sizeof m);           /* 20: a range (Programmable VFO), the lower end being edited */
    m.kind = SK_M_VALUE; m.gauge = 3; strcpy(m.title, "Programmable VFO"); strcpy(m.num, "100"); m.sel = 0xFF; m.nrow = 3;
    strcpy(m.row[0].label, "430"); m.row[0].flags = 1; strcpy(m.row[1].label, "450"); strcpy(m.row[2].label, "MHz");
    strcpy(m.row[0].value, "410"); strcpy(m.row[1].value, "470"); m.level = 33; m.level2 = 66;
    strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    msave(dir, 20, &m);
    memset(&m, 0, sizeof m);           /* 21: a page in the message pop-up */
    m.kind = SK_M_POP; strcpy(m.title, "Page  \xb7  12345"); strcpy(m.num, "12:28 PM"); m.sel = 0xFF;
    strcpy(m.text, "OpenD74: POCSAG pager on the TH-D74"); strcpy(m.key_l, "Back"); strcpy(m.key_r, "Detail");
    msave(dir, 21, &m);
    strcpy(m.title, "Message  \xb7  N0CALL-7"); strcpy(m.num, "14:14"); strcpy(m.text, "Hello from the field day site, 20 m is open to Europe, come and join us at the club tent");
    msave(dir, 22, &m);
    memset(&m, 0, sizeof m);           /* 23: a call addressed to us (stock's call pop-up), DMR */
    m.kind = SK_M_CALL; strcpy(m.title, "Call  \xb7  DMR"); strcpy(m.num, "4:42 PM"); m.sel = 0xFF;
    strcpy(m.row[0].label, "N0CALL"); strcpy(m.row[0].value, "Jane (Parrot)"); strcpy(m.row[1].label, "PC 1234567");
    strcpy(m.key_l, "Back"); strcpy(m.key_r, "OK");
    msave(dir, 23, &m);
    memset(&m, 0, sizeof m);           /* 24: the same, D-STAR via a repeater */
    m.kind = SK_M_CALL; strcpy(m.title, "Call  \xb7  D-STAR"); strcpy(m.num, "16:42"); m.sel = 0xFF;
    strcpy(m.row[0].label, "N0CALL/ID51"); strcpy(m.row[0].value, "Hello from the park");
    strcpy(m.row[1].label, "UR  N0CALL"); strcpy(m.row[2].label, "RPT  N0RPT  B  \xb7  N0RPT  G");
    strcpy(m.key_l, "Back");
    msave(dir, 24, &m);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    sk_state_t s;

    memset(&s, 0, sizeof s);           /* 1: idle, dual */
    strcpy(s.clock, "16:16"); s.batt = 84; s.gps = s.bt = s.sd = 1;
    strcpy(s.top.label, "A  \xb7  DSTAR ECHO"); strcpy(s.top.freq, "438.725"); strcpy(s.top.meter_txt, "S0");
    {
        static const char *const t[] = { "CH 470", "DV", "H", "-5M" };
        static const uint16_t bg[] = { SK_BLUE, SK_GREEN, SK_ORANGE, SK_CARD_HI }, fg[] = { SK_TXT, SK_TXT, SK_TXT, SK_TXT };
        pills(&s.top, t, bg, fg, 4);
    }
    strcpy(s.low.label, "B"); strcpy(s.low.freq, "160.065"); strcpy(s.low.name, "NOAA 1"); strcpy(s.low.tag, "FM"); strcpy(s.low.tag2, "APRS");
    strcpy(s.foot, "UR CQCQCQ    RPT N0CALL B");
    save(dir, 1, &s);

    memset(&s, 0, sizeof s);           /* 2: DMR call */
    strcpy(s.clock, "16:16"); s.batt = 84; s.gps = s.bt = s.sd = 1;
    strcpy(s.top.label, "A  \xb7  DMR  \xb7  TG 9990"); strcpy(s.top.freq, "438.725");
    strcpy(s.top.call, "N0CALL"); strcpy(s.top.sub, "Jane"); s.top.state = SK_RX;
    s.top.meter = 12; strcpy(s.top.meter_txt, "S9+20");
    {
        static const char *const t[] = { "CH 471", "DMR", "L" };
        static const uint16_t bg[] = { SK_BLUE, SK_TEAL, SK_ORANGE }, fg[] = { SK_TXT, SK_BG, SK_TXT };
        pills(&s.top, t, bg, fg, 3);
    }
    strcpy(s.low.label, "B"); strcpy(s.low.freq, "146.520"); strcpy(s.low.name, "Simplex"); strcpy(s.low.tag, "FM");
    strcpy(s.foot, "DMR  \xb7  TG 9990");
    save(dir, 2, &s);

    memset(&s, 0, sizeof s);           /* 3: FM TX */
    strcpy(s.clock, "16:16"); s.batt = 84; s.gps = s.bt = s.sd = 1;
    strcpy(s.top.label, "A  \xb7  LOCAL RPT"); strcpy(s.top.freq, "146.940"); s.top.state = SK_TX;
    s.top.meter = 11; strcpy(s.top.meter_txt, "TX");
    {
        static const char *const t[] = { "CH 012", "FM", "-600k", "T" };
        static const uint16_t bg[] = { SK_BLUE, SK_GREEN, SK_CARD_HI, SK_PURPLE }, fg[] = { SK_TXT, SK_TXT, SK_TXT, SK_TXT };
        pills(&s.top, t, bg, fg, 4);
    }
    strcpy(s.low.label, "B"); strcpy(s.low.freq, "446.000"); strcpy(s.low.name, "Simplex"); strcpy(s.low.tag, "FM");

    save(dir, 3, &s);

    memset(&s, 0, sizeof s);           /* 4: single band, recent */
    strcpy(s.clock, "4:16 PM"); s.batt = 12; s.bt = s.sd = 1;
    strcpy(s.top.label, "A  \xb7  M17 ECHO"); strcpy(s.top.freq, "438.725"); s.top.state = SK_RX;
    strcpy(s.top.call, "N0CALL"); strcpy(s.top.sub, ""); s.top.meter = 7; strcpy(s.top.meter_txt, "S5");
    {
        static const char *const t[] = { "CH 474", "M17", "H" };
        static const uint16_t bg[] = { SK_BLUE, SK_TEAL, SK_ORANGE }, fg[] = { SK_TXT, SK_BG, SK_TXT };
        pills(&s.top, t, bg, fg, 3);
    }
    s.low_kind = SK_RECENT;
    strcpy(s.low.label, "RECENT"); strcpy(s.low.name, "N0CALL  M17  0:12"); strcpy(s.low.freq, "16:14");

    save(dir, 4, &s);
    menus(dir);
    return 0;
}
