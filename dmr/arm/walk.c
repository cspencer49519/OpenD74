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
 * Stock beeps on digital channels: the DSP hook replaces / mutes the speaker AF there, which erased every stock beep
 * (key beeps, TOT, APRS, ours). The tone-on / tone-off handlers of this task (151, 152) are wrapped to count beeps in
 * shared RAM (BEEP_SEQ); the DSP then re-creates the beep from the stock tone list (0x80000480) after its override
 * (hook.c beep_poll, research/beep.md).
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

#define WALK_ST    ((volatile uint32_t *)0x80001FF0u)            /* status for the DSP (hook.c WALK_ADDR) */
#define WALK_MAGIC 0x4B4C4157u
#define BEEP_SEQ   (*(volatile uint32_t *)0x80001FFCu)           /* tone-on count | tone-off count << 16 (hook.c) */

#define MSG_ALLOC_W  ((int (*)(uint32_t, uint32_t, void **))0xc001c613u)   /* pool, size, &msg (waits) */
#define MSG_SEND_W   ((void (*)(uint32_t, void *))0xc001c4e5u)
#define MSG_DONE     ((void (*)(void))0xc001ada1u)
typedef uint64_t (*handler_t)(uint32_t, uint32_t, uint32_t, uint32_t);
#define H_TONE_ON  ((handler_t)0xc00c2d21u)                      /* 0xf30001: tone list -> 0x80000480, DSP tone on */
#define H_TONE_OFF ((handler_t)0xc00c2d33u)                      /* 0xf30101: DSP tone off */

/* stock beep ids (table 0xC0147E78): 0x2b = 50 ms 1397 Hz, 0x21 = 880 Hz short-long-short; neither is tied to a
   beep setting */
uint8_t walk_beep_permit = 0x2b;
uint8_t walk_beep_deny = 0x21;

static uint8_t our_drop, rekey_pending, rel_wait, rel_posted, sm_idle;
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

/* DSP-control task handlers 151 / 152 (wrapped): count stock beeps for the DSP */
uint64_t beep_on(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    uint64_t r = H_TONE_ON(a0, a1, a2, a3);
    BEEP_SEQ = (BEEP_SEQ & 0xFFFF0000u) | ((BEEP_SEQ + 1u) & 0xFFFFu);
    return r;
}
uint64_t beep_off(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    uint64_t r = H_TONE_OFF(a0, a1, a2, a3);
    BEEP_SEQ += 0x10000u;
    return r;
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
