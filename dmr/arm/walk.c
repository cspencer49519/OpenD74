/*
 * Walk the repeater (DMR, one PTT press): ARM side. The DSP (dmr/dsp/hook.c, "Walk the repeater") owns the timing;
 * this file carries out its requests, in the DSP-control task where every DSP message is handled (dmr_dsp_handler,
 * callerid.c, cmd 0x60 {op, state, try, band}). Both actions go through the stock PTT key path, exactly as if the
 * button were released and pressed again, so the UI, radio and DSP-control tasks all run their normal code:
 *
 *   DROP  wake-up sent: inject a PTT *release* key event (as the GPIO task posts when the button goes up). The radio
 *         returns to receive, and band A hears the hotspot's downlink.
 *   KEY   the downlink answered (or another wake-up is due) and PTT is still held: inject a PTT *press*. The button's
 *         own release later passes the key flow's de-duplication, since its last state is our injected press.
 *   FAIL  no answer after the tries: release, if still transmitting.
 *   TALK  our re-keyed call is on air (polled): after our drop the UI counts PTT as released, so it may not send the
 *         release when the user lets go; if the button is up for 200 ms and the radio still transmits, release.
 *
 * Learned on the way (research/tx_rekey.md): ending TX at DSP-control-task level keeps band A's receive audio off
 * (the radio task still thinks it transmits), and its "key-down done" reply in that state rebooted the radio; going
 * around the UI to the radio task hung the UI. A talk-permit beep is not wired yet: posting the beep message from
 * this task is silent and its "beep done" reply here is a fatal unknown event (froze the radio), and the stock UI
 * beep call made from our redraw hook was silent too.
 *
 * Menu 997 "DMR Hotspot" = Simplex turns the walk off (TXCFG word 8): a simplex hotspot never answers.
 */
#include <stdint.h>

#define SM1          (*(volatile uint16_t *)0xC235CB12u)        /* DSP-control state, slot 1 (10 = TX live) */
#define PTT_STATE(b) (*(volatile uint8_t  *)(0xC235D6B4u + (b) * 8u + 4u))   /* radio: 2 = TX on */
#define DV_SUB(b)    (*(volatile uint16_t *)(0xC235D714u + (b) * 8u))        /* radio DV: 3 = TX, 4 = ending */
#define PTT_BAND     ((uint32_t (*)(void))0xC00AAA7Fu)
/* the PTT button: GP0[7], 0 = pressed (GPIO banks 0/1 IN_DATA; measured 12/2026). Not GP0[15] (follows the TX
   state), not the key flow's record (it also holds our injected states) */
#define GPIO01_IN    (*(volatile uint32_t *)0x01E26020u)
#define KEY_FLOW     ((int (*)(void *))0xC0098587u)              /* stock key flow control: dedupe, ack, -> UI */

#define WALK_ST    ((volatile uint32_t *)0x80001FF0u)            /* status for the DSP (hook.c WALK_ADDR) */
#define WALK_MAGIC 0x4B4C4157u

static uint8_t our_drop, rekey_pending, rel_wait, rel_posted;
uint32_t walk_cnt;                  /* debug (ZR): drops | keys << 8 | fails << 16 | watchdog releases << 24 */

static int phys_held(void) { return !((GPIO01_IN >> 7) & 1u); }

/* a PTT key event as the GPIO task posts it (c0161250): {src 0x0c, dst 0x210, ev 0xc01202, len 4, key 0x19, state} */
static void inject_ptt(int state)
{
    struct { uint16_t src, dst; uint32_t ev; uint16_t rsv, len; uint8_t key, st, pad[2]; } m;
    m.src = 0x0C; m.dst = 0x210; m.ev = 0x00C01202u; m.rsv = 0; m.len = 4;
    m.key = 0x19; m.st = (uint8_t)state; m.pad[0] = m.pad[1] = 0;
    KEY_FLOW(&m);
}

static void publish(void)
{
    uint32_t b = PTT_BAND() & 1u;
    WALK_ST[1] = (uint32_t)!phys_held() | (uint32_t)(DV_SUB(b) & 0xFFu) << 8 | (uint32_t)PTT_STATE(b) << 16
               | (uint32_t)(SM1 & 0xFFu) << 24;
    WALK_ST[2] = walk_cnt;
    WALK_ST[0] = WALK_MAGIC;
}

/* DSP request (cmd 0x60), DSP-control task */
void walk_msg(const volatile uint8_t *d)
{
    uint32_t b = PTT_BAND() & 1u;
    int held = phys_held();
    int tx = PTT_STATE(b) == 2 && DV_SUB(b) == 3;                 /* the radio is transmitting */
    int idle = PTT_STATE(b) == 0 && DV_SUB(b) < 3;                /* back in receive */
    uint16_t sm = SM1;
    if (tx) rekey_pending = 0;
    if (idle) our_drop = 0;
    switch (d[0]) {
    case 1:                                                      /* DROP */
        if (held && tx && sm == 10 && !our_drop) { our_drop = 1; inject_ptt(0); walk_cnt += 1u; }
        break;
    case 2:                                                      /* KEY */
        if (held && idle && (sm == 5 || sm == 6) && !rekey_pending) { rekey_pending = 1; inject_ptt(1); walk_cnt += 1u << 8; }
        break;
    case 4:                                                      /* FAIL */
        if (held && tx) inject_ptt(0);
        walk_cnt += 1u << 16;
        break;
    case 6:                                                      /* TALK */
        if (!held && tx) {
            if (++rel_wait >= 4 && !rel_posted) { rel_posted = 1; inject_ptt(0); walk_cnt += 1u << 24; }
        } else { rel_wait = 0; if (held) rel_posted = 0; }
        break;
    default:                                                     /* POLL / PERMIT (no beep yet) */
        break;
    }
    publish();
}

/* every other DSP message (callerid.c dmr_dsp_handler): keep the status fresh for the DSP */
void walk_publish(void) { publish(); }
