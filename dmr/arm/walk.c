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
 *   PERMIT the downlink answered: talk-permit beep; FAIL also beeps (deny). Stock beep requests (0xd10001 to the audio
 *         task 0xd) from the UI's message pool with src = UI, so the "beep done" reply lands in the UI (a reply to this
 *         task is a fatal unknown event: froze the radio). The beep request also powers the speaker amplifier.
 *
 * Stock beeps on digital channels: while the stock DSP plays a beep, its speaker channel is the beep alone and the
 * DSP hook leaves it as it is (hook.c STOCK_TONE_ON, research/beep_mix_dstar.md).
 *
 * Learned on the way (research/tx_rekey.md): ending TX at DSP-control-task level keeps band A's receive audio off
 * (the radio task still thinks it transmits), and its "key-down done" reply in that state rebooted the radio; going
 * around the UI to the radio task hung the UI.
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

#define BAND_CLASS(d) (*(volatile uint8_t *)(0xC235D3C8u + (d) * 0x14u + 2u))   /* by display band 0 = A: 3 DV, 2 DR */
#define KEYREC_PTT   (*(volatile uint8_t *)0xC235A221u)         /* key flow: last state of key 0x19 */
#define TICK         (*(volatile const uint32_t *)0x01F0D010u)  /* free-running timer, ~89 MHz */
#define T3_MAX_TICKS (89000u * 800u)                            /* an unprompted Tier III key-up: 800 ms at most */
int ui_t3(uint32_t band);                                        /* ui.c: display band's channel is Tier III */

#define WALK_ST    ((volatile uint32_t *)0x80001FF0u)            /* status for the DSP (hook.c WALK_ADDR) */
#define WALK_MAGIC 0x4B4C4157u

#define MSG_ALLOC_W  ((int (*)(uint32_t, uint32_t, void **))0xc001c613u)   /* pool, size, &msg (waits) */
#define MSG_SEND_W   ((void (*)(uint32_t, void *))0xc001c4e5u)
#define MSG_DONE     ((void (*)(void))0xc001ada1u)

/* stock beep ids (table 0xC0147E78): 0x2b = 50 ms 1397 Hz, 0x21 = 880 Hz short-long-short; neither is tied to a
   beep setting */
uint8_t walk_beep_permit = 0x2b;
uint8_t walk_beep_deny = 0x21;

static uint8_t our_drop, rekey_pending, rel_wait, rel_posted, sm_idle;
uint32_t walk_cnt;                  /* debug (ZR): drops | keys << 8 | fails << 16 | watchdog releases << 24 */
/* DMR Tier III (dsp t3.c): the radio keys by itself for one CSBK (a registration, an answer to the site): T3KEY
   presses PTT when nobody holds the button, the radio is idle and the PTT band's channel is the Tier III one the DSP
   names; T3DROP releases it once the burst is out. A key-up of ours never lasts past T3_MAX_TICKS, whatever the DSP
   does (checked on every DSP message) */
static uint8_t t3_keyed;            /* 1 = we pressed, 2 = we released, waiting for receive */
static uint32_t t3_tick;
uint32_t t3_cnt;                    /* debug: keys | drops << 8 | refused << 16 | watchdog << 24 */

static void inject_ptt(int state);
static int phys_held(void);
static void t3_guard(void)
{
    uint32_t b = PTT_BAND() & 1u;
    if (t3_keyed && phys_held()) t3_keyed = 0;      /* the user holds PTT: the key-up is theirs (no watchdog, no drop) */
    int tx = PTT_STATE(b) == 2 && DV_SUB(b) == 3, idle = PTT_STATE(b) == 0 && DV_SUB(b) < 3;
    if (t3_keyed == 1 && TICK - t3_tick > T3_MAX_TICKS) { inject_ptt(0); t3_keyed = 2; t3_tick = TICK; t3_cnt += 1u << 24; }
    else if (t3_keyed == 2 && (idle || TICK - t3_tick > T3_MAX_TICKS)) t3_keyed = 0;
    (void)tx;
}

static int phys_held(void) { return !((GPIO01_IN >> 7) & 1u); }

/* a PTT key event as the GPIO task posts it (c0161250): {src 0x0c, dst 0x210, ev 0xc01202, len 4, key 0x19, state} */
static void inject_ptt(int state)
{
    struct { uint16_t src, dst; uint32_t ev; uint16_t rsv, len; uint8_t key, st, pad[2]; } m;
    m.src = 0x0C; m.dst = 0x210; m.ev = 0x00C01202u; m.rsv = 0; m.len = 4;
    m.key = 0x19; m.st = (uint8_t)state; m.pad[0] = m.pad[1] = 0;
    KEY_FLOW(&m);
}

/* stock beep request as the UI makes it, from the UI's pool (works from any task: ui.c page_to_aprs does the same) */
static void stock_beep(uint8_t id)
{
    uint8_t *b = 0;
    MSG_ALLOC_W(0x10, 16, (void **)&b); MSG_DONE();
    if (!b || b == (uint8_t *)-1) return;
    *(uint16_t *)b = 0x10; *(uint16_t *)(b + 2) = 0xD; *(uint32_t *)(b + 4) = 0x00D10001u;
    *(uint16_t *)(b + 8) = 0; *(uint16_t *)(b + 10) = 4;
    b[12] = id; b[13] = b[14] = b[15] = 0;
    MSG_SEND_W(0xD, b); MSG_DONE();
}

static void publish(void)
{
    t3_guard();
    uint32_t b = PTT_BAND() & 1u;
    /* back in receive: a new key-up may be dropped again. Cleared here too, not only in walk_msg: a Tier III PTT
       released while waiting for a grant sends no message afterwards, and a stale flag refused every later drop
       (2027-01-02: the radio stayed keyed, deaf to the site's answer) */
    if (PTT_STATE(b) == 0 && DV_SUB(b) < 3) our_drop = 0;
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
    /* slot 1 back in receive: 5 / 6 in dual band; in single band the other receiver is off and it rests in 2 (stock
       takes a key-up there too). 2 is also passed through on the way to 4..6, so it must last a few requests (20 ms) */
    sm_idle = sm == 2 ? (uint8_t)(sm_idle < 4 ? sm_idle + 1 : 4) : 0;
    if (tx) rekey_pending = 0;
    if (idle) our_drop = 0;
    switch (d[0]) {
    case 1:                                                      /* DROP */
        if (held && tx && sm == 10 && !our_drop) { our_drop = 1; inject_ptt(0); walk_cnt += 1u; }
        break;
    case 2:                                                      /* KEY */
        if (held && idle && (sm == 5 || sm == 6 || sm_idle >= 3) && !rekey_pending) { rekey_pending = 1; inject_ptt(1); walk_cnt += 1u << 8; }
        break;
    case 3:                                                      /* PERMIT */
        if (held) stock_beep(walk_beep_permit);
        break;
    case 4:                                                      /* FAIL */
        if (held && tx) inject_ptt(0);
        if (held) stock_beep(walk_beep_deny);
        walk_cnt += 1u << 16;
        break;
    case 7: {                                                    /* T3KEY {_, _, band (display, 0 = A)} */
        uint32_t disp = (PTT_BAND() & 3u) == 1u ? 0u : 1u;
        uint8_t cls = BAND_CLASS(disp);
        if (!held && idle && (sm == 5 || sm == 6 || sm_idle >= 3) && !t3_keyed && disp == (d[3] & 1u)
            && (cls == 2 || cls == 3) && ui_t3(disp)) {
            if (KEYREC_PTT) inject_ptt(0);                       /* key record still "pressed": resync */
            t3_keyed = 1; t3_tick = TICK; inject_ptt(1); t3_cnt += 1u;
        } else if (!t3_keyed) t3_cnt += 1u << 16;
        break;
    }
    case 8:                                                      /* T3DROP */
        if (t3_keyed == 1 && !held) { inject_ptt(0); t3_keyed = 2; t3_tick = TICK; t3_cnt += 1u << 8; }
        break;
    case 6:                                                      /* TALK */
        if (!held && tx) {
            if (++rel_wait >= 4 && !rel_posted) { rel_posted = 1; inject_ptt(0); walk_cnt += 1u << 24; }
        } else { rel_wait = 0; if (held) rel_posted = 0; }
        break;
    default:                                                     /* POLL */
        break;
    }
    publish();
}

/* every other DSP message (callerid.c dmr_dsp_handler): keep the status fresh for the DSP */
void walk_publish(void) { publish(); }
