/*
 * Real-time AMBE+2 voice output (see voc.h).
 *
 * Decode path = mbelib (ISC): ECC C0 -> demodulate -> ECC data ->
 * mbe_decodeAmbe2450Parms -> repeat/erasure logic -> mbe_spectralAmpEnhance.
 * Synthesis = mbe_synthesizeSpeechf re-expressed as an oscillator bank: every
 * cosf(a*n + b) term in mbelib is linear in n, i.e. an exact rotating phasor
 * z_{n+1} = z_n e^{ja}, z_0 = A e^{jb}. Ws[n+N]-windowed terms (previous frame)
 * and Ws[n]-windowed terms (current frame) are summed in two groups; mbelib's
 * per-harmonic uniform-noise terms become one source per group with equal
 * mean and variance.
 *
 * Real-time structure: the NEXT frame is prepared while the current one plays,
 * in small stages (decode; then oscillator setup 8 harmonics at a time), at
 * most one stage per 0.5 ms block and never in a block that already did a
 * burst decode. Two oscillator banks: one rendering, one being prepared.
 */
#include "mini_libc.h"
#include "mbelib.h"
#include "imbe.h"
#include "voc.h"

extern const float Ws[321];

#define N        160
#define UVQ      3
#define MAXOSC   (3 * 57)
#define QLEN     16
#define FIFO     32
#define START_Q  2              /* queued frames (besides the prepared one) before playback */
/* YSF delivers 5 frames at once every 100 ms: hold playback 40 ms after a stream's first
   frame so the next burst arrives with margin (decode-stage latency, clock drift) */
#define START_HOLD_PARAMS 80    /* blocks of 0.5 ms */
static int start_hold;
/* mbelib model -> int16: the level of the radio's own D-STAR decoder for the same speech (terminal mode, recorded key-up
   played both ways 2026-12-17), about 11 dB of headroom. mbelib's own 7.0 clips on loud voices. */
#define OUT_GAIN 2.0f
#define SETUP_CHUNK 4           /* harmonics per setup stage */

#ifdef HOST
#define L2TEXT
#define L2DATA
#else
#define L2TEXT __attribute__((section(".l2text")))
#define L2DATA __attribute__((section(".l2bss")))
#endif

typedef struct {
    int   n;
    float zr[MAXOSC], zi[MAXOSC], rr[MAXOSC], ri[MAXOSC];
    float noise_mean, noise_std;
} group_t;
typedef struct { group_t p, c; int valid; } bank_t;

static bank_t bank[2] L2DATA;
static int rb;                            /* rendering bank; 1-rb is being prepared */
static mbe_parms cur L2DATA;              /* touched heavily every frame */
static mbe_parms prev, prev_enh;          /* per frame only: DDR, L2 is full (placement measured not to matter) */
static char q[QLEN][4][24];
static signed char q_raw[QLEN];          /* >= 0: entry holds 49 decoded parameter bits + this error count */
static uint8_t q_imbe[QLEN];             /* 1: entry holds 88 IMBE (P25) data bits */
static int q_head, q_tail;
static int frame_pos = N, playing;
static float fifo[FIFO];
static int f_head, f_cnt;
static float last_out;

/* preparation state of the next frame */
enum { P_IDLE, P_DEC2, P_DEC3, P_SETUP, P_READY };
static int pstate, p_l, p_maxl, p_errs2;
static char p_ambe_d[88];                 /* 49 AMBE+2 or 88 IMBE bits */
static int p_imbe;
static float p_cw0, p_pw0, np_s, np_s2, nc_s, nc_s2;

voc_stats_t voc_stats;
uint32_t (*voc_tsc)(void);
int voc_test_deterministic;

int voc_is_imbe(void) { return p_imbe; }

static int q_count(void) { return (q_tail - q_head + QLEN) % QLEN; }

void voc_init(void)
{
    mbe_initMbeParms(&cur, &prev, &prev_enh);
    q_head = q_tail = 0;
    frame_pos = N; playing = 0; pstate = P_IDLE; rb = 0; start_hold = 0;
    f_head = f_cnt = 0; last_out = 0;
    bank[0].p.n = bank[0].c.n = bank[1].p.n = bank[1].c.n = 0;
    bank[0].valid = bank[1].valid = 0;
}

void voc_push_frame(char fr[4][24])
{
    int nt = (q_tail + 1) % QLEN, i;
    voc_stats.frames_in++;
    if (nt == q_head) return;
    for (i = 0; i < 96; i++) ((char *)q[q_tail])[i] = ((char *)fr)[i];
    q_raw[q_tail] = -1; q_imbe[q_tail] = 0;
    q_tail = nt;
}

/* already-decoded 49-bit AMBE+2 parameter vector (YSF V/D mode 2, NXDN):
   skips the DMR 72-bit ECC stage; errs > 3 makes the decoder repeat the last frame */
void voc_push_params(const char d[49], int errs)
{
    int nt = (q_tail + 1) % QLEN, i;
    voc_stats.frames_in++;
    if (nt == q_head) return;
    if (!playing && q_head == q_tail && start_hold == 0) start_hold = START_HOLD_PARAMS;
    for (i = 0; i < 49; i++) ((char *)q[q_tail])[i] = d[i];
    q_raw[q_tail] = (signed char)(errs > 100 ? 100 : errs); q_imbe[q_tail] = 0;
    q_tail = nt;
}

/* IMBE 7200x4400 data bits (P25 Phase 1, after imbe_ecc): errs > 5 repeats the last frame (mbelib) */
void voc_push_imbe(const char d[88], int errs)
{
    int nt = (q_tail + 1) % QLEN, i;
    voc_stats.frames_in++;
    if (nt == q_head) return;
    if (!playing && q_head == q_tail && start_hold == 0) start_hold = START_HOLD_PARAMS;
    for (i = 0; i < 88; i++) ((char *)q[q_tail])[i] = d[i];
    q_raw[q_tail] = (signed char)(errs > 100 ? 100 : errs); q_imbe[q_tail] = 1;
    q_tail = nt;
}

L2TEXT static float rand01(void) { return voc_test_deterministic ? 0.5f : (float)m_rand() * (1.0f / 32767.0f); }
static float rand_phase(void) { return rand01() * (2.0f * M_PI) - M_PI; }

static void add_osc(group_t *g, float amp, float w, float ph)
{
    float s, c;
    if (g->n >= MAXOSC || amp == 0.0f) return;
    m_sincosf(ph, &s, &c);
    g->zr[g->n] = amp * c; g->zi[g->n] = amp * s;
    m_sincosf(w, &s, &c);
    g->rr[g->n] = c; g->ri[g->n] = s;
    g->n++;
}

static uint32_t tsc(void) { return voc_tsc ? voc_tsc() : 0; }

/* stage 1: ECC + demodulation of the next queued frame */
static void stage_dec1(void)
{
    char (*fr)[24] = q[q_head];
    p_imbe = q_imbe[q_head];
    if (q_raw[q_head] >= 0) {
        int i, n = p_imbe ? 88 : 49;
        for (i = 0; i < n; i++) p_ambe_d[i] = ((char *)fr)[i];
        p_errs2 = q_raw[q_head];
    } else {
        int errs = mbe_eccAmbe3600x2450C0(fr);
        mbe_demodulateAmbe3600x2450Data(fr);
        p_errs2 = errs + mbe_eccAmbe3600x2450Data(fr, p_ambe_d);
    }
    q_head = (q_head + 1) % QLEN;
    voc_stats.errs2_sum += (uint32_t)p_errs2;
    pstate = P_DEC2;
}

/* stage 2: parameter decode + repeat/erasure logic (mbe_processAmbe2450Dataf) */
static void stage_dec2(void)
{
    bank_t *b = &bank[1 - rb];
    int bad;
    if (p_imbe) {                                       /* mbe_processImbe4400Dataf */
        bad = imbe_decode_parms(p_ambe_d, &cur, &prev);
        if (bad || p_errs2 > 5) { mbe_useLastMbeParms(&cur, &prev); cur.repeat++; }
        else cur.repeat = 0;
        bad = 0;
    } else {
        bad = mbe_decodeAmbe2450Parms(p_ambe_d, &cur, &prev);
        if (bad == 2 || bad == 3) cur.repeat = 0;
        else if (p_errs2 > 3) { mbe_useLastMbeParms(&cur, &prev); cur.repeat++; }
        else cur.repeat = 0;
    }
    b->p.n = b->c.n = 0;
    if (!(bad == 0 && cur.repeat <= 3)) {
        mbe_initMbeParms(&cur, &prev, &prev_enh);
        b->valid = 0;
        voc_stats.frames_silent++;
        pstate = P_READY;
        return;
    }
    pstate = P_DEC3;
}

/* stage 3: spectral enhancement + synthesis header (eq 128/129, 139/140) */
static void stage_dec3(void)
{
    int l, numUv = 0;
    bank_t *b = &bank[1 - rb];
    mbe_moveMbeParms(&cur, &prev);
    mbe_spectralAmpEnhance(&cur);

    /* header of mbe_synthesizeSpeechf with c_mp = cur, p_mp = prev_enh */
    p_cw0 = cur.w0; p_pw0 = prev_enh.w0;
    for (l = 1; l <= cur.L; l++) if (cur.Vl[l] == 0) numUv++;
    if (cur.L > prev_enh.L) {
        p_maxl = cur.L;
        for (l = prev_enh.L + 1; l <= p_maxl; l++) { prev_enh.Ml[l] = 0; prev_enh.Vl[l] = 1; }
    } else {
        p_maxl = prev_enh.L;
        for (l = cur.L + 1; l <= p_maxl; l++) { cur.Ml[l] = 0; cur.Vl[l] = 1; }
    }
    for (l = 1; l <= 56; l++) {
        cur.PSIl[l] = prev_enh.PSIl[l] + ((p_pw0 + p_cw0) * ((float)(l * N) / 2.0f));
        if (l <= (int)(cur.L / 4)) cur.PHIl[l] = cur.PSIl[l];
        else cur.PHIl[l] = cur.PSIl[l] + ((numUv * rand_phase()) / cur.L);
    }
    np_s = np_s2 = nc_s = nc_s2 = 0;
    p_l = 1;
    b->valid = 1;
    pstate = P_SETUP;
}

/* stage 2..: oscillators for SETUP_CHUNK harmonics (body of mbe_synthesizeSpeechf) */
static void stage_setup(void)
{
    const float uvthreshold = (2700.0f * M_PI) / 4000.0f;
    const float uvsine = 1.3591409f * M_E, uvrand = 2.0f;
    const float qfactor = 0.36620409622f;              /* log(3)/3 */
    const float uvstep = 1.0f / (float)UVQ, uvoffset = (uvstep * (float)(UVQ - 1)) / 2.0f;
    bank_t *b = &bank[1 - rb];
    group_t *gp = &b->p, *gc = &b->c;
    float cw0 = p_cw0, pw0 = p_pw0;
    int l, i, end = p_l + SETUP_CHUNK - 1;
    if (end > p_maxl) end = p_maxl;

    for (l = p_l; l <= end; l++) {
        float cw0l = cw0 * (float)l, pw0l = pw0 * (float)l;
        float uvp = uvsine * qfactor * prev_enh.Ml[l], uvc = uvsine * qfactor * cur.Ml[l];
        int cv = cur.Vl[l], pv = prev_enh.Vl[l];
        if (cv == 0 && pv == 1) {
            add_osc(gp, prev_enh.Ml[l], pw0l, prev_enh.PHIl[l]);
            for (i = 0; i < UVQ; i++) add_osc(gc, uvc, cw0 * ((float)l + (float)i * uvstep - uvoffset), rand_phase());
            if (cw0l > uvthreshold) { float k = uvc * (cw0l - uvthreshold) * uvrand; nc_s += k; nc_s2 += k * k; }
        } else if (cv == 1 && pv == 0) {
            add_osc(gc, cur.Ml[l], cw0l, cur.PHIl[l] - cw0l * (float)N);
            for (i = 0; i < UVQ; i++) add_osc(gp, uvp, pw0 * ((float)l + (float)i * uvstep - uvoffset), rand_phase());
            if (pw0l > uvthreshold) { float k = uvp * (pw0l - uvthreshold) * uvrand; np_s += k; np_s2 += k * k; }
        } else if (cv == 1 || pv == 1) {
            add_osc(gp, prev_enh.Ml[l], pw0l, prev_enh.PHIl[l]);
            add_osc(gc, cur.Ml[l], cw0l, cur.PHIl[l] - cw0l * (float)N);
        } else {
            float rph[UVQ], rph2[UVQ];
            for (i = 0; i < UVQ; i++) rph[i] = rand_phase();
            for (i = 0; i < UVQ; i++) rph2[i] = rand_phase();
            for (i = 0; i < UVQ; i++) add_osc(gp, uvp, pw0 * ((float)l + (float)i * uvstep - uvoffset), rph[i]);
            if (pw0l > uvthreshold) { float k = uvp * (pw0l - uvthreshold) * uvrand; np_s += k; np_s2 += k * k; }
            for (i = 0; i < UVQ; i++) add_osc(gc, uvc, cw0 * ((float)l + (float)i * uvstep - uvoffset), rph2[i]);
            if (cw0l > uvthreshold) { float k = uvc * (cw0l - uvthreshold) * uvrand; nc_s += k; nc_s2 += k * k; }
        }
    }
    p_l = end + 1;
    if (p_l > p_maxl) {
        gp->noise_mean = voc_test_deterministic ? 0.5f * UVQ * np_s : 0.0f;   /* mbelib's uniform noise has a DC
                                                       offset: only kept for the comparison with mbelib */
        gp->noise_std = m_sqrtf((UVQ / 12.0f) * np_s2);
        gc->noise_mean = voc_test_deterministic ? 0.5f * UVQ * nc_s : 0.0f;
        gc->noise_std = m_sqrtf((UVQ / 12.0f) * nc_s2);
        mbe_moveMbeParms(&cur, &prev_enh);
        voc_stats.frames_prepared++;
        pstate = P_READY;
    }
}

/* one preparation stage (if any is pending); returns 1 if work was done */
__attribute__((noinline)) static int prep_step(void)
{
    uint32_t t0 = tsc(), dt;
    if (pstate == P_IDLE || pstate == P_DEC2 || pstate == P_DEC3) {
        int st = pstate == P_IDLE ? 0 : pstate == P_DEC2 ? 1 : 2;
        if (pstate == P_IDLE) { if (q_head == q_tail) return 0; stage_dec1(); }
        else if (pstate == P_DEC2) stage_dec2();
        else stage_dec3();
        dt = tsc() - t0;
        if (dt > voc_stats.stage_max[st]) voc_stats.stage_max[st] = dt;
        dt = tsc() - t0;
        if (dt > voc_stats.prep_cycles_max) voc_stats.prep_cycles_max = dt;
        return 1;
    }
    if (pstate == P_SETUP) {
        stage_setup();
        dt = tsc() - t0;
        if (dt > voc_stats.setup_cycles_max) voc_stats.setup_cycles_max = dt;
        return 1;
    }
    return 0;
}

L2TEXT static float noise_unit(void)
{
    if (voc_test_deterministic) return 0.0f;
    return (rand01() + rand01() + rand01() - 1.5f) * 2.0f;
}

L2TEXT static void render_group(group_t *g, float *acc, int ns)
{
    int k, n;
    for (k = 0; k < g->n; k++) {
        float zr = g->zr[k], zi = g->zi[k], rr = g->rr[k], ri = g->ri[k];
        for (n = 0; n < ns; n++) {
            float t = zr * rr - zi * ri;
            acc[n] += zr;
            zi = zr * ri + zi * rr;
            zr = t;
        }
        g->zr[k] = zr; g->zi[k] = zi;
    }
}

/* render ns (<= 4) samples of the rendering bank starting at frame_pos */
L2TEXT static void render(float *out, int ns)
{
    float sp[4] = {0, 0, 0, 0}, sc[4] = {0, 0, 0, 0};
    bank_t *b = &bank[rb];
    int n;
    if (!b->valid) {
        for (n = 0; n < ns; n++) out[n] = 0;
        frame_pos += ns;
        return;
    }
    render_group(&b->p, sp, ns);
    render_group(&b->c, sc, ns);
    for (n = 0; n < ns; n++) {
        int m = frame_pos + n;
        float p = sp[n] + b->p.noise_mean + b->p.noise_std * noise_unit();
        float c = sc[n] + b->c.noise_mean + b->c.noise_std * noise_unit();
        out[n] = Ws[m + N] * p + Ws[m] * c;
    }
    frame_pos += ns;
}

#ifdef HOST
void voc_test_frame(char fr[4][24], float out[160])
{
    int n;
    voc_push_frame(fr);
    while (pstate != P_READY) prep_step();
    rb = 1 - rb; frame_pos = 0; pstate = P_IDLE;
    for (n = 0; n < N; n += 4) render(out + n, 4);
}
#endif

L2TEXT int voc_block(int16_t out48[24], int heavy_busy)
{
    int i;
    if (!heavy_busy && (playing || q_count() >= 1)) prep_step();
    if (start_hold > 0) start_hold--;
    if (!playing && pstate == P_READY && q_count() >= START_Q && start_hold == 0) {
        playing = 1; f_head = f_cnt = 0; frame_pos = N;
        voc_stats.starts++;
    }
    if (playing) {
        while (f_cnt < 8) {
            if (frame_pos >= N) {
                if (pstate == P_READY) {            /* switch to the prepared frame */
                    rb = 1 - rb; frame_pos = 0; pstate = P_IDLE;
                } else {
                    if (pstate == P_IDLE && q_head == q_tail && f_cnt < 4) {
                        playing = 0;               /* stream ended */
                        mbe_initMbeParms(&cur, &prev, &prev_enh);
                    } else if (f_cnt < 4) {
                        voc_stats.underruns++;     /* next frame not ready in time */
                    }
                    break;
                }
            }
            {
                float tmp[4];
                int ns = N - frame_pos < 4 ? N - frame_pos : 4, k;
                render(tmp, ns);
                for (k = 0; k < ns; k++) { fifo[(f_head + f_cnt) % FIFO] = tmp[k]; f_cnt++; }
            }
        }
    }
    if (f_cnt >= 4) {
        for (i = 0; i < 4; i++) {
            float s = fifo[f_head] * OUT_GAIN, d = (s - last_out) * (1.0f / 6.0f), v = last_out;
            int k;
            f_head = (f_head + 1) % FIFO; f_cnt--;
            for (k = 0; k < 6; k++) {
                v += d;
                out48[i * 6 + k] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
            }
            last_out = s;
        }
        return 1;
    }
    for (i = 0; i < 24; i++) out48[i] = 0;
    last_out = 0;
    return playing;
}
