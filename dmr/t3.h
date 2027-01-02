/*
 * DMR Tier III (ETSI TS 102 361-4) mobile station for the TH-D74 DSP project.
 *
 * Written against the RadioFoundry Tier III site (rdofradio --tier3, the Pi-Star hotspot configuration): one
 * duplex carrier, TS1 a dedicated TSCC, TS2 the only payload channel, so the radio never retunes. The site
 * requires registration; a registration with a talkgroup subscription (TRGT_ADR_CNTS 01) makes it carry that TG
 * from BrandMeister. Message layouts as the site's encoders (and 361-4 clause 7), all fields MSB first.
 *
 * This file is the PDU layer and the MS state machine only. The radio glue (when to key, which slot a burst goes
 * in, voice) is dsp/hook.c: it feeds good downlink CSBKs and TS2 Link Control in, asks t3_ms_poll() what to send,
 * and reports when a burst went out. Times are milliseconds on any free-running clock.
 *
 * Freestanding C99 (host + C674x).
 */
#ifndef T3_H
#define T3_H
#include <stdint.h>

/* CSBK opcodes */
#define T3_OP_ALOHA     25
#define T3_OP_AHOY      28      /* C_AHOY on the TSCC, P_AHOY on a payload channel */
#define T3_OP_RAND      31
#define T3_OP_ACKD      32      /* C_ACKD / C_NACKD / C_QACKD / C_WACKD */
#define T3_OP_ACKU      33      /* C_ACKU / C_NACKU (MS answer on the TSCC) */
#define T3_OP_P_ACKU    35      /* P_ACKU (MS answer on a payload channel) */
#define T3_OP_BCAST     40
#define T3_OP_MAINT     42
#define T3_OP_CLEAR     46
#define T3_OP_PV_GRANT  48
#define T3_OP_TV_GRANT  49
#define T3_OP_BTV_GRANT 50

/* gateway addresses */
#define T3_REGI    0xFFFEC6u
#define T3_TSI     0xFFFECAu
#define T3_ALLMSI  0xFFFED4u
#define T3_TATTSI  0xFFFED7u
#define T3_ALLMSIDL 0xFFFFFDu
#define T3_ALLMSIDZ 0xFFFFFEu
#define T3_ALLMSID 0xFFFFFFu

/* service kinds */
#define T3_SK_IND_VOICE 0
#define T3_SK_TG_VOICE  1
#define T3_SK_STATUS    7
#define T3_SK_REG       14
#define T3_SK_CANCEL    15

/* reasons */
#define T3_R_MS_ACCEPTED   0x44
#define T3_R_STATUS        0x47
#define T3_R_REG_ACCEPTED  0x62
#define T3_R_REG_SUBSCR    0x65
#define T3_R_NOT_SUPPORTED 0x20     /* from the TS; an MS refuses a service with 00h */
#define T3_R_NOT_REG       0x2D

#define T3_CRC_CSBK 0xA5A5u

/* state */
enum { T3_IDLE = 0, T3_ACCESS, T3_WAITING, T3_PAYLOAD };
/* what an access is for */
enum { T3_DO_NONE = 0, T3_DO_REG, T3_DO_GROUP, T3_DO_DEREG };
/* t3_ms_poll: what the radio should send */
enum { T3_TX_NONE = 0, T3_TX_TSCC, T3_TX_PAYLOAD };
/* t3_ms_ptt */
enum { T3_PTT_WAIT = 0, T3_PTT_TALK, T3_PTT_DENY };
/* result of the last access (t3_ms_t.result) */
enum { T3_RES_NONE = 0, T3_RES_OK, T3_RES_FAIL, T3_RES_NOANSWER };

typedef struct {
    /* configuration */
    uint32_t id;                 /* our DMR ID */
    uint32_t tg;                 /* the channel's target: a talkgroup (subscription, PTT target; 0 = none), or an ID */
    int      priv;               /* 1: tg is an ID, PTT makes a private call (no TG subscription) */
    uint32_t rnd;                /* xorshift state */
    uint32_t turn_ms;            /* extra time to wait for an answer: the radio's TX -> RX turnaround */
    /* the site, from C_ALOHA */
    int      have_aloha;
    uint16_t syscode;
    uint8_t  mask, sf, nrand, backoff, reg_req, active;
    uint32_t aloha_addr, aloha_ms;
    /* registration */
    int      reg;                /* registered (with reg_tg) */
    uint32_t reg_tg;
    int      due_reg;            /* a registration is due at due_reg_ms */
    uint32_t due_reg_ms;
    uint32_t mass_until;         /* a MassReg window is running: repeats before this are ignored */
    int      due_group;          /* PTT asked for a group call */
    /* access */
    int      state, cur, tries;
    uint8_t  pdu[10];            /* the current request */
    uint32_t next_ms;            /* no access before this (backoff) */
    uint32_t wait_until;         /* answer window / WAITING timeout */
    int      inflight;           /* handed out by t3_ms_poll, t3_ms_sent not called yet */
    int      result;
    uint8_t  reason;             /* reason of the last final answer */
    /* a solicited answer (C_ACKU / P_ACKU), sent before anything else */
    int      reply_n;            /* 0 none, else T3_TX_TSCC or T3_TX_PAYLOAD */
    uint8_t  reply[10];
    /* the followed call */
    uint32_t call_tg, call_src;
    int      call_ours, call_private, call_lcn;
    uint32_t call_ms, call_seen_ms;
    int      call_hang;          /* last TS2 LC was a terminator */
    int      call_voice;         /* TS2 voice heard since the grant */
    /* stats */
    uint32_t n_rx, n_aloha, n_sent, n_grant, n_clear, n_ahoy;
} t3_ms_t;

/* PDU layer */
uint16_t t3_crc16(const uint8_t *p, int n);                  /* CRC-CCITT as 361-1 B.3.8 (before the mask) */
void     t3_block(uint8_t b[12], const uint8_t pdu[10], uint16_t mask);   /* pdu + masked CRC */
int      t3_check(const uint8_t b[12], uint16_t mask);       /* 1 = CRC good */
uint32_t t3_get(const uint8_t *b, int pos, int n);           /* n bits at bit pos, MSB first */
void     t3_put(uint8_t *b, int pos, int n, uint32_t v);
void     t3_rand(uint8_t pdu[10], int so, int dep, int sk, uint32_t target, uint32_t source);
void     t3_ack(uint8_t pdu[10], int op, int ri, int reason, uint32_t target, uint32_t source);
void     t3_maint(uint8_t pdu[10], int kind, uint32_t target, uint32_t source);   /* P_MAINT (kind 0 DISCON) */
uint32_t t3_nwait_frames(int code);
uint32_t t3_backoff_frames(int code);
uint32_t t3_reg_window_ms(int w);

/* MS */
void t3_ms_init(t3_ms_t *m, uint32_t id, uint32_t tg, uint32_t seed);
/* channel changed (target, private call): registers again if the subscription differs */
void t3_ms_set_target(t3_ms_t *m, uint32_t tg, int priv, uint32_t now);
/* a good downlink CSBK (dt 3): lcn 0 = TS1 (the TSCC), 1 = TS2 */
void t3_ms_rx(t3_ms_t *m, const uint8_t *pdu, int lcn, uint32_t now);
/* TS2 Link Control: dt 1 Voice LC header, 2 Terminator with LC; voice = 1 for a voice burst (dst/src unused) */
void t3_ms_lc(t3_ms_t *m, int dt, int flco, uint32_t dst, uint32_t src, uint32_t now);
void t3_ms_voice(t3_ms_t *m, uint32_t now);
/* what to send now: T3_TX_TSCC (out in the next TSCC inbound slot), T3_TX_PAYLOAD (TS2 inbound) or T3_TX_NONE */
int  t3_ms_poll(t3_ms_t *m, uint32_t now, uint8_t out[10]);
void t3_ms_sent(t3_ms_t *m, uint32_t now);                   /* the polled burst is on the air (radio back on RX) */
void t3_ms_unsent(t3_ms_t *m, uint32_t now);                 /* the radio could not send it: try again later */
int  t3_ms_ptt(t3_ms_t *m, uint32_t now);                    /* PTT pressed: T3_PTT_TALK / _WAIT / _DENY */
void t3_ms_ptt_up(t3_ms_t *m);                               /* PTT released before a grant: cancel the request */
int  t3_ms_talk(const t3_ms_t *m);                           /* a grant for our call: key on TS2 */
void t3_ms_tick(t3_ms_t *m, uint32_t now);                   /* timers (call at least every 100 ms) */

#endif
