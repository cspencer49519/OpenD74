/*
 * MMDVM modem emulation, phase 0 (research/mmdvm_modem.md): the protocol core on the CAT ports.
 *
 * The TH-D75's Reflector Terminal Mode is an MMDVM modem on its USB / Bluetooth serial port (Kenwood's IDM). Here
 * the D74 answers the same serial protocol, without giving the port up: the Com task (0x0B) hands each received
 * chunk of a CAT-owned port to c00c25e2 (CAT line buffer) as {u16 len, u8 port, pad, data[]}; that call goes
 * through mmdvm_com(). An MMDVM frame is "E0 len cmd payload" (len counts the whole frame); 0xE0 never occurs in
 * CAT's ASCII, so a 0xE0 at a frame boundary starts a frame and every other byte stays CAT (compacted in place
 * and passed on). CAT and MMDVM therefore share the port.
 *
 * Phase 0 = a D-STAR-only v1 modem like the D75 (version, status, config, mode, freq; ACK/NAK) plus a loopback
 * self-test: the D-STAR header and voice frames a host sends come back as received frames after its EOT, so the
 * serial path can be checked end to end before any radio audio is involved.
 * Replies: c006351a(src, data, len, port) -> USB (port 0) or Bluetooth (port 1); the message is allocated from the
 * calling task's pool and the data copied (c009413e / c0036b74).
 */
#include <stdint.h>

#define CAT_LINEBUF ((void (*)(uint8_t *))0xc00c25e3u)          /* stock: owner-1 consumer, {len,port,data} */
#define PORT_OUT    ((void (*)(unsigned, const void *, unsigned, unsigned))0xc006351bu)  /* src, data, len, port */
#define SRC_COM     0x0Bu

#define CMD_GET_VERSION 0x00
#define CMD_GET_STATUS  0x01
#define CMD_SET_CONFIG  0x02
#define CMD_SET_MODE    0x03
#define CMD_SET_FREQ    0x04
#define CMD_DSTAR_HDR   0x10
#define CMD_DSTAR_DATA  0x11
#define CMD_DSTAR_LOST  0x12
#define CMD_DSTAR_EOT   0x13
#define CMD_ACK         0x70
#define CMD_NAK         0x7F
#define MODE_DSTAR_BIT  0x01

static const char version_desc[] = "OpenD74 TH-D74 MMDVM D-Star terminal";

/* per-port frame assembler */
static struct { uint8_t buf[256]; uint16_t n, want; } asm_[2];

/* modem state */
static uint8_t st_mode;                         /* SET_MODE: 0 idle, 1 D-Star */
static uint8_t st_tx;                           /* loopback replay in progress */

/* loopback store: header + up to LB_MAX 12-byte frames */
#define LB_MAX 512                              /* 10.24 s */
static uint8_t lb_hdr[41], lb_have_hdr;
static uint8_t lb_fr[LB_MAX][12];
static uint16_t lb_n;

uint32_t mmdvm_cnt[12];                         /* debug: frames, cmds, acks, naks, bad, cat bytes, lb frames, replays,
                                                   term frames in, fifo drops, pumped to DSP, DSP requests */

/* ---- terminal mode: host D-STAR voice -> DSP (phase 1) ----
 * mmdvm_term = 1 (set by debug poke for now; menu later): host frames are played on band A instead of looped back.
 * ARM FIFO (Com task writes, DSP-control task reads) -> shared ring at 0x80001F40 (ARM writes only):
 *   +0 u32 magic, +4 u8 call seq, +5 u8 active, +6 u8 wr (frames written this call), +7 u8 eot,
 *   +8 6 x 9-byte AMBE slots (slot = wr % 6), MMDVM byte order.
 * The DSP keeps its read count to itself and asks for more with class 0 cmd 0x61 {seq, rd} (hook.c). */
uint8_t mmdvm_term;                             /* terminal mode in effect (menu 997 or mmdvm_term_force) */
uint8_t mmdvm_term_force;                       /* debug/tests: poke 1 to force terminal mode without the menu */
#define HS ((volatile uint8_t *)0x80001F40u)
#define HS_MAGIC 0x53484D4Du                   /* "MMHS" */
#define FIFO_N 256u
static uint8_t fifo[FIFO_N][9];
static volatile uint16_t fifo_wr, fifo_rd;     /* wr: Com task, rd: DSP-control task */
static volatile uint8_t term_eot_pending;
static uint8_t hs_seq, hs_wr;

#define RX_HDR_A ((volatile uint8_t *)0x80000C10u)   /* band A RX header slot (stock DSP RF header, A4 kind 0) */
static void term_header(const uint8_t *h)
{
    unsigned i;
    for (i = 0; i < 41; i++) RX_HDR_A[i] = h[i];   /* the DSP announces it as the received RF header */
    fifo_rd = fifo_wr;                         /* drop leftovers of an earlier call */
    term_eot_pending = 0;
    hs_wr = 0;
    HS[6] = 0; HS[7] = 0;
    *(volatile uint32_t *)HS = HS_MAGIC;
    HS[4] = ++hs_seq;
    HS[5] = 1;
}
static void term_frame(const uint8_t *p)
{
    unsigned i;
    if ((uint16_t)(fifo_wr - fifo_rd) >= FIFO_N) { mmdvm_cnt[9]++; return; }
    for (i = 0; i < 9; i++) fifo[fifo_wr % FIFO_N][i] = p[i];
    fifo_wr++;
    mmdvm_cnt[8]++;
}
/* DSP-control task: class 0 cmd 0x61 {seq, rd} */
/* mic -> host: class 0 cmd 0x62 {flags (1 first, 2 last), 9 AMBE (MMDVM order), 3 slow data} from the DSP
   (hook.c term_tx_tap) while terminal mode is on; the TX header is the one the radio wrote for its DSP */
#define TX_HDR ((const volatile uint8_t *)0x80000644u)
static uint8_t mm_port;                         /* port the host last used */
static void mlog(unsigned dir, unsigned port, uint8_t cmd, unsigned len, const volatile uint8_t *p);
static void tx_out(uint8_t cmd, const volatile uint8_t *p, unsigned n)   /* own buffer: DSP-control task */
{
    uint8_t f[48];
    unsigned i;
    f[0] = 0xE0; f[1] = (uint8_t)(n + 3); f[2] = cmd;
    for (i = 0; i < n; i++) f[3 + i] = p[i];
    mlog(1, mm_port, cmd, n, p);
    PORT_OUT(SRC_COM, f, n + 3, mm_port);
}
/* D-STAR header CRC (CCITT, reflected 0x8408, init 0xFFFF, inverted; little-endian at bytes 39..40) */
static void hdr_crc(uint8_t *h)
{
    uint16_t crc = 0xFFFFu;
    unsigned i, k;
    for (i = 0; i < 39; i++) {
        crc ^= h[i];
        for (k = 0; k < 8; k++) crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
    }
    crc ^= 0xFFFFu;
    h[39] = (uint8_t)crc; h[40] = (uint8_t)(crc >> 8);
}
/* The header for the host: the radio's TX header (MY, suffix, UR as set on the radio), sent as a DV-mode header:
   flags 0 (no repeater bit), RPT1 = RPT2 = "DIRECT" (the host addresses it to its reflector; a DR route to a hotspot
   must not leak into it), with a valid CRC (the CRC bytes in the TX header buffer are stale: the DSP computes the
   on-air CRC itself; BlueDV drops headers with a bad CRC). */
static void host_header(uint8_t *h)
{
    static const char direct[8] = { 'D', 'I', 'R', 'E', 'C', 'T', ' ', ' ' };
    unsigned i;
    for (i = 0; i < 41; i++) h[i] = TX_HDR[i];
    h[0] = 0; h[1] = 0; h[2] = 0;
    for (i = 0; i < 8; i++) { h[3 + i] = (uint8_t)direct[i]; h[11 + i] = (uint8_t)direct[i]; }
    hdr_crc(h);
}
void mmdvm_tx_frame(const volatile uint8_t *d)
{
    if (!mmdvm_term) return;
    if (d[0] & 2u) { tx_out(CMD_DSTAR_EOT, d, 0); return; }
    if (d[0] & 1u) {
        uint8_t h[41];
        host_header(h);
        tx_out(CMD_DSTAR_HDR, h, 41);
    }
    tx_out(CMD_DSTAR_DATA, d + 1, 12);
}

uint8_t mmdvm_dsp_stat[8];                     /* last 0x61 payload: seq, rd, end, underruns, checksum */
void mmdvm_dsp_req(const volatile uint8_t *d)
{
    uint8_t seq = d[0], rd = d[1];
    unsigned i;
    mmdvm_cnt[11]++;
    for (i = 0; i < 8; i++) mmdvm_dsp_stat[i] = d[i];
    if (d[2]) { if (seq == hs_seq) HS[5] = 0; return; }       /* DSP finished the call */
    if (seq != hs_seq || !HS[5]) return;
    while ((uint8_t)(hs_wr - rd) < 6 && fifo_rd != fifo_wr) {
        volatile uint8_t *slot = HS + 8 + (hs_wr % 6) * 9;
        for (i = 0; i < 9; i++) slot[i] = fifo[fifo_rd % FIFO_N][i];
        fifo_rd++;
        HS[6] = ++hs_wr;
        mmdvm_cnt[10]++;
    }
    if (term_eot_pending && fifo_rd == fifo_wr) HS[7] = 1;
}                          /* debug: frames, cmds, acks, naks, bad, cat bytes, lb frames, replays */

static uint8_t out[260];

/* debug traffic log (read with thd74dbg peek): 8-byte entries {dir (0 host->radio, 1 radio->host), port, cmd, len,
   RX/TX flag 0xC235D580 (2 = transmitting), b0, b1, run count}; runs of the same dir+cmd (voice data) are collapsed
   into one entry; status polls/replies are not logged. catlog: CAT bytes from the host, in order. */
uint8_t mmlog[256][8];
uint32_t mmlog_n;
uint8_t catlog[512];
uint32_t catlog_n;
static void mlog(unsigned dir, unsigned port, uint8_t cmd, unsigned len, const volatile uint8_t *p)
{
    uint8_t *e;
    if (cmd == 0x01) return;                                       /* GET_STATUS and its reply */
    if (mmlog_n) {
        e = mmlog[(mmlog_n - 1u) & 255u];
        if (e[0] == dir && e[2] == cmd && (cmd == 0x11 || cmd == 0x70)) { if (e[7] < 255) e[7]++; return; }
    }
    e = mmlog[mmlog_n++ & 255u];
    e[0] = (uint8_t)dir; e[1] = (uint8_t)port; e[2] = cmd; e[3] = (uint8_t)len;
    e[4] = *(volatile uint8_t *)0xC235D580u;
    e[5] = len > 0 ? p[0] : 0; e[6] = len > 1 ? p[1] : 0; e[7] = 1;
}

static void send(unsigned port, uint8_t cmd, const uint8_t *p, unsigned n)
{
    unsigned i;
    if (n > 252) n = 252;
    out[0] = 0xE0; out[1] = (uint8_t)(n + 3); out[2] = cmd;
    for (i = 0; i < n; i++) out[3 + i] = p[i];
    mlog(1, port, cmd, n, p);
    PORT_OUT(SRC_COM, out, n + 3, port);
}
static void ack(unsigned port, uint8_t cmd) { send(port, CMD_ACK, &cmd, 1); mmdvm_cnt[2]++; }
static void nak(unsigned port, uint8_t cmd, uint8_t err)
{
    uint8_t p[2] = { cmd, err };
    send(port, CMD_NAK, p, 2); mmdvm_cnt[3]++;
}

/* replay in batches of whole frames (one port message per ~512 bytes: the Com task's message pool stays small) */
static uint8_t rb[512];
static unsigned rb_n;
static void rb_flush(unsigned port) { if (rb_n) PORT_OUT(SRC_COM, rb, rb_n, port); rb_n = 0; }
static void rb_put(unsigned port, uint8_t cmd, const uint8_t *p, unsigned n)
{
    unsigned i;
    if (rb_n + n + 3 > sizeof rb) rb_flush(port);
    rb[rb_n++] = 0xE0; rb[rb_n++] = (uint8_t)(n + 3); rb[rb_n++] = cmd;
    for (i = 0; i < n; i++) rb[rb_n++] = p[i];
}
static void loopback_replay(unsigned port)
{
    unsigned i;
    st_tx = 1;
    if (lb_have_hdr) rb_put(port, CMD_DSTAR_HDR, lb_hdr, 41);
    for (i = 0; i < lb_n; i++) rb_put(port, CMD_DSTAR_DATA, lb_fr[i], 12);
    rb_put(port, CMD_DSTAR_EOT, 0, 0);
    rb_flush(port);
    st_tx = 0;
    mmdvm_cnt[7]++;
    lb_have_hdr = 0; lb_n = 0;
}

static void frame(unsigned port, const uint8_t *f, unsigned len)
{
    const uint8_t *p = f + 3;
    unsigned n = len - 3, i;
    uint8_t cmd = f[2];
    mmdvm_cnt[1]++;
    mlog(0, port, cmd, n, p);
    switch (cmd) {
    case CMD_GET_VERSION: {
        uint8_t v[1 + sizeof version_desc];
        v[0] = 1;                                                  /* protocol version 1 */
        for (i = 0; i < sizeof version_desc - 1; i++) v[1 + i] = (uint8_t)version_desc[i];
        send(port, CMD_GET_VERSION, v, sizeof version_desc);
        break;
    }
    case CMD_GET_STATUS: {
        /* as the TH-D75 (research/mmdvm_modem.md: E0 0A 01 01 01 tx 7F 00 00 00): in terminal mode the state is always
           D-Star (BlueDV Connect never sends SET_MODE and holds its network audio while the modem reads idle) and the
           space at most 127 (a host may read the byte as signed) */
        uint16_t space = mmdvm_term ? (uint16_t)(FIFO_N - (uint16_t)(fifo_wr - fifo_rd)) : (uint16_t)(LB_MAX - lb_n);
        uint8_t s[7] = { MODE_DSTAR_BIT, mmdvm_term ? 1u : st_mode, (uint8_t)(st_tx ? 0x01 : 0x00),
                         (uint8_t)(space > 127 ? 127 : space), 0, 0, 0 };
        send(port, CMD_GET_STATUS, s, sizeof s);
        break;
    }
    case CMD_SET_CONFIG:
        ack(port, cmd);                         /* hosts (BlueDV, MMDVMHost) may enable more modes: only D-Star works,
                                                   SET_MODE refuses the others */
        break;
    case CMD_SET_MODE:
        if (n >= 1 && p[0] <= 1) { st_mode = p[0]; ack(port, cmd); }
        else nak(port, cmd, 4);
        break;
    case CMD_SET_FREQ:
        ack(port, cmd);
        break;
    case CMD_DSTAR_HDR:
        if (n != 41) break;
        if (mmdvm_term) { term_header(p); break; }
        for (i = 0; i < 41; i++) lb_hdr[i] = p[i];
        lb_have_hdr = 1; lb_n = 0;
        break;
    case CMD_DSTAR_DATA:
        if (n < 12) break;
        if (mmdvm_term) { term_frame(p); break; }
        if (lb_n < LB_MAX) { for (i = 0; i < 12; i++) lb_fr[lb_n][i] = p[i]; lb_n++; mmdvm_cnt[6]++; }
        break;
    case CMD_DSTAR_LOST:
    case CMD_DSTAR_EOT:
        if (mmdvm_term) { term_eot_pending = 1; break; }
        if (lb_have_hdr || lb_n) loopback_replay(port);
        break;
    default:
        nak(port, cmd, 1);
        break;
    }
}

/* replaces the Com router's call to the CAT line buffer (c008f3be): split MMDVM frames out of the chunk */
void mmdvm_com(uint8_t *m)
{
    uint16_t len = *(uint16_t *)m;
    unsigned port = m[2] & 1u, i, k = 0;
    uint8_t *d = m + 4;
    for (i = 0; i < len; i++) {
        uint8_t c = d[i];
        if (asm_[port].want == 0) {
            if (asm_[port].n == 0) {
                if (c == 0xE0) { asm_[port].buf[0] = c; asm_[port].n = 1; continue; }
                d[k++] = c;                                        /* CAT byte */
                catlog[catlog_n++ & 511u] = c;
                continue;
            }
            /* length byte */
            if (c < 3) { asm_[port].n = 0; mmdvm_cnt[4]++; continue; }   /* 0 = long frame: not supported */
            asm_[port].buf[1] = c; asm_[port].want = c; asm_[port].n = 2;
            continue;
        }
        asm_[port].buf[asm_[port].n++] = c;
        if (asm_[port].n >= asm_[port].want) {
            mmdvm_cnt[0]++;
            mm_port = (uint8_t)port;
            frame(port, asm_[port].buf, asm_[port].want);
            asm_[port].n = 0; asm_[port].want = 0;
        }
    }
    mmdvm_cnt[5] += k;
    *(volatile uint32_t *)HS = HS_MAGIC;            /* terminal-mode flag for the DSP (refreshed on host traffic) */
    HS[62] = mmdvm_term;
    if (k) { *(uint16_t *)m = (uint16_t)k; CAT_LINEBUF(m); }
}

/* ---- terminal mode TX with the transmitter OFF (research/rf_off_tx.md), as the TH-D75's Reflector Terminal Mode:
 * while mmdvm_term is on, a key-up runs the DSP's DV transmit chain (DSP 0/0x12 = 1: the stock D-STAR encoder fills
 * the DV generator ring, which hook.c forwards to the host) and reports "TX live" (DSP 2/4 = 1, 0xf20623), but never
 * sets the TX frequency/PLL, never turns the PA on ('D' TX bits) and never starts APC. Key-down stays stock.
 * Decided once per key-up (rf_inhibit, cleared by trim.c tx_off). rf_blocked counts suppressed RF actions on
 * paths that should be unreachable while inhibited: it must stay 0. ---- */
#define TXP        ((volatile uint8_t *)0xC235D940u)   /* TX params: +8 tone type, +0x15 TX sub-state */
#define RXTX       (*(volatile uint8_t *)0xC235D580u)  /* 1 RX, 2 TX */
#define PENDING    (*(volatile uint16_t *)0xC235E2C4u) /* bit 1 = TX reply owed (handler 17 sets it) */
#define TX_PREP    ((void (*)(void))0xC00C55DFu)
#define TX_STEP    ((uint32_t (*)(void))0xC00C56C9u)
#define PA_ON      ((void (*)(void))0xC00632CDu)
#define SUBMPU_REQ ((void (*)(uint32_t, uint32_t))0xC0063399u)
#define DSP_TXON   ((void (*)(volatile uint8_t *, uint32_t, uint32_t))0xC0060C7Bu)
#define DSP_TXLIVE ((void (*)(uint32_t))0xC0060F17u)
#define STEP       ((void (*)(uint32_t, uint32_t))0xC00C58BFu)
#define REPLY      ((void (*)(uint32_t, uint32_t))0xC00C47DDu)
#define SET_NEXT   ((void (*)(uint32_t, uint32_t))0xC00C2A1Bu)
#define TERM_SUB   20u

uint8_t rf_inhibit, rf_blocked, term_txups;
uint32_t term_setting(void);                    /* trim.c: menu 997 = MMDVM Terminal */
void mmdvm_term_update(uint32_t set);           /* below */
static uint8_t term_live;

void term_tx_prep(void)                         /* replaces bl c00c55de in handler 17 (every slot-1 TX request) */
{
    uint8_t t;
    mmdvm_term_update(term_setting());          /* the menu setting itself decides, not a cached copy (trim.c tx_freq
                                                   reads settings in this task the same way) */
    rf_inhibit = (mmdvm_term && TXP[5] == 2u) ? 1u : 0u;   /* DV/DR key-ups only (FM transmits), as the TH-D75 */
    if (!rf_inhibit) { TX_PREP(); return; }
    term_live = 0; term_txups++;
    SUBMPU_REQ(1, 1);
    t = TXP[8];                                 /* tone fix-ups as c00c5610 / D75 c00d6d9e */
    if ((uint8_t)(t - 1u) < 2u) TXP[8] = 1; else if (t == 3u) TXP[8] = 2;
    if (RXTX != 2u) { RXTX = 2u; DSP_TXON(TXP, 1, 0x5F); }   /* DSP 0/0x12 = 1: DV generator + encoder */
    TXP[0x15] = TERM_SUB;
    STEP(1, 20);
}
uint32_t term_tx_step(void)                     /* replaces bl c00c56c8 at the state-8 and state-9 step handlers */
{
    if (!rf_inhibit) return TX_STEP();
    if (TXP[0x15] != TERM_SUB) rf_blocked++;    /* a stray sub-MPU reply moved the sub-state: still no RF */
    if (!term_live && (PENDING & 2u)) { term_live = 1; DSP_TXLIVE(1); REPLY(1, 0); SET_NEXT(1, 10); }
    else if (term_live) SET_NEXT(1, 10);
    return 0x7F;
}
void term_pa_on(void)                           /* replaces bl c00632cc in c00c5700 (PA on): interlock */
{
    if (rf_inhibit) { rf_blocked++; return; }
    PA_ON();
}

/* UI task (menu 997 commit, trim_poll after each redraw pass): menu setting -> mmdvm_term and the DSP's copy (HS[62];
   the DSP forwards mic frames only while it is set) */
void mmdvm_term_update(uint32_t set)
{
    uint8_t v = (set || mmdvm_term_force) ? 1u : 0u;
    if (v == mmdvm_term && *(volatile uint32_t *)HS == HS_MAGIC && HS[62] == v) return;
    mmdvm_term = v;
    if (!v) HS[5] = 0;                          /* stop a playback in progress */
    *(volatile uint32_t *)HS = HS_MAGIC;
    HS[62] = v;
}
