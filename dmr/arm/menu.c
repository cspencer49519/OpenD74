/*
 * "DMR ID" menu item for the TH-D74 (V1.11): Configuration > System > 993 (new item 201, after 999 Reset).
 * See re/menu_notes.md (option A).
 *
 *  - the menu item table (201 x 16 B at 0xC012F138, code follows it) is relocated to menu_items[202]
 *    (stock bytes + item 201); its 6 literal references and 2 adr instructions are redirected, the
 *    item-count bounds raised by one and the System subgroup grown from 3 to 4 items;
 *  - item 201 is a stock text-entry item (kind 3) using the free editor descriptor 41 with a
 *    digits-only key map / character set and our get/set;
 *  - its label comes from a hook on the label getter 0xC0000238 (label indices cannot reach the
 *    patch area);
 *  - the value is stored at settings 0x10F0 as {id, ~id} (unused bytes of settings page 0x1000;
 *    saved to flash by the stock settings writer; erased / foreign data reads as "not set").
 */
#include <stdint.h>

#define SET_RD   ((int (*)(uint32_t, uint32_t, void *))0xc0010825u)        /* addr, len, dst */
#define SET_WR   ((int (*)(uint32_t, uint32_t, const void *))0xc00108dbu)  /* addr, len, src; posts the flash save */
#define MEMCPY   ((void (*)(void *, const void *, uint32_t))0xc00105dfu)
#define LANG     ((int (*)(void))0xc000fd59u)                              /* 1 = Japanese */
#define DMRID_ADDR 0x10F0u
#define DMRID_MAX  16777215u

/* ---- relocated menu item table: the stock 201 entries + item 201 "DMR ID" ---- */
#ifndef MENU_SRC
#error "MENU_SRC: firmware image to copy the stock item table from"
#endif
__asm__(
    "    .section .rodata.menu_items, \"a\"\n"
    "    .balign 4\n"
    "    .global menu_items\n"
    "menu_items:\n"
    "    .incbin \"" MENU_SRC "\", 0x12f138, 3216\n"     /* 201 x 16 B */
    /* item 201: label 0x7F01 (t0_label), kind 3 (text entry), visible, no enable check,
       row formatter 0xc013016f (stock kind-3: shows get()) */
    "    .hword 0x7F01\n"
    "    .byte 3, 0, 0, 0\n"
    "    .hword 0\n"
    "    .word 0\n"
    "    .word 0xc013016f\n"
    /* item 202: "NXDN ID" (label 0x7F02), same kind */
    "    .hword 0x7F02\n"
    "    .byte 3, 0, 0, 0\n"
    "    .hword 0\n"
    "    .word 0\n"
    "    .word 0xc013016f\n"
    /* item 203: "Pager RIC" (label 0x7F03), same kind */
    "    .hword 0x7F03\n"
    "    .byte 3, 0, 0, 0\n"
    "    .hword 0\n"
    "    .word 0\n"
    "    .word 0xc013016f\n"
    /* item 204: "Digital TX Trim" (label 0x7F04), kind 0 = list editor (130, trim.c), row formatter 0xc013014f
       (stock kind-0: shows the current option's text) */
    "    .hword 0x7F04\n"
    "    .byte 0, 0, 0, 0\n"
    "    .hword 0\n"
    "    .word 0\n"
    "    .word 0xc013014f\n"
    /* item 205: "DMR Hotspot" (label 0x7F05), kind 0 = list editor 131 (trim.c): Duplex / Simplex */
    "    .hword 0x7F05\n"
    "    .byte 0, 0, 0, 0\n"
    "    .hword 0\n"
    "    .word 0\n"
    "    .word 0xc013014f\n"
    "    .text\n");

/* text-editor item -> descriptor id map (stock pairs at 0xc005e614 + ours), 0xFFFF terminated */
__attribute__((aligned(4))) const uint16_t str_map[] = { 153, 1, 61, 8, 95, 15, 97, 16, 100, 11, 108, 17, 109, 18, 112, 19,
                             201, 41, 202, 42, 203, 43, 0xFFFF, 0 };

/* digits-only key map (11 keys x 19 B multi-tap lists: keys 0..9, then the extra key) and
   character set (page 1 = the one stock uses for ASCII) */
static const char dig_keys[11][19] = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "" };
#define EMPTY_KEYS ((const void *)0xc011ea70u)
const void *const dig_cs1[6] = { EMPTY_KEYS, dig_keys, EMPTY_KEYS, EMPTY_KEYS, EMPTY_KEYS, EMPTY_KEYS };
typedef struct { const char *chars; uint16_t count, first; } cs_page_t;
#define EMPTY_CS { (const char *)0xc011f87cu, 0, 0 }
const cs_page_t dig_cs2[6] = { EMPTY_CS, { "0123456789", 10, '0' }, EMPTY_CS, EMPTY_CS, EMPTY_CS, EMPTY_CS };

/* ---- value ---- */
uint32_t dmr_my_id(void)                        /* 0 = not set; any task */
{
    uint32_t v[2];
    SET_RD(DMRID_ADDR, 8, v);
    return (v[1] == ~v[0] && v[0] - 1u < DMRID_MAX) ? v[0] : 0;
}

void dmrid_get(char *buf)                       /* editor / menu row: decimal, empty when not set */
{
    uint32_t id = dmr_my_id();
    char d[10];
    int n = 0;
    if (!id) { buf[0] = 0; return; }
    while (id && n < 10) { d[n++] = (char)('0' + id % 10u); id /= 10u; }
    while (n) *buf++ = d[--n];
    *buf = 0;
}

void dmrid_set(const char *buf)                 /* editor commit */
{
    uint32_t v = 0, w[2];
    int n = 0;
    while (n < 8 && buf[n] >= '0' && buf[n] <= '9') v = v * 10u + (uint32_t)(buf[n++] - '0');
    if (n && v - 1u < DMRID_MAX) { w[0] = v; w[1] = ~v; }
    else { w[0] = 0xFFFFFFFFu; w[1] = 0xFFFFFFFFu; }   /* empty / out of range: not set */
    SET_WR(DMRID_ADDR, 8, w);
}

/* NXDN ID (16-bit unit ID, Configuration > System > 994): settings 0x10F8 as {id, ~id} */
#define NXDNID_ADDR 0x10F8u
uint32_t nxdn_my_id(void)
{
    uint32_t v[2];
    SET_RD(NXDNID_ADDR, 8, v);
    return (v[1] == ~v[0] && v[0] - 1u < 65535u) ? v[0] : 0;
}
void nxdnid_get(char *buf)
{
    uint32_t id = nxdn_my_id();
    char d[6];
    int n = 0;
    if (!id) { buf[0] = 0; return; }
    while (id && n < 6) { d[n++] = (char)('0' + id % 10u); id /= 10u; }
    while (n) *buf++ = d[--n];
    *buf = 0;
}
void nxdnid_set(const char *buf)
{
    uint32_t v = 0, w[2];
    int n = 0;
    while (n < 5 && buf[n] >= '0' && buf[n] <= '9') v = v * 10u + (uint32_t)(buf[n++] - '0');
    if (n && v - 1u < 65535u) { w[0] = v; w[1] = ~v; }
    else { w[0] = 0xFFFFFFFFu; w[1] = 0xFFFFFFFFu; }
    SET_WR(NXDNID_ADDR, 8, w);
}

/* Pager RIC (21-bit POCSAG address, Configuration > System > 995): settings 0x10E4 as {ric, ~ric}.
   Set: only pages to this RIC become APRS-list messages with pop-up / beep (ui.c). 0 = not set: all pages do. */
#define RIC_ADDR 0x10E4u
#define RIC_MAX  2097151u
uint32_t pager_ric(void)
{
    uint32_t v[2];
    SET_RD(RIC_ADDR, 8, v);
    return (v[1] == ~v[0] && v[0] - 1u < RIC_MAX) ? v[0] : 0;
}
void ric_get(char *buf)
{
    uint32_t id = pager_ric();
    char d[8];
    int n = 0;
    if (!id) { buf[0] = 0; return; }
    while (id && n < 8) { d[n++] = (char)('0' + id % 10u); id /= 10u; }
    while (n) *buf++ = d[--n];
    *buf = 0;
}
void ric_set(const char *buf)
{
    uint32_t v = 0, w[2];
    int n = 0;
    while (n < 7 && buf[n] >= '0' && buf[n] <= '9') v = v * 10u + (uint32_t)(buf[n++] - '0');
    if (n && v - 1u < RIC_MAX) { w[0] = v; w[1] = ~v; }
    else { w[0] = 0xFFFFFFFFu; w[1] = 0xFFFFFFFFu; }
    SET_WR(RIC_ADDR, 8, w);
}

/* ---- label getter hook (0xC0000238: ldr r3,[pc,#0]; bx r3; .word t0_label|1) ---- */
static const char t0_ext[6][20] = { "DMR", "DMR ID", "NXDN ID", "Pager RIC", "Digital TX Trim", "DMR Hotspot" };
void t0_label(char *dst, int idx)
{
    const char *s = (idx >= 0x7F00 && idx < 0x7F06) ? t0_ext[idx - 0x7F00]
                  : (const char *)0xc000026cu + idx * 0x28 + (LANG() == 1 ? 0x14 : 0);
    MEMCPY(dst, s, 0x14);
}

/* ---- digits never multi-tap: after each key in our editor, the next key starts a new character ----
 * The editor's key handler 0xc005f5c8 leaves state[1] = 2 ("multi-tap pending": the same key again
 * cycles inside its list in the same cell). Our lists are single digits, so "33" would stay "3".
 * State 3 (stock: set after a character was chosen with the dial) makes the next key advance first.
 * Installed by retargeting the only call, bl @ 0xc005eba2. */
#define ED_STATE  ((volatile uint8_t *)0xc2214c1au)          /* [0] editor id, [1] entry state */
#define ED_KEY    ((int (*)(uint32_t, uint32_t))0xc005f5c9u)
int ed_key(uint32_t key, uint32_t arg)
{
    int r = ED_KEY(key, arg);
    if (ED_STATE[0] >= 41 && ED_STATE[0] <= 43 && ED_STATE[1] == 2) ED_STATE[1] = 3;
    return r;
}
