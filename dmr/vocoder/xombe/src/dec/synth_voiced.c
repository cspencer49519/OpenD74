#include <string.h>
#include "dkernels.h"

#define WT_SIZE XOMBE_WT_SIZE
/* epochs per half-frame: tracks stay below 0.0625 cycles/sample (500 Hz), so at most 6 in 84 samples */
#define EPOCH_MAX 8
/* octave jumps below OCTAVE_MAX, the epoch track follows the octave instead of jumping
   doubled: previous f0 between OCTAVE_UP_LO and OCTAVE_UP_HI of the current
   halved: current f0 between OCTAVE_DOWN_LO and OCTAVE_DOWN_HI of the previous */
#define OCTAVE_UP_LO 0.4f
#define OCTAVE_UP_HI 0.6f
#define OCTAVE_DOWN_LO 0.41667f
#define OCTAVE_DOWN_HI 0.625f
#define OCTAVE_MAX XOMBE_HZ(250.0f)

/* epochs of a pitch track over a half-frame of N samples: phase (in periods) starts at th0, frequency ramps
   linearly from fs to fs + delta, so the phase at n is th0 + n*(fs + n*delta/(2N)), the running sum of the
   midpoint frequencies fs + (n + 1/2)*delta/N, evaluated in closed form so float rounding does not accumulate
   each integer the phase reaches is an epoch. within its sample the phase is th + u*inc + h*u*(u - 1), inc the
   sample's increment, h = delta/(2N), the epoch placed by linear interpolation u = (k - th)/inc, then one
   Newton step on the curvature term. returns the epoch count (floor of the phase at N), that phase in *th_end */
static int epoch_track(float th0, float fs, float delta, int N, float t[EPOCH_MAX], float *th_end)
{
    float h = 0.5f * delta / (float)N, th = th0;
    int n, k = 1, count = 0;
    for (n = 0; n < N; n++) {
        float m = (float)(n + 1), next = th0 + m * (fs + h * m), inc = next - th;
        while ((float)k <= next && count < EPOCH_MAX) {
            float u = ((float)k - th) / inc;
            u -= h * u * (u - 1.0f) / (inc + h * (2.0f * u - 1.0f));
            t[count++] = (float)n + u;
            k++;
        }
        th = next;
    }
    *th_end = th;
    return count;
}

void xombe__synth_voiced(xombe_dec *d, const xombe_set *cur, const float *M, const uint8_t *vh, int cur_voiced,
                         int N, float *out)
{
    xombe__synth_voiced_wt(d, cur, M, vh, cur_voiced, N, out, 0);
}

/* OpenD74: xombe__synth_voiced in two time slices, the previous set's pitch track (_a) and the current one's (_b);
   wt = the current set's wavetable when the caller already built it (xombe__dk_wavetable), 0 = build it here.
   One decoder instance: the state between the halves is static. */
static struct {
    int pv, cv, any, up, down, K;
    float fs, pc, ec_start, ec, delta, phi, t_old_last;
} vs;

void xombe__synth_voiced_a(xombe_dec *d, const xombe_set *cur, int cur_voiced, int N, float *out)
{
    float old[XOMBE_HALF_MAX + XOMBE_TAIL], inv_N = 1.0f / (float)N, t_old[EPOCH_MAX];
    float fp = d->prev_f0, fc = cur->f0, fe = 0.0f, per_p = 1.0f / fp;
    int k, n;
    vs.pv = d->prev_voiced; vs.cv = cur_voiced; vs.any = vs.pv || vs.cv;
    vs.fs = 0.0f; vs.pc = d->pitch_phase; vs.ec_start = vs.ec = d->epoch; vs.phi = vs.pc;
    vs.up = vs.down = 0; vs.K = 0;
    if (vs.pv && vs.cv) {
        vs.fs = fp;
        if (OCTAVE_UP_LO * fc < fp && fp < OCTAVE_UP_HI * fc && fp < OCTAVE_MAX) {
            vs.up = 1;
            fe = fc / 2.0f;
        } else if (OCTAVE_DOWN_LO * fp < fc && fc < OCTAVE_DOWN_HI * fp && fc < OCTAVE_MAX) {
            vs.down = 1;
            fe = 2.0f * fc;
        } else {
            fe = fc;
        }
    } else if (vs.pv) {
        vs.fs = fe = fp;
    } else if (vs.cv) {
        vs.fs = fe = fc;
    }
    vs.delta = fe - vs.fs;
    if (vs.any)
        vs.K = epoch_track(vs.pc, vs.fs, vs.delta, N, t_old, &vs.phi);
    vs.t_old_last = vs.K > 0 ? t_old[vs.K - 1] : 0.0f;

    memset(old, 0, sizeof(old));
    memcpy(old, d->tail, sizeof(d->tail));
    if (vs.pv)
        for (k = 0; k < vs.K; k++)
            xombe__dk_add_grain(old, N, t_old[k], fp, per_p, d->wprev);
    for (n = 0; n < N; n++)
        out[n] += (1.0f - (float)n * inv_N) * old[n];
}

void xombe__synth_voiced_b(xombe_dec *d, const xombe_set *cur, const float *M, const uint8_t *vh, int N, float *out,
                           const float *wt)
{
    float wbuf[WT_SIZE], fresh[XOMBE_HALF_MAX + XOMBE_TAIL], inv_N = 1.0f / (float)N, t_new[EPOCH_MAX];
    const float *wcur = wt ? wt : wbuf;
    float fc = cur->f0, per_c = 1.0f / fc, phi_new = 0.0f, per_p = 1.0f / d->prev_f0;
    int K_new = 0, k, n;

    memset(fresh, 0, sizeof(fresh));
    if (vs.cv) {
        float pp = vs.pc, dp = vs.delta, fsp = vs.fs;
        if (!wt)
            xombe__dk_wavetable(cur, M, vh, wbuf);
        /* across an octave jump the new track runs at twice (up) or half (down) the old one's rate */
        if (vs.up) {
            pp = 2.0f * vs.pc;
            if (pp >= 1.0f) {
                pp -= 1.0f;
                vs.ec = -(pp / 2.0f) * per_p;
            }
            dp = 2.0f * vs.delta;
            fsp = 2.0f * vs.fs;
        } else if (vs.down) {
            pp = vs.pc / 2.0f;
            dp = vs.delta / 2.0f;
            fsp = vs.fs / 2.0f;
        }
        K_new = epoch_track(pp, fsp, dp, N, t_new, &phi_new);
        xombe__dk_add_grain(fresh, N, vs.ec, fc, per_c, wcur);
        for (k = 0; k < K_new; k++)
            xombe__dk_add_grain(fresh, N, t_new[k], fc, per_c, wcur);
    }
    for (n = 0; n < N; n++)
        out[n] += ((float)n * inv_N) * fresh[n];
    memcpy(d->tail, fresh + N, sizeof(d->tail));

    if (!vs.any) {
        d->pitch_phase = 0.0f;
        d->epoch = 0.0f;
    } else {
        d->pitch_phase = vs.cv ? phi_new - K_new : vs.phi - vs.K;
        if (vs.cv && K_new > 0)
            d->epoch = t_new[K_new - 1] - N;
        else if (vs.pv && vs.K > 0)
            d->epoch = vs.t_old_last - N;
        else
            d->epoch = vs.ec_start - N;
    }
    if (vs.cv)
        memcpy(d->wprev, wcur, sizeof(wbuf));
    d->prev_f0 = cur->f0;
    d->prev_voiced = vs.cv;
}

void xombe__synth_voiced_wt(xombe_dec *d, const xombe_set *cur, const float *M, const uint8_t *vh, int cur_voiced,
                            int N, float *out, const float *wt)
{
    xombe__synth_voiced_a(d, cur, cur_voiced, N, out);
    xombe__synth_voiced_b(d, cur, M, vh, N, out, wt);
}
