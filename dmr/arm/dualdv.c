/*
 * Dual D-STAR receive, UI side (research/dual_dstar.md). The stock DSP already runs a D-STAR receiver and an AMBE
 * decoder per band and mixes both; Makefile DUAL_PATCHES let both bands into DV/DR. What is left in the UI task is
 * one helper that assumes a single DV band:
 *
 *   c001a0a4 "DV band" (42 callers: RX history frequency, SD log, route/icons, Data Mode, TX ack matching):
 *   1 = A, 2 = B, 0 = none, and band A always wins. Replaced by dv_band():
 *     - inside a D-STAR RX event handler: the band the event came from (rx_override, set by the wrappers below);
 *     - both bands DV/DR in dual display: the operating (PTT) band, as the TH-D75 transmits on it;
 *     - otherwise exactly the stock answer.
 *
 * The UI-task RX state (caller, header, message) stays global: the last received call wins, as on the TH-D75
 * ("only the most recent RX break-in is displayed").
 */
#include <stdint.h>

#define DUAL_SINGLE ((int (*)(void))0xc0010e4du)        /* 0 = dual display, 1 = single */
#define SEL_BAND    ((int (*)(void))0xc0010dedu)        /* selected (operating) band 0 / 1 */
#define BAND_MODE   ((int (*)(int))0xc0011f19u)         /* channel-record mode: 1 DV, 7 DR */

static volatile uint8_t rx_override;                   /* 1 / 2 while a D-STAR RX event of that band is handled */
uint32_t dv_band_calls[3];                             /* debug: answers 0 / 1 / 2 */

static int dvdr(int b) { int m = BAND_MODE(b); return m == 1 || m == 7; }

uint32_t dv_band(void)
{
    int single = DUAL_SINGLE(), sel = SEL_BAND(), a = dvdr(0), b = dvdr(1);
    uint32_t r = 0;
    if (rx_override) r = rx_override;
    else if (single == 0 && a && b) r = (uint32_t)sel + 1u;
    else if (a && (single == 0 || (single == 1 && sel == 0))) r = 1;
    else if (b && (single == 0 || (single == 1 && sel == 1))) r = 2;
    dv_band_calls[r]++;
    return r;
}

/* UI-task D-STAR RX event handlers (slot table 0xC0160154..): (msg, ctx, ...), band byte at *msg + 0xC (1 / 2) */
typedef uint64_t (*rxh_t)(int *, int, int, int);
void skin_dstar(int band, int ev, const volatile uint8_t *pl);   /* skin.c: main screen D-STAR RX state */
static uint64_t rx_call(rxh_t h, int *m, int c, int d, int e, int ev)
{
    uint8_t b = *(volatile uint8_t *)(*m + 0xC), o = rx_override;
    uint64_t r;
    if (b == 1 || b == 2) rx_override = b;
    r = h(m, c, d, e);
    rx_override = o;
    if (ev >= 0 && (b == 1 || b == 2)) skin_dstar(b - 1, ev, (const volatile uint8_t *)(*m + 0xC));
    return r;
}
#define RXW(name, stock, ev) \
    uint64_t name(int *m, int c, int d, int e) { return rx_call((rxh_t)(stock), m, c, d, e, ev); }
RXW(rxw_ed00, 0xc004410du, 0)    /* ED0002 RX start */
RXW(rxw_ed01, 0xc0044115u, 1)    /* ED0102 header / message */
RXW(rxw_ed0d, 0xc004411du, -1)   /* ED0D02 */
RXW(rxw_ed03, 0xc0044125u, 3)    /* ED0302 RX end */
RXW(rxw_ed04, 0xc004412du, -1)   /* ED0402 fast-data RX start/stop */
RXW(rxw_ed02, 0xc0044135u, -1)   /* ED0202 RX data */
RXW(rxw_ed05, 0xc004413du, -1)   /* ED0502 */
RXW(rxw_ed07, 0xc0044145u, -1)   /* ED0702 */

/* [MODE] key (UI handler c008d738): stock skips DV/DR on a band while the other band is DV/DR. Now DV/DR is always
   offered; whether the band lands in DV or DR comes from the single DV/DR toggle c0011e32 (0 = DR). While the other
   band is in DR, answer "DV": the D74 keeps one DR route, so DR stays on one band (the D75 has one per band). */
#define DVDR_TOGGLE ((int (*)(void))0xc0011e33u)
int mode_dvdr(void)
{
    int other = SEL_BAND() ? 0 : 1;
    if (BAND_MODE(other) == 7) return 1;
    return DVDR_TOGGLE();
}
