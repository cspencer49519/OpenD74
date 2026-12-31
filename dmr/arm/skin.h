/* OpenD74 main screen: what to show (filled by skin.c from the radio's state) and the renderer (skin_draw.c).
 * skin_draw.c has no radio dependencies; tools/skin_sim.c renders it on the host. */
#ifndef SKIN_H
#define SKIN_H
#include <stdint.h>

#define SK_W 240
#define SK_H 180
#define SK_RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define SK_BG      SK_RGB(0, 0, 0)
#define SK_CARD    SK_RGB(24, 27, 33)
#define SK_CARD_HI SK_RGB(36, 40, 48)
#define SK_TXT     SK_RGB(240, 242, 245)
#define SK_DIM     SK_RGB(140, 146, 156)
#define SK_FAINT   SK_RGB(62, 67, 76)
#define SK_BLUE    SK_RGB(10, 122, 255)
#define SK_GREEN   SK_RGB(48, 200, 88)
#define SK_ORANGE  SK_RGB(255, 159, 10)
#define SK_RED     SK_RGB(255, 59, 48)
#define SK_PURPLE  SK_RGB(175, 82, 222)
#define SK_TEAL    SK_RGB(64, 200, 224)
#define SK_YELLOW  SK_RGB(255, 204, 0)
#define SK_PINK    SK_RGB(255, 55, 95)
#define SK_INDIGO  SK_RGB(94, 92, 230)
#define SK_GREY    SK_RGB(120, 124, 132)

enum { SK_IDLE, SK_RX, SK_TX };
enum { SK_STRIP, SK_RECENT };          /* what the lower card shows */

#define SK_PILLS 6
typedef struct { char t[10]; uint16_t bg, fg; } sk_pill_t;

typedef struct {
    char label[40];                    /* card title: "A  .  DSTAR ECHO" */
    char freq[12];                     /* "438.725" */
    char name[24];                     /* lower card: channel name / mode */
    char tag[8];                       /* lower card: mode pill */
    char tag2[8];                      /* lower card: data mode pill (APRS / NAVITRA / KISS) */
    sk_pill_t pill[SK_PILLS];
    uint8_t npill;
    uint8_t meter;                     /* lit segments 0..13 */
    char meter_txt[12];
    uint8_t state;                     /* SK_IDLE / SK_RX / SK_TX */
    char call[14];                     /* caller (shown instead of the frequency; D-STAR up to 8 + "/" + 4),
                                          "" = none */
    char sub[32];                      /* caller's name / location / talkgroup line */
} sk_band_t;

typedef struct {
    sk_band_t top, low;                /* top = the active band; low = the other band (or RECENT) */
    uint8_t low_kind;                  /* SK_STRIP / SK_RECENT */
    char clock[10];                    /* "16:16" / "4:16 PM", "" = none */
    uint8_t batt;                      /* 0..100 %, 0xFF = unknown */
    uint8_t chg;                       /* charging */
    uint8_t gps, bt, sd;               /* gps: 1 fix, 2 searching (stock blinks it) */
    uint8_t lock, mail;                /* key lock, unread message */
    char foot[48];
} sk_state_t;

void sk_render(uint16_t *fb, const sk_state_t *s);

/* menus: the group grid (stock display mode 5), lists (subgroups, items: mode 1 / 4) and the value editor */
enum { SK_M_GRID, SK_M_LIST, SK_M_EDIT, SK_M_VALUE, SK_M_TEXT, SK_M_MSG, SK_M_POP, SK_M_CALL };   /* VALUE: one value, large (row[0].label);
                                                                       TEXT: text entry (text, cur); MSG: a message
                                                                       (confirmations): row[].label lines, .flags 2 =
                                                                       centred; POP: a received message / page
                                                                       (title the sender, num the time, text); CALL: the call pop-up
                                                                       (row[0] caller / name or message, row[1..2]
                                                                       details) */
#define SK_MROWS 6
enum { SK_R_MORE = 1, SK_R_CHECK = 2, SK_R_BOX_ON = 4, SK_R_BOX_OFF = 8, SK_R_USE = 16 };   /* chevron, current value,
                                                                       checkbox, the "USE" badge (Packet Path) */
#define SK_IMG_W 34                    /* a stock list image (the APRS symbol on Icon), copied from stock's frame */
#define SK_IMG_H 32
typedef struct {
    char label[28];
    char value[20];
    uint8_t flags;
} sk_mrow_t;
typedef struct {
    uint8_t kind;                      /* SK_M_GRID / SK_M_LIST / SK_M_EDIT */
    char title[48];                    /* "Menu", "TX/RX  .  RX", "Beat Shift" */
    char num[10];                      /* stock menu number: "1--", "10-", "101" */
    uint8_t sel;                       /* grid: group 0..8; lists: the selected row of row[], 0xFF none */
    uint8_t two;                       /* lists: two lines per row (label, value below), 3 rows */
    uint8_t grid;                      /* grid: 0 the menu groups, 1 the Digital Function Menu */
    uint16_t off;                      /* grid: entries not available (bit n), drawn dim */
    uint8_t nrow;                      /* rows in row[] */
    uint16_t first, total;             /* scroll bar: index of row[0] in the whole list, its length */
    sk_mrow_t row[SK_MROWS];
    char key_l[12], key_r[12];         /* soft-key labels (stock msg 0x6000e1), "" = none */
    char foot[16];                     /* text between the soft keys ("1/3", "14/59") */
    uint8_t gauge, level, level2;      /* VALUE: 1 slider (level 0..100 from the left), 2 battery (level %), 3 range
                                          (Programmable VFO: row[0..1].label the ends, flags 1 = being edited, row[2]
                                          .label the unit, level..level2 the range within row[0..1].value, the limits) */
    char text[96];                     /* TEXT: the text being entered; POP: the message */
    uint8_t cur;                       /* TEXT: cursor position */
    const uint16_t *img;               /* lists: an image shown below the rows (SK_IMG_W x SK_IMG_H), 0 none */
    uint32_t img_sum;                  /* its pixels' checksum (a new image is a new frame) */
} sk_menu_t;

void sk_menu_render(uint16_t *fb, const sk_menu_t *m);
#endif
