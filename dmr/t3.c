/*
 * DMR Tier III mobile station: PDU layer and state machine (see t3.h).
 *
 * Follows 361-4 as the RadioFoundry site implements it (its MS engine rust/src/t3ms.rs was the reference for the
 * random access rules): slotted Aloha on the TSCC inbound, NWait + 1 frames for an answer, a random retry within
 * Backoff frames, 6 tries; a solicited answer (C_ACKU) goes at once. Independent C rewrite.
 *
 * Differences forced by the TH-D74 (half duplex, slow key-up): it cannot read the AT bit of the very slot it
 * sends in (it is already transmitting), so it checks only the Aloha's Mask and Service Function; and it is deaf
 * while keyed, so the answer window gets turn_ms more.
 */
#include "t3.h"

#define FRAME_MS   60u
#define TRIES      6
#define WAIT_MS    30000u        /* after C_WACKD / C_QACKD */
#define CALL_IDLE_MS 6000u       /* a followed call with no TS2 activity and no late-entry grant: over */
#define CALL_MAX_MS  330000u     /* the site's 300 s call timer + margin */
#define HANG_MS    3000u
#define REG_RETRY_MS 20000u      /* a failed registration is tried again after this */

#define AFTER(a, b) ((int32_t)((a) - (b)) >= 0)

/* ---------------- PDU layer ---------------- */
uint16_t t3_crc16(const uint8_t *p, int n)
{
    uint16_t c = 0;
    int i, k;
    for (i = 0; i < n; i++) {
        c ^= (uint16_t)(p[i] << 8);
        for (k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return (uint16_t)~c;
}

void t3_block(uint8_t b[12], const uint8_t pdu[10], uint16_t mask)
{
    int i;
    uint16_t c = (uint16_t)(t3_crc16(pdu, 10) ^ mask);
    for (i = 0; i < 10; i++) b[i] = pdu[i];
    b[10] = (uint8_t)(c >> 8); b[11] = (uint8_t)c;
}

int t3_check(const uint8_t b[12], uint16_t mask)
{
    uint16_t c = (uint16_t)(t3_crc16(b, 10) ^ mask);
    return b[10] == (uint8_t)(c >> 8) && b[11] == (uint8_t)c;
}

uint32_t t3_get(const uint8_t *b, int pos, int n)
{
    uint32_t v = 0;
    int i;
    for (i = 0; i < n; i++, pos++) v = v << 1 | (uint32_t)((b[pos >> 3] >> (7 - (pos & 7))) & 1);
    return v;
}

void t3_put(uint8_t *b, int pos, int n, uint32_t v)
{
    int i;
    for (i = n - 1; i >= 0; i--, pos++) {
        uint8_t bit = (uint8_t)(0x80 >> (pos & 7));
        if (v >> i & 1) b[pos >> 3] |= bit; else b[pos >> 3] &= (uint8_t)~bit;
    }
}

static void head(uint8_t pdu[10], int op)
{
    int i;
    for (i = 0; i < 10; i++) pdu[i] = 0;
    pdu[0] = (uint8_t)(0x80 | (op & 0x3F));          /* LB 1, PF 0, CSBKO; FID 0 */
}

/* C_RAND: Service_Options(7) Proxy(1) dep(4) Service_Kind(4) Target(24) Source(24) */
void t3_rand(uint8_t pdu[10], int so, int dep, int sk, uint32_t target, uint32_t source)
{
    head(pdu, T3_OP_RAND);
    t3_put(pdu, 16, 7, (uint32_t)so); t3_put(pdu, 24, 4, (uint32_t)dep); t3_put(pdu, 28, 4, (uint32_t)sk);
    t3_put(pdu, 32, 24, target); t3_put(pdu, 56, 24, source);
}

/* C_ACKD / C_ACKU / P_ACKU: Response_Info(7) Reason(8) res(1) Target(24) Source(24) */
void t3_ack(uint8_t pdu[10], int op, int ri, int reason, uint32_t target, uint32_t source)
{
    head(pdu, op);
    t3_put(pdu, 16, 7, (uint32_t)ri); t3_put(pdu, 23, 8, (uint32_t)reason);
    t3_put(pdu, 32, 24, target); t3_put(pdu, 56, 24, source);
}

/* P_MAINT: res(12) Maint_Kind(3) res(1) Target(24) Source(24) */
void t3_maint(uint8_t pdu[10], int kind, uint32_t target, uint32_t source)
{
    head(pdu, T3_OP_MAINT);
    t3_put(pdu, 28, 3, (uint32_t)kind);
    t3_put(pdu, 32, 24, target); t3_put(pdu, 56, 24, source);
}

uint32_t t3_nwait_frames(int code)
{
    return code <= 13 ? (uint32_t)code : code == 14 ? 15u : 24u;
}

uint32_t t3_backoff_frames(int code)
{
    static const uint8_t t[16] = { 1, 1, 2, 3, 4, 5, 8, 11, 15, 20, 26, 33, 41, 50, 70, 100 };
    return t[code & 15];
}

uint32_t t3_reg_window_ms(int w)
{
    static const uint32_t t[16] = { 0, 500, 1000, 2000, 5000, 10000, 20000, 30000, 100000, 300000, 1000000,
                                    3000000, 10000000, 30000000, 100000000, 200000000 };
    return t[w & 15];
}

/* ---------------- MS ---------------- */
static uint32_t rnd(t3_ms_t *m)
{
    uint32_t x = m->rnd ? m->rnd : 0x9E3779B9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return m->rnd = x;
}

void t3_ms_init(t3_ms_t *m, uint32_t id, uint32_t tg, uint32_t seed)
{
    uint8_t *p = (uint8_t *)m;
    unsigned i;
    for (i = 0; i < sizeof *m; i++) p[i] = 0;
    m->id = id & 0xFFFFFFu; m->tg = tg & 0xFFFFFFu;
    m->rnd = seed ^ id ^ 0xA5A5F00Du;
    m->turn_ms = 200;
    m->due_reg = 1;                                  /* registration is required: as soon as an Aloha is heard */
}

static int is_allcall(uint32_t a)
{
    return a == T3_ALLMSID || a == T3_ALLMSIDL || a == T3_ALLMSIDZ;
}

static void leave_call(t3_ms_t *m)
{
    m->state = T3_IDLE;
    m->call_tg = m->call_src = 0; m->call_ours = m->call_private = 0;
    m->call_hang = m->call_voice = 0;
}

static void done(t3_ms_t *m, int res, int reason)
{
    m->result = res; m->reason = (uint8_t)reason;
    if (m->cur == T3_DO_GROUP) m->due_group = 0;
    m->cur = T3_DO_NONE; m->tries = 0; m->inflight = 0;
    if (m->state == T3_ACCESS || m->state == T3_WAITING) m->state = T3_IDLE;
}

static uint32_t subscr(const t3_ms_t *m) { return m->priv ? 0 : m->tg; }   /* the TG registered with */

void t3_ms_set_target(t3_ms_t *m, uint32_t tg, int priv, uint32_t now)
{
    tg &= 0xFFFFFFu; priv = !!priv;
    if (tg == m->tg && priv == m->priv) return;
    m->tg = tg; m->priv = priv;
    if (m->reg_tg != subscr(m) || !m->reg) { m->due_reg = 1; m->due_reg_ms = now; }
}

/* the Aloha's Mask and Service Function invite this access (361-4 6.2.1.1.1, table 6.1) */
static int invited(const t3_ms_t *m)
{
    uint32_t k = m->mask > 24 ? 24 : m->mask, bits = k ? (1u << k) - 1u : 0;
    int reg = m->cur == T3_DO_REG || m->cur == T3_DO_DEREG, payload = m->cur == T3_DO_GROUP;
    if ((m->id ^ m->aloha_addr) & bits) return 0;
    switch (m->sf & 3) {
    case 0: return 1;
    case 1: return reg || payload;
    case 2: return reg || !payload;
    default: return reg;
    }
}

static void start(t3_ms_t *m, int what)
{
    m->cur = what; m->tries = 0; m->state = T3_ACCESS; m->inflight = 0; m->result = T3_RES_NONE;
    if (what == T3_DO_REG) {
        /* with the channel's TG as the subscription (TRGT_ADR_CNTS 01); without one, the subscription ADRNULL, which
           removes an earlier one: a plain registration (to the syscode) keeps it on the site, which then goes on
           carrying that TG (2027-01-02: TG 91 kept coming to the parrot channel) */
        t3_rand(m->pdu, 0x01, 1 << 2, T3_SK_REG, subscr(m), m->id);
        m->due_reg = 0;
    } else if (what == T3_DO_DEREG) {
        t3_rand(m->pdu, 0x00, 0, T3_SK_REG, m->syscode, m->id);
    } else {
        t3_rand(m->pdu, 0x00, 0, m->priv ? T3_SK_IND_VOICE : T3_SK_TG_VOICE, m->tg, m->id);
    }
}

static void reply(t3_ms_t *m, int where, int op, int reason, uint32_t target)
{
    t3_ack(m->reply, op, 0, reason, target, m->id);
    m->reply_n = where;
}

static void follow(t3_ms_t *m, uint32_t tg, uint32_t src, int lcn, int ours, int priv, uint32_t now)
{
    if (m->state != T3_PAYLOAD || m->call_tg != tg) { m->call_hang = 0; m->call_voice = 0; m->call_ms = now; }
    m->state = T3_PAYLOAD;
    m->call_tg = tg; m->call_src = src; m->call_lcn = lcn; m->call_ours = ours; m->call_private = priv;
    m->call_seen_ms = now;
}

static void on_ack(t3_ms_t *m, const uint8_t *p, uint32_t now)
{
    int reason = (int)t3_get(p, 23, 8), type = reason >> 6;
    uint32_t target = t3_get(p, 32, 24);
    if (target != m->id && !(m->cur == T3_DO_REG && target == T3_TATTSI)) return;
    if (m->state != T3_ACCESS && m->state != T3_WAITING) return;   /* a repeat of an answer already taken */
    if (type == 2 || type == 3) {                    /* QACK / WACK: the site works on it */
        m->state = T3_WAITING; m->wait_until = now + WAIT_MS; m->inflight = 0;
        return;
    }
    if (m->cur == T3_DO_REG) {
        if (type == 1) { m->reg = 1; m->reg_tg = subscr(m); done(m, T3_RES_OK, reason); }
        else { m->reg = 0; done(m, T3_RES_FAIL, reason); m->due_reg = 1; m->due_reg_ms = now + REG_RETRY_MS; }
    } else if (m->cur == T3_DO_DEREG) {
        m->reg = 0; done(m, T3_RES_OK, reason);
    } else if (m->cur == T3_DO_GROUP) {
        if (type == 0 && reason == T3_R_NOT_REG) {
            /* the site lost our record: register, then ask again (the PTT request stays due) */
            m->reg = 0; m->cur = T3_DO_NONE; m->state = T3_IDLE; m->tries = 0;
            m->due_reg = 1; m->due_reg_ms = now;
            return;
        }
        done(m, type == 1 ? T3_RES_OK : T3_RES_FAIL, reason);
    }
}

static void on_ahoy(t3_ms_t *m, const uint8_t *p, int lcn, uint32_t now)
{
    int skf = (int)t3_get(p, 23, 1), sk = (int)t3_get(p, 28, 4), so = (int)t3_get(p, 16, 7);
    uint32_t target = t3_get(p, 32, 24), src = t3_get(p, 56, 24);
    (void)now;
    if (target != m->id) return;
    m->n_ahoy++;
    if (lcn) {                                       /* P_AHOY on the payload channel: P_ACKU to its source */
        reply(m, T3_TX_PAYLOAD, T3_OP_P_ACKU, T3_R_MS_ACCEPTED, src);
        return;
    }
    if (sk == T3_SK_CANCEL) return;
    if (sk == T3_SK_REG && !skf && src == T3_TSI) { reply(m, T3_TX_TSCC, T3_OP_ACKU, T3_R_MS_ACCEPTED, T3_TSI); return; }
    if (sk == T3_SK_IND_VOICE && !skf) { reply(m, T3_TX_TSCC, T3_OP_ACKU, T3_R_MS_ACCEPTED, src); return; }
    if (sk == T3_SK_STATUS) {
        int status = so << 2 | (int)t3_get(p, 26, 2);
        reply(m, T3_TX_TSCC, T3_OP_ACKU, status == 127 ? T3_R_STATUS : T3_R_MS_ACCEPTED, src);
        return;
    }
    /* authentication, stun, short data and the rest: not supported (C_NACKU, reason 00h) */
    reply(m, T3_TX_TSCC, T3_OP_ACKU, 0x00, src);
}

void t3_ms_rx(t3_ms_t *m, const uint8_t *p, int lcn, uint32_t now)
{
    int op = p[0] & 0x3F;
    if (p[1] != 0) return;                           /* FID: standard only */
    m->n_rx++;
    switch (op) {
    case T3_OP_ALOHA:
        if (lcn || (t3_get(p, 40, 16) & 3u) == 0) break;  /* not the TSCC's, or no valid C_SYScode (PAR 00 reserved) */
        m->have_aloha = 1; m->n_aloha++; m->aloha_ms = now;
        /* res(1) TSCCAS(1) Site_Sync(1) Version(3) Offset(1) Active_Connection(1) Mask(5) Service_Function(2)
           NRand_Wait(4) Reg(1) Backoff(4) C_SYScode(16) MS_Address(24) */
        m->active = (uint8_t)t3_get(p, 23, 1);
        m->mask = (uint8_t)t3_get(p, 24, 5); m->sf = (uint8_t)t3_get(p, 29, 2);
        m->nrand = (uint8_t)t3_get(p, 31, 4); m->reg_req = (uint8_t)t3_get(p, 35, 1);
        m->backoff = (uint8_t)t3_get(p, 36, 4); m->syscode = (uint16_t)t3_get(p, 40, 16);
        m->aloha_addr = t3_get(p, 56, 24);
        break;
    case T3_OP_ACKD:
        on_ack(m, p, now);
        break;
    case T3_OP_AHOY:
        on_ahoy(m, p, lcn, now);
        break;
    case T3_OP_BCAST:
        if (t3_get(p, 16, 5) == 4) {                 /* MassReg: Parms1 = Reg_Window(4) << 5 | Mask(5) */
            uint32_t parms1 = t3_get(p, 21, 14), k = parms1 & 31, w = parms1 >> 5 & 15, addr = t3_get(p, 56, 24);
            uint32_t bits = k >= 24 ? 0xFFFFFFu : k ? (1u << k) - 1u : 0;
            if ((addr ^ m->id) & bits) break;
            if (!w) { m->mass_until = now; if (m->reg) m->due_reg = 0; break; }
            if (m->mass_until && !AFTER(now, m->mass_until)) break;      /* a repeat inside the window */
            m->mass_until = now + t3_reg_window_ms((int)w);
            m->due_reg = 1; m->due_reg_ms = now + rnd(m) % t3_reg_window_ms((int)w);
        }
        break;
    case T3_OP_PV_GRANT:
    case T3_OP_TV_GRANT:
    case T3_OP_BTV_GRANT: {
        uint32_t target = t3_get(p, 32, 24), src = t3_get(p, 56, 24);
        int ln = (int)t3_get(p, 28, 1);
        m->n_grant++;
        if (op == T3_OP_PV_GRANT) {
            if (m->cur == T3_DO_GROUP && m->priv && (m->state == T3_ACCESS || m->state == T3_WAITING)
                && target == m->tg && src == m->id) {
                done(m, T3_RES_OK, 0);                   /* our private call */
                follow(m, target, src, ln, 1, 1, now);
            } else if (m->state == T3_PAYLOAD && m->call_private && target == m->call_tg && src == m->call_src) {
                m->call_seen_ms = now;                   /* its repeat */
            } else if (target == m->id || src == m->id) {
                follow(m, target, src, ln, src == m->id, 1, now);    /* a call to us (the parrot's playback) */
            }
            break;
        }
        if (m->priv) break;                              /* a private-call channel follows no group calls */
        if ((m->cur == T3_DO_GROUP && (m->state == T3_ACCESS || m->state == T3_WAITING) && target == m->tg)) {
            done(m, T3_RES_OK, 0);
            follow(m, target, src, ln, 1, 0, now);
        } else if (m->state == T3_PAYLOAD && target == m->call_tg) {
            m->call_seen_ms = now;                   /* late-entry repeat of the followed call */
            if (src != m->id && !m->call_hang) m->call_src = src;
        } else if ((m->state == T3_IDLE || m->state == T3_PAYLOAD) && ((m->tg && target == m->tg) || is_allcall(target))) {
            follow(m, target, src, ln, 0, 0, now);
        }
        break;
    }
    case T3_OP_CLEAR:
        m->n_clear++;
        if (m->state == T3_PAYLOAD && lcn == m->call_lcn) leave_call(m);
        break;
    default:
        break;
    }
}

void t3_ms_lc(t3_ms_t *m, int dt, int flco, uint32_t dst, uint32_t src, uint32_t now)
{
    (void)flco;
    if (m->state != T3_PAYLOAD) return;
    m->call_seen_ms = now;
    if (dst == m->call_tg && src) m->call_src = src;
    m->call_hang = dt == 2;
    if (dt == 1) m->call_voice = 1;
}

void t3_ms_voice(t3_ms_t *m, uint32_t now)
{
    if (m->state != T3_PAYLOAD) return;
    m->call_seen_ms = now; m->call_hang = 0; m->call_voice = 1;
}

void t3_ms_tick(t3_ms_t *m, uint32_t now)
{
    if (m->state == T3_PAYLOAD && (AFTER(now, m->call_seen_ms + CALL_IDLE_MS) || AFTER(now, m->call_ms + CALL_MAX_MS)))
        leave_call(m);
    if (m->state == T3_WAITING && AFTER(now, m->wait_until)) done(m, T3_RES_NOANSWER, 0);
}

int t3_ms_poll(t3_ms_t *m, uint32_t now, uint8_t out[10])
{
    int i;
    t3_ms_tick(m, now);
    if (m->inflight) return T3_TX_NONE;
    if (m->reply_n) {
        int w = m->reply_n;
        for (i = 0; i < 10; i++) out[i] = m->reply[i];
        m->reply_n = 0;
        return w;                                    /* no t3_ms_sent needed: an answer is not waited on */
    }
    if (!m->have_aloha) return T3_TX_NONE;
    if (m->state == T3_IDLE || m->state == T3_PAYLOAD) {
        /* registration also while only listening to a call (the TSCC is the other slot): on a busy talkgroup the
           channel may never be idle (2027-01-01: a new ID stayed unregistered while following TG 91) */
        if (m->due_reg && AFTER(now, m->due_reg_ms) && (m->state == T3_IDLE || !m->call_ours)) start(m, T3_DO_REG);
        else if (m->due_group && m->reg && m->state == T3_IDLE) start(m, T3_DO_GROUP);
        else if (m->due_group && m->reg && m->state == T3_PAYLOAD && m->call_tg != m->tg) { leave_call(m); start(m, T3_DO_GROUP); }
        else return T3_TX_NONE;
        m->next_ms = now;
    }
    if (m->state != T3_ACCESS) return T3_TX_NONE;
    if (m->tries) {
        if (!AFTER(now, m->wait_until)) return T3_TX_NONE;          /* the answer window is open */
        if (m->tries >= TRIES) { done(m, T3_RES_NOANSWER, 0); if (m->cur == T3_DO_NONE && !m->reg) { m->due_reg = 1; m->due_reg_ms = now + REG_RETRY_MS; } return T3_TX_NONE; }
        if (!AFTER(now, m->next_ms)) return T3_TX_NONE;
    }
    if (!invited(m)) return T3_TX_NONE;
    for (i = 0; i < 10; i++) out[i] = m->pdu[i];
    m->inflight = 1;
    return T3_TX_TSCC;
}

void t3_ms_sent(t3_ms_t *m, uint32_t now)
{
    if (!m->inflight) return;
    m->inflight = 0; m->tries++; m->n_sent++;
    m->wait_until = now + (t3_nwait_frames(m->nrand) + 2u) * FRAME_MS + m->turn_ms;
    m->next_ms = m->wait_until + (1u + rnd(m) % t3_backoff_frames(m->backoff)) * FRAME_MS;
}

void t3_ms_unsent(t3_ms_t *m, uint32_t now)
{
    if (!m->inflight) return;
    m->inflight = 0;
    m->next_ms = now + (1u + rnd(m) % t3_backoff_frames(m->backoff)) * FRAME_MS;
    if (!m->tries) { m->tries = 1; m->wait_until = now; }
}

int t3_ms_ptt(t3_ms_t *m, uint32_t now)
{
    if (!m->tg) return T3_PTT_DENY;
    if (m->priv) {
        if (m->state == T3_PAYLOAD && m->call_private && m->call_ours && m->call_tg == m->tg) {
            if (!m->call_voice) return T3_PTT_TALK;                          /* just granted */
            if (m->call_hang && !AFTER(now, m->call_seen_ms + HANG_MS)) return T3_PTT_TALK;
        }
        if (m->state == T3_PAYLOAD && m->call_voice && !m->call_hang) return T3_PTT_DENY;   /* a call to us is on */
    } else if (m->state == T3_PAYLOAD && m->call_tg == m->tg && !m->call_private) {
        /* our call, or our TG in its hang time: talk without a new request (the site takes a key-up in hang) */
        if (m->call_ours && !m->call_voice) return T3_PTT_TALK;
        if (m->call_hang && !AFTER(now, m->call_seen_ms + HANG_MS)) { m->call_ours = 1; return T3_PTT_TALK; }
        if (!m->call_hang) return T3_PTT_DENY;       /* someone is talking */
    }
    if (m->cur == T3_DO_GROUP) return T3_PTT_WAIT;
    m->due_group = 1;
    m->result = T3_RES_NONE;
    return T3_PTT_WAIT;
}

void t3_ms_ptt_up(t3_ms_t *m)
{
    m->due_group = 0;
    if (m->cur == T3_DO_GROUP && !m->inflight) done(m, T3_RES_NONE, 0);
}

int t3_ms_talk(const t3_ms_t *m)
{
    return m->state == T3_PAYLOAD && m->call_ours && m->call_tg == m->tg;
}
