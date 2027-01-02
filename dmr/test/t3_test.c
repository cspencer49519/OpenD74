/* DMR Tier III MS (dmr/t3.c) host test: PDU vectors from the RadioFoundry site's encoders and test suite
 * (rust/src/t3pdu.rs, t3spec_site.rs), then scripted exchanges with the site's messages.
 * ID 1234567 (12D687h) is that test suite's placeholder ID.      ./t3_test  -> "t3_test: PASS" */
#include <stdio.h>
#include <string.h>
#include "../t3.h"
#include "../dmr_tx.h"
#include "../dmr_rx.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

#define ID 0x12D687u

static void hex(const char *h, uint8_t *b, int n)
{
    int i;
    for (i = 0; i < n; i++) { unsigned v; sscanf(h + 2 * i, "%2x", &v); b[i] = (uint8_t)v; }
}

static int eq(const uint8_t *a, const char *h)
{
    uint8_t b[10];
    hex(h, b, 10);
    return !memcmp(a, b, 10);
}

static void crc_is(const char *pdu, unsigned want)
{
    uint8_t p[10], b[12];
    hex(pdu, p, 10);
    t3_block(b, p, T3_CRC_CSBK);
    CHECK((unsigned)(b[10] << 8 | b[11]) == want, "CRC of %s = %02X%02X, want %04X", pdu, b[10], b[11], want);
    CHECK(t3_check(b, T3_CRC_CSBK), "check %s", pdu);
    b[3] ^= 1;
    CHECK(!t3_check(b, T3_CRC_CSBK), "bad CRC passes %s", pdu);
}

static uint8_t got[12];
static int got_n;
static void on_csbk(void *ctx, int dt, const uint8_t b[12]) { (void)ctx; (void)dt; memcpy(got, b, 12); got_n++; }

/* a CSBK through dmr_tx (the wake-up phase with t->pdu) and back through dmr_rx_bits, with bit errors in the
   BPTC info field: positions are deinterleaved-matrix bits, one per row / column is corrected */
static int csbk_roundtrip(const char *h, const int *flip, int nflip)
{
    static dmr_rx_t r;
    dmr_tx_t t;
    uint8_t pdu[10], b[33];
    int i;
    hex(h, pdu, 10);
    memset(&t, 0, sizeof t);
    t.src = ID; t.cc = 1; t.dup = 1; t.n_wake = 1; t.pdu = pdu; t.csbk_only = 1;
    dmr_tx_start(&t);
    CHECK(dmr_tx_next_burst(&t, b) == DMR_TX_WAKE && t.phase == DMR_TX_DONE, "one CSBK, then done");
    for (i = 0; i < nflip; i++) {
        int a = flip[i], j = (a * 181) % 196, pos = j < 98 ? j : j + 68;     /* deinterleaved bit a -> burst bit */
        b[pos >> 3] ^= (uint8_t)(0x80 >> (pos & 7));
    }
    dmr_rx_init(&r, 0, 0, 0);
    r.csbk_cb = on_csbk;
    got_n = 0;
    dmr_rx_bits(&r, b, 0, 0);
    return got_n == 1 && !memcmp(got, pdu, 10);
}

/* PV_GRANT / TV_GRANT chan 21 LCN 1 */
static void head_grant(uint8_t p[10], int op, uint32_t target, uint32_t source)
{
    t3_ack(p, T3_OP_ACKD, 0, 0, 0, 0);
    p[0] = (uint8_t)(0x80 | op);
    t3_put(p, 16, 12, 21); t3_put(p, 28, 1, 1); t3_put(p, 29, 3, 0);
    t3_put(p, 32, 24, target); t3_put(p, 56, 24, source);
}

static void rx(t3_ms_t *m, const char *h, int lcn, uint32_t now)
{
    uint8_t p[10];
    hex(h, p, 10);
    t3_ms_rx(m, p, lcn, now);
}

#define ALOHA_HS "99001000D3D017000000"      /* the hotspot site (huge, NET 1, site 5) */

/* the site's Aloha: Version 4, AC 0, Mask 0, SF 0, NRand_Wait 6, Reg 1, Backoff 3, syscode D017 */
static void aloha(t3_ms_t *m, uint32_t now) { rx(m, ALOHA_HS, 0, now); }

/* run until the MS wants to send, as the radio would (one poll per 60 ms frame); returns the time it sent */
static uint32_t until_send(t3_ms_t *m, uint32_t now, uint8_t out[10], int *kind, uint32_t limit)
{
    uint32_t t;
    for (t = now; t < now + limit; t += 60) {
        if (t % 240 == 0) aloha(m, t);
        *kind = t3_ms_poll(m, t, out);
        if (*kind) return t;
    }
    *kind = 0;
    return t;
}

int main(void)
{
    uint8_t out[10];
    t3_ms_t m;
    int k;
    uint32_t t;

    /* ---- PDU layer ---- */
    crc_is("99000900F69CD3000000", 0xD4DC);
    crc_is("99001000D3D017000000", 0x257E);
    crc_is("9F00024E00000112D687", 0x19D2);
    crc_is("A00000C412D687FFFEC6", 0x9121);
    crc_is("B100015800005B12D687", 0x5A90);
    crc_is("AE000000FFFED4FFFECA", 0xFF8F);
    crc_is("A1000088000C1C12D687", 0x7C21);

    t3_rand(out, 0x01, 1 << 2, T3_SK_REG, 1, ID);                     /* captured standard radio, TG 1 */
    CHECK(eq(out, "9F00024E00000112D687"), "registration TG 1");
    t3_rand(out, 0x01, 1 << 2, T3_SK_REG, 91, ID);
    CHECK(eq(out, "9F00024E00005B12D687"), "registration TG 91");
    t3_rand(out, 0x01, 0, T3_SK_REG, 0xD017, ID);
    CHECK(eq(out, "9F00020E00D01712D687"), "registration, no TG");
    t3_rand(out, 0x00, 0, T3_SK_REG, 0xD017, ID);
    CHECK(eq(out, "9F00000E00D01712D687"), "de-registration");
    t3_rand(out, 0x00, 0, T3_SK_TG_VOICE, 91, ID);
    CHECK(eq(out, "9F00000100005B12D687"), "group request TG 91");
    t3_ack(out, T3_OP_ACKU, 0, T3_R_MS_ACCEPTED, 3100, ID);
    CHECK(eq(out, "A1000088000C1C12D687"), "C_ACKU 44h");
    t3_ack(out, T3_OP_ACKD, 0, T3_R_REG_ACCEPTED, ID, T3_REGI);
    CHECK(eq(out, "A00000C412D687FFFEC6"), "C_ACKD Reg_Accepted");
    CHECK(t3_nwait_frames(6) == 6 && t3_nwait_frames(15) == 24 && t3_backoff_frames(3) == 3 && t3_backoff_frames(9) == 20, "tables");

    /* ---- CSBK through the DMR TX and RX cores, with BPTC correction ---- */
    {
        static const int one[] = { 20 }, spread[] = { 5, 37, 83, 129, 170 }, two_in_row[] = { 20, 22, 24 };
        CHECK(csbk_roundtrip("9F00024E00005B12D687", 0, 0), "CSBK round trip");
        CHECK(csbk_roundtrip("9F00024E00005B12D687", one, 1), "1 bit error corrected");
        CHECK(csbk_roundtrip("B100015800005B12D687", spread, 5), "5 spread errors corrected");
        CHECK(csbk_roundtrip("B100015800005B12D687", two_in_row, 3), "3 errors in one row (rows + columns)");
    }
    {   /* a private call ends with 4 P_MAINT after its terminators */
        dmr_tx_t t;
        uint8_t mp[10], b[33], last[33];
        int kinds[64], n = 0, tails = 0, terms = 0;
        memset(&t, 0, sizeof t);
        t.src = ID; t.dst = 9990; t.flco = 3; t.cc = 1; t.dup = 1; t.n_hdr = 2; t.n_term = 2;
        t3_maint(mp, 0, T3_TSI, ID); t.tail = mp; t.n_tail = 4;
        dmr_tx_start(&t);
        while (n < 20 && (kinds[n] = dmr_tx_next_burst(&t, b)) != DMR_TX_DONE) {
            if (kinds[n] == DMR_TX_TAIL) { tails++; memcpy(last, b, 33); }
            if (kinds[n] == DMR_TX_TERM) terms++;
            if (n == 4) dmr_tx_stop(&t);
            n++;
        }
        CHECK(terms == 2 && tails == 4 && kinds[n - 1] == DMR_TX_TAIL, "2 terminators then 4 P_MAINT (%d, %d)", terms, tails);
        {
            static dmr_rx_t r;
            dmr_rx_init(&r, 0, 0, 0); r.csbk_cb = on_csbk; got_n = 0;
            dmr_rx_bits(&r, last, 0, 0);
            CHECK(got_n == 1 && !memcmp(got, mp, 10), "the tail CSBK decodes");
        }
    }

    /* ---- Aloha decode (t3pdu.rs test vector) ---- */
    t3_ms_init(&m, ID, 91, 1);
    rx(&m, "99000900F69CD3000000", 0, 0);
    CHECK(m.have_aloha && m.syscode == 0x9CD3 && m.nrand == 7 && m.backoff == 6 && m.reg_req == 1 && m.active == 1
          && m.mask == 0 && m.sf == 0, "aloha: sys %04X nrand %d backoff %d reg %d ac %d", m.syscode, m.nrand, m.backoff, m.reg_req, m.active);
    rx(&m, "99000900F69CD3000000", 1, 0);                             /* an Aloha on TS2 is not the TSCC's */
    rx(&m, "99001100000000000000", 0, 10);                            /* no valid syscode: ignored */
    CHECK(m.syscode == 0x9CD3 && m.nrand == 7 && m.n_aloha == 1, "null Aloha ignored");

    /* ---- registration, then a group call ---- */
    t3_ms_init(&m, ID, 91, 7);
    CHECK(t3_ms_poll(&m, 0, out) == T3_TX_NONE, "no access before an Aloha");
    t = until_send(&m, 60, out, &k, 2000);
    CHECK(k == T3_TX_TSCC && eq(out, "9F00024E00005B12D687"), "registration sent (k %d)", k);
    t3_ms_sent(&m, t + 100);
    CHECK(t3_ms_poll(&m, t + 160, out) == T3_TX_NONE, "waits for the answer");
    rx(&m, "A00000C412D687FFFEC6", 0, t + 300);
    CHECK(m.reg && m.reg_tg == 91 && m.state == T3_IDLE && m.result == T3_RES_OK, "registered (state %d)", m.state);
    rx(&m, "A00000C412D687FFFEC6", 0, t + 360);                       /* the repeat changes nothing */
    CHECK(m.reg && m.state == T3_IDLE, "repeat");

    CHECK(t3_ms_ptt(&m, t + 1000) == T3_PTT_WAIT, "PTT waits for a grant");
    t = until_send(&m, t + 1000, out, &k, 2000);
    CHECK(k == T3_TX_TSCC && eq(out, "9F00000100005B12D687"), "group request sent");
    t3_ms_sent(&m, t + 100);
    rx(&m, "B100015800005B12D687", 0, t + 250);                       /* TV_GRANT chan 21 LCN 1 TG 91 from us */
    CHECK(t3_ms_talk(&m) && m.call_lcn == 1 && m.call_tg == 91, "grant: talk");
    rx(&m, "B100015800005B12D687", 0, t + 310);                       /* its repeat */
    CHECK(t3_ms_talk(&m), "grant repeat");
    t3_ms_lc(&m, 1, 0, 91, ID, t + 600);
    t3_ms_voice(&m, t + 700);
    t3_ms_lc(&m, 2, 0, 91, ID, t + 3000);                             /* our terminator, repeated in the hang */
    CHECK(t3_ms_ptt(&m, t + 4000) == T3_PTT_TALK, "key again in the hang");
    rx(&m, "AE000000FFFED4FFFECA", 1, t + 7000);                      /* P_CLEAR on TS2 */
    CHECK(m.state == T3_IDLE && !t3_ms_talk(&m), "P_CLEAR: back to the TSCC");

    /* ---- listening: a late-entry grant for our TG from someone else ---- */
    rx(&m, "B100015C00005B000C1C", 0, t + 8000);
    CHECK(m.state == T3_PAYLOAD && !m.call_ours && m.call_src == 3100, "follow a late-entry grant");
    t3_ms_voice(&m, t + 8100);
    CHECK(t3_ms_ptt(&m, t + 8200) == T3_PTT_DENY, "busy: someone is talking");
    rx(&m, "B100015C000063000C1C", 0, t + 8300);                      /* another TG (99): not ours, stay */
    CHECK(m.call_tg == 91, "other TG ignored");
    t3_ms_tick(&m, t + 8100 + 6100);
    CHECK(m.state == T3_IDLE, "silence: the call is over");

    /* ---- no answer: 6 tries, each retry inside the backoff, then give up ---- */
    t3_ms_init(&m, ID, 91, 3);
    {
        uint32_t last = 0, wait = 0, tt = 0;
        int n = 0;
        aloha(&m, 0);
        for (tt = 0; tt < 60000 && m.result == T3_RES_NONE; tt += 20) {
            if (t3_ms_poll(&m, tt, out) == T3_TX_TSCC) {
                if (n) CHECK(tt - last >= wait && tt - last <= wait + 3 * 60 + 40, "retry %d after %u ms (window %u)", n, tt - last, wait);
                t3_ms_sent(&m, tt); last = tt; n++;
                wait = (t3_nwait_frames(6) + 2) * 60 + m.turn_ms;
            }
        }
        CHECK(n == 6 && m.result == T3_RES_NOANSWER && m.state == T3_IDLE, "tries %d result %d", n, m.result);
        CHECK(!m.reg && m.due_reg, "registration due again");
    }

    /* ---- group request from an unregistered record: register, then ask again ---- */
    t3_ms_init(&m, ID, 91, 5);
    aloha(&m, 0);
    t = until_send(&m, 0, out, &k, 1000);
    t3_ms_sent(&m, t);
    rx(&m, "A00000C412D687FFFEC6", 0, t + 200);
    t3_ms_ptt(&m, t + 500);
    t = until_send(&m, t + 500, out, &k, 1000);
    t3_ms_sent(&m, t);
    rx(&m, "A0000A5A12D68700005B", 0, t + 200);                       /* C_NACKD MS_Not_Registered */
    CHECK(!m.reg && m.due_reg && m.due_group, "re-register first");
    t = until_send(&m, t + 260, out, &k, 1000);
    CHECK(k == T3_TX_TSCC && eq(out, "9F00024E00005B12D687"), "registration again");
    t3_ms_sent(&m, t);
    rx(&m, "A00000C412D687FFFEC6", 0, t + 200);
    t = until_send(&m, t + 260, out, &k, 1000);
    CHECK(k == T3_TX_TSCC && eq(out, "9F00000100005B12D687"), "then the group request");

    /* ---- C_AHOY: radio check and a private call, answered at once ---- */
    t3_ms_init(&m, ID, 91, 9);
    aloha(&m, 0);
    {
        uint8_t p[10];
        t3_ack(p, T3_OP_ACKD, 0, 0, 0, 0);                            /* build a C_AHOY: SK 1110, source TSI */
        p[0] = 0x80 | T3_OP_AHOY;
        t3_put(p, 16, 16, 0x000E); t3_put(p, 32, 24, ID); t3_put(p, 56, 24, T3_TSI);
        t3_ms_rx(&m, p, 0, 100);
        CHECK(t3_ms_poll(&m, 100, out) == T3_TX_TSCC && eq(out, "A1000088FFFECA12D687"), "radio check: C_ACKU to TSI");
        t3_put(p, 16, 16, 0x0000); t3_put(p, 56, 24, 3100);          /* individual voice call from 3100 */
        t3_ms_rx(&m, p, 0, 200);
        CHECK(t3_ms_poll(&m, 200, out) == T3_TX_TSCC && eq(out, "A1000088000C1C12D687"), "private call: C_ACKU to caller");
        t3_put(p, 56, 24, T3_TSI); t3_ms_rx(&m, p, 1, 300);          /* P_AHOY on TS2 */
        CHECK(t3_ms_poll(&m, 300, out) == T3_TX_PAYLOAD && (out[0] & 0x3F) == T3_OP_P_ACKU, "P_AHOY: P_ACKU");
    }

    /* ---- MassReg demand: register within the window, repeats ignored ---- */
    t3_ms_init(&m, ID, 91, 11);
    aloha(&m, 0);
    t = until_send(&m, 0, out, &k, 1000); t3_ms_sent(&m, t);
    rx(&m, "A00000C412D687FFFEC6", 0, t + 200);
    {
        uint8_t p[10];
        t3_ack(p, T3_OP_ACKD, 0, 0, 0, 0);
        p[0] = 0x80 | T3_OP_BCAST;
        t3_put(p, 16, 5, 4); t3_put(p, 21, 14, 2u << 5 | 24); t3_put(p, 40, 16, 0xD017); t3_put(p, 56, 24, ID);
        t3_ms_rx(&m, p, 0, 5000);
        CHECK(m.due_reg && m.due_reg_ms >= 5000 && m.due_reg_ms < 6000, "MassReg: due %u", m.due_reg_ms);
        t3_put(p, 56, 24, ID ^ 1); m.due_reg = 0; m.mass_until = 0;
        t3_ms_rx(&m, p, 0, 7000);
        CHECK(!m.due_reg, "MassReg for another ID");
    }

    /* ---- private call (the parrot, PC 9990): plain registration, SK 0000, WACKs, PV_GRANT, P_MAINT ---- */
    t3_maint(out, 0, T3_TSI, ID);
    CHECK(eq(out, "AA000000FFFECA12D687"), "P_MAINT DISCON");
    crc_is("AA000000FFFECA12D687", 0x1F01);
    t3_ms_init(&m, ID, 0, 17);
    t3_ms_set_target(&m, 9990, 1, 0);
    aloha(&m, 0);
    t = until_send(&m, 0, out, &k, 1000);
    CHECK(k == T3_TX_TSCC && eq(out, "9F00024E00000012D687"), "private channel: registration with subscription ADRNULL");
    t3_ms_sent(&m, t); rx(&m, "A00000C412D687FFFEC6", 0, t + 200);
    CHECK(m.reg && m.reg_tg == 0, "registered, no subscription");
    CHECK(t3_ms_ptt(&m, t + 500) == T3_PTT_WAIT, "PTT: private call request");
    t = until_send(&m, t + 500, out, &k, 1000);
    CHECK(k == T3_TX_TSCC && eq(out, "9F00000000270612D687"), "C_RAND SK 0000 to 9990");
    t3_ms_sent(&m, t);
    {
        uint8_t p[10];
        t3_ack(p, T3_OP_ACKD, 0x05, 0xE0, ID, 9990);             /* C_WACKD: the site works on it (BM, OACSU) */
        t3_ms_rx(&m, p, 0, t + 200);
        CHECK(m.state == T3_WAITING, "WACK: waiting (state %d)", m.state);
        t3_ms_rx(&m, p, 0, t + 2200);
        t3_ms_tick(&m, t + 20000);
        CHECK(m.state == T3_WAITING, "still waiting after WACK repeats");
        head_grant(p, T3_OP_PV_GRANT, 9990, ID);
        t3_ms_rx(&m, p, 0, t + 20100);
        CHECK(t3_ms_talk(&m) && m.call_private && m.call_tg == 9990, "PV_GRANT: talk");
        t3_ms_rx(&m, p, 0, t + 20160);
        CHECK(t3_ms_talk(&m), "its repeat");
        rx(&m, "B100015800005B000C1C", 0, t + 20200);              /* a group call: not for a private channel */
        CHECK(m.call_tg == 9990, "group grant ignored");
        rx(&m, "AE000000FFFED4FFFECA", 1, t + 24000);
        CHECK(m.state == T3_IDLE, "cleared");
        /* the parrot's playback: C_AHOY from 9990, C_ACKU to it, PV_GRANT to us */
        t3_ack(p, T3_OP_ACKD, 0, 0, 0, 0);
        p[0] = 0x80 | T3_OP_AHOY; t3_put(p, 16, 16, 0x0000); t3_put(p, 32, 24, ID); t3_put(p, 56, 24, 9990);
        t3_ms_rx(&m, p, 0, t + 25000);
        CHECK(t3_ms_poll(&m, t + 25000, out) == T3_TX_TSCC && eq(out, "A100008800270612D687"), "C_ACKU to 9990");
        head_grant(p, T3_OP_PV_GRANT, ID, 9990);
        t3_ms_rx(&m, p, 0, t + 25400);
        CHECK(m.state == T3_PAYLOAD && !m.call_ours && m.call_private, "follow the playback");
    }

    /* ---- registering while following a call (a busy TG never leaves the channel idle) ---- */
    t3_ms_init(&m, ID, 91, 19);
    aloha(&m, 0);
    rx(&m, "B100015C00005B000C1C", 0, 10);                             /* late-entry grant, TG 91, from 3100 */
    CHECK(m.state == T3_PAYLOAD && !m.reg, "following before registering");
    t = until_send(&m, 20, out, &k, 1000);
    CHECK(k == T3_TX_TSCC && eq(out, "9F00024E00005B12D687"), "registers while listening");
    t3_ms_sent(&m, t); rx(&m, "A00000C412D687FFFEC6", 0, t + 200);
    CHECK(m.reg && m.state == T3_IDLE, "registered");
    rx(&m, "B100015C00005B000C1C", 0, t + 1200);
    CHECK(m.state == T3_PAYLOAD, "follows the call again");

    /* ---- Mask / Service Function ---- */
    t3_ms_init(&m, ID, 91, 13);
    rx(&m, "99001000D3D017000000", 0, 0);
    m.sf = 2; m.due_reg = 0; m.reg = 1;
    t3_ms_ptt(&m, 10);
    CHECK(t3_ms_poll(&m, 10, out) == T3_TX_NONE, "SF 2: no payload access");
    m.sf = 0; m.mask = 1; m.aloha_addr = ID ^ 1;
    CHECK(t3_ms_poll(&m, 20, out) == T3_TX_NONE, "Mask bars us");
    m.aloha_addr = ID;
    CHECK(t3_ms_poll(&m, 30, out) == T3_TX_TSCC, "Mask lets us");

    printf("t3_test: %s\n", fails ? "FAIL" : "PASS");
    return fails != 0;
}
