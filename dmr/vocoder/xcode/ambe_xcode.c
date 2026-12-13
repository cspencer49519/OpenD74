// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * D-STAR AMBE (3600x2400) -> DMR AMBE+2 (3600x2450) parameter-domain transcoder.
 *
 * The TH-D74's stock (DVSI) D-STAR encoder runs during DV TX; its 72-bit frames are decoded to the
 * MBE model (pitch, per-harmonic voicing, magnitudes) and re-quantized as AMBE+2 frames with the
 * parameter-level quantizers of mbelib-neo (github.com/arancormonk/mbelib-neo, GPL-2.0-or-later,
 * src/ambe/ambe3600x2450_enc.c: mbe_ambe2450_pitch_code, mbe_ambe2450_quantize_vuv,
 * ambe2450_enc_log_amplitudes and mbe_ambe2450_quantize_amplitudes are adapted here; the speech
 * analysis front end is not needed, so pffft is not linked).
 */
#include <math.h>
#include <string.h>

#include "ambe3600x2400_internal.h"
#include "ambe3600x2450_const.h"
#include "ambe3600x2450_internal.h"
#include "ambe_encoder.h"
#include "mbelib-neo/mbelib.h"
#include "ambe_xcode.h"

#define XC_VUV_CODES     17     /* only the first 17 V/UV vectors are searched (AMBE+2 4.2) */
#define XC_UNVOICED_VUV  16
#define XC_UNVOICED_B0   (MBE_AMBE2450_PITCH_CODES - 1)
#define XC_BANDS         12
#ifndef XC_REFINE_VISITS
#define XC_REFINE_VISITS 12     /* refinement visits per xc_step() call (12 = all at once) */
#endif
void xc_refine_begin(struct ambe_enc_frame* q, const struct ambe_enc_tables* t);    /* ambe_xcode_search.c */
int  xc_refine_step(struct ambe_enc_frame* q, const struct ambe_enc_tables* t, int visits);
void xc_quantize_nearest_part(struct ambe_enc_frame* q, const struct ambe_enc_tables* t, int part);  /* ambe_xcode_encoder.c */

static const struct ambe_enc_tables xc_tables = {
    .dg = AmbeDg, .dg_count = 32, .dg_scale = 1.0f, .dg_offset = 0.0f, .dg_history = 0.5f,
    .prba24 = AmbePRBA24, .prba58 = AmbePRBA58,
    .hoc = {AmbeHOCb5, AmbeHOCb6, AmbeHOCb7, AmbeHOCb8}, .hoc_rows = {32, 16, 16, 8}, .hoc_step = {1, 1, 1, 1},
    .lmprbl = AmbeLmprbl, .rho = 0.65f, .fit_floor_gain = 1,
};

static int band_of(int l) { return (l <= 36) ? (l + 2) / 3 : XC_BANDS; }

static int pitch_code(float f0)
{
    if (!(f0 > 0.0f)) return MBE_AMBE2450_PITCH_CODES - 1;
    long b0 = lroundf((MBE_AMBE2450_LOG2_F0_OFFSET - log2f(f0)) / MBE_AMBE2450_LOG2_F0_SLOPE);
    return (int)((b0 < 0) ? 0 : ((b0 >= MBE_AMBE2450_PITCH_CODES) ? MBE_AMBE2450_PITCH_CODES - 1 : b0));
}

static int quantize_vuv(int b0, const float m[57], const unsigned char bands[XC_BANDS])
{
    const float f0q = mbe_ambe2450_f0(b0);
    const int L = mbe_ambe2450_harmonic_count(b0);
    int best = 0;
    float best_d = 0.0f;
    for (int n = 0; n < XC_VUV_CODES; n++) {
        float d = 0.0f;
        for (int l = 1; l <= L; l++)
            if (mbe_ambe2450_harmonic_voiced(AmbeVuv[n], l, f0q) != bands[band_of(l) - 1]) d += m[l] * m[l];
        if (n == 0 || d < best_d) { best_d = d; best = n; }
    }
    return best;
}

static void log_amplitudes(int b0, int b1, const float m[57], float a[57])
{
    const float f0q = mbe_ambe2450_f0(b0);
    const float uv_off = (0.5f * log2f(f0q * 2.0f * (float)M_PI)) + 2.289f;
    for (int l = 1; l <= mbe_ambe2450_harmonic_count(b0); l++) {
        int v = mbe_ambe2450_harmonic_voiced(AmbeVuv[b1], l, f0q);
        a[l] = log2f(m[l] + 1e-12f) + (v ? 0.0f : uv_off);
    }
}

/* source model (pitch f0s in cycles/sample, L harmonics) sampled on the target grid f0q, Lq */
static void resample(const mbe_parms *src, float f0s, float f0q, int Lq, float scale, float m[57], unsigned char v[57])
{
    for (int l = 1; l <= Lq; l++) {
        long ls = lroundf((float)l * f0q / f0s);
        if (ls < 1) ls = 1;
        if (ls > src->L) ls = src->L;
        m[l] = scale * src->Ml[ls];
        v[l] = (unsigned char)(src->Vl[ls] != 0);
    }
}

/* ---- staged driver: one instance; xc_step() runs one stage per call (spread over DSP blocks) ---- */
static struct {
    mbe_parms src_cur, src_prev;        /* D-STAR decoder history */
    mbe_parms dst_cur, dst_prev;        /* AMBE+2 decoder model = quantizer prediction history */
    struct ambe_enc_frame q;            /* quantizer workspace between stages */
    unsigned char in9[9];
    char src_d[49];
    float gain;
    int stage, errs, model_only;
    xc_model_t model;
    unsigned n_voice, n_other, n_errs;
} X;

void xc_init(void)
{
    mbe_parms e;
    memset(&X, 0, sizeof X);
    mbe_initMbeParms(&X.src_cur, &X.src_prev, &e);
    mbe_initMbeParms(&X.dst_cur, &X.dst_prev, &e);
    X.gain = XC_DEFAULT_GAIN;
}

void xc_set_gain(float g) { X.gain = g; }
void xc_set_model_only(int on) { X.model_only = on; }
const xc_model_t *xc_model(void) { return &X.model; }
void xc_stats(unsigned *voice, unsigned *other, unsigned *fec) { *voice = X.n_voice; *other = X.n_other; *fec = X.n_errs; }
int xc_busy(void) { return X.stage != 0; }
int xc_stage(void) { return X.stage; }

void xc_start(const unsigned char ring9[9])
{
    memcpy(X.in9, ring9, 9);
    X.stage = 1;
}

int xc_step(char ambe_d[49])
{
    switch (X.stage) {
    case 1: {                                    /* 1a: D-STAR FEC (Golay, PN demodulation) */
        unsigned char std9[9];
        char fr[4][24];
        int i;
        for (i = 0; i < 9; i++) {                /* ring bytes are bit-reversed (sent MSB first) */
            unsigned char b = X.in9[i], r = 0;
            for (int k = 0; k < 8; k++) r |= (unsigned char)(((b >> k) & 1) << (7 - k));
            std9[i] = r;
        }
        mbe_decodeDStarDVData(std9, fr);
        X.errs = mbe_eccAmbe3600x2400C0(fr);
        mbe_demodulateAmbe3600x2400Data(fr);
        X.errs += mbe_eccAmbe3600x2400Data(fr, X.src_d);
        X.n_errs += (unsigned)X.errs;
        X.stage = 2;
        return XC_BUSY;
    }
    case 2: {                                    /* 1b: D-STAR model */
        int kind = mbe_decodeAmbe2400Parms(X.src_d, &X.src_cur, &X.src_prev);
        X.src_prev = X.src_cur;
        if (kind != 0 || X.src_cur.L < 1) { X.n_other++; X.stage = 0; return XC_SILENCE; }
        if (X.model_only) {
            int l, L = X.src_cur.L > 56 ? 56 : X.src_cur.L;
            X.model.w0 = X.src_cur.w0; X.model.L = L;
            X.model.Vl[0] = 0; X.model.Ml[0] = 0.0f;
            for (l = 1; l <= L; l++) { X.model.Vl[l] = X.src_cur.Vl[l]; X.model.Ml[l] = X.src_cur.Ml[l]; }
            X.n_voice++; X.stage = 0;
            return XC_MODEL;
        }
        X.stage = 3;
        return XC_BUSY;
    }
    case 3: {                                    /* 2a: AMBE+2 pitch grid, voicing, log amplitudes */
        float m[57] = {0};
        unsigned char v[57] = {0}, bands[XC_BANDS];
        int cnt[XC_BANDS] = {0}, vot[XC_BANDS] = {0}, i;
        float f0s = X.src_cur.w0 / (2.0f * (float)M_PI);
        int b0 = pitch_code(f0s);
        float f0q = mbe_ambe2450_f0(b0);
        int Lq = mbe_ambe2450_harmonic_count(b0);
        resample(&X.src_cur, f0s, f0q, Lq, X.gain, m, v);
        for (int l = 1; l <= Lq; l++) { cnt[band_of(l) - 1]++; vot[band_of(l) - 1] += v[l]; }
        for (i = 0; i < XC_BANDS; i++) bands[i] = (unsigned char)(cnt[i] && 2 * vot[i] >= cnt[i]);
        int b1 = quantize_vuv(b0, m, bands);
        if (b1 == XC_UNVOICED_VUV) {
            b0 = XC_UNVOICED_B0;
            f0q = mbe_ambe2450_f0(b0);
            Lq = mbe_ambe2450_harmonic_count(b0);
            memset(m, 0, sizeof m);
            resample(&X.src_cur, f0s, f0q, Lq, X.gain, m, v);
        }
        memset(&X.q, 0, sizeof X.q);
        log_amplitudes(b0, b1, m, X.q.a);
        X.q.b[0] = b0; X.q.b[1] = b1;
        X.stage = 4;
        return XC_BUSY;
    }
    case 4:                                      /* 2b: mean, gain, prediction */
        X.q.cache = mbe_ambe2400_get_dct_cache();
        X.q.f0q = mbe_ambe2450_f0(X.q.b[0]);
        X.q.L = mbe_ambe2450_harmonic_count(X.q.b[0]);
        ambe_enc_mean_amplitude(&X.q);
        ambe_enc_quantize_gain(&X.q, &xc_tables, &X.dst_prev);
        ambe_enc_prediction(&X.q, &xc_tables, &X.dst_prev);
        X.stage = 5;
        return XC_BUSY;
    case 5: case 6: case 7:                      /* 3a DCTs, 3b PRBA24 search, 3c PRBA58 + HOC searches */
        xc_quantize_nearest_part(&X.q, &xc_tables, X.stage - 5);
        if (X.stage == 7) xc_refine_begin(&X.q, &xc_tables);
        X.stage++;
        return XC_BUSY;
    case 8:                                      /* 4: joint refinement of b3..b8, XC_REFINE_VISITS of 12 per call */
        if (xc_refine_step(&X.q, &xc_tables, XC_REFINE_VISITS)) X.stage = 9;
        return XC_BUSY;
    case 9: {                                    /* 5: pack + the decoder's model update (next frame's prediction) */
        mbe_parms hist = X.dst_prev;
        mbe_ambe2450_pack(X.q.b, ambe_d);
        if (mbe_decodeAmbe2450Parms(ambe_d, &X.dst_cur, &hist) == MBE_AMBE2450_FRAME_VOICE) X.dst_prev = X.dst_cur;
        X.n_voice++;
        X.stage = 0;
        return XC_VOICE;
    }
    default:
        return XC_IDLE;
    }
}

int xc_frame(const unsigned char ring9[9], char ambe_d[49])
{
    int r;
    xc_start(ring9);
    while ((r = xc_step(ambe_d)) == XC_BUSY) ;
    return r;
}
