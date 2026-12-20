#include <string.h>
#include "../internal.h"

/* OpenD74 addition: frame logic for MBE parameters the host dequantized (xombe_model, e.g. IMBE for P25), on the
   AMBE+2 set machinery and synthesis, as the D-STAR decoder (dstar/decoder.c) does with its own parameters.
   Voicing is per harmonic: vb[] carries it as a bit mask (bit l - 1 = harmonic l), read back by harm_voicing; set
   bytes count as voiced bands where the shared code only asks how much of a set is voiced. */

static void harm_voicing(const uint8_t vb[8], float f0, int L, uint8_t vh[XOMBE_LMAX + 1])
{
    int l;
    (void)f0;
    memset(vh, 0, XOMBE_LMAX + 1);
    for (l = 1; l <= L && l <= XOMBE_LMAX; l++)
        vh[l] = (uint8_t)((vb[(l - 1) >> 3] >> ((l - 1) & 7)) & 1);
}

static const struct xombe_dec_rules model_rules = {harm_voicing, 0.0098f};

static void play_pair(xombe_dec_core *d, const xombe_set *s)
{
    d->p1 = *s;
    d->p1.repeat = 1;
    d->p2 = *s;
    d->p2.repeat = 0;
}

static void decided(xombe_dec_core *d, int c)
{
    d->decision.conceal = (enum xombe_conceal)c;
    d->decision.run = d->run;
    d->decision.mute_src = c == XOMBE_CONCEAL_MUTE ? d->mute_src : -1;
    d->prev_concealed = c != XOMBE_CONCEAL_NONE;
}

static void model_start(xombe_dec *dec, const uint8_t bits[7], unsigned flags)
{
    const xombe_model *m = (const xombe_model *)(const void *)bits;
    xombe_dec_core *d = &dec->c;
    xombe_decision *dc = &d->decision;
    int c = XOMBE_CONCEAL_NONE;
    d->frame++;
    d->eps_t = dec->err_t;
    d->eps_1 = dec->err_1;
    dc->e0 = dc->e1 = -1;
    if ((flags & XOMBE_FLAG_LOST) || !m || m->cls == XOMBE_MODEL_BAD) {
        dc->cls = XOMBE_CLASS_ERASURE;
        c = xombe__conceal_decide(d, 1, 0);
        play_pair(d, c == XOMBE_CONCEAL_MUTE ? &d->mute : &d->played);
    } else if (m->cls == XOMBE_MODEL_SILENCE) {
        xombe_set z;
        dc->cls = XOMBE_CLASS_SILENCE;
        xombe__conceal_decide(d, 0, 0);
        xombe__dec_silence_set(&z);
        play_pair(d, &z);
        xombe__pred_store_other(&d->pi, XOMBE_CLASS_SILENCE);
    } else {
        dc->cls = XOMBE_CLASS_VOICE;
        c = xombe__conceal_decide(d, 0, 0);
        if (c != XOMBE_CONCEAL_NONE) {
            play_pair(d, c == XOMBE_CONCEAL_MUTE ? &d->mute : &d->played);
        } else {
            xombe_params p;
            xombe_set s;
            uint8_t vb[8];
            int l;
            memset(&p, 0, sizeof(p));
            memset(vb, 0, sizeof(vb));
            p.L = m->L < 1 ? 1 : m->L > XOMBE_LMAX ? XOMBE_LMAX : m->L;
            p.f0 = m->f0;
            for (l = 1; l <= p.L; l++) {
                p.a[l] = xombe__clamp_amp(m->a[l]);
                if (m->vl[l])
                    vb[(l - 1) >> 3] |= (uint8_t)(1u << ((l - 1) & 7));
            }
            XOMBE_TAP(d, XOMBE_STAGE_DEQUANT, p.f0, p.a + 1, p.L);
            xombe__smooth(d, p.a, p.L, p.f0);
            XOMBE_TAP(d, XOMBE_STAGE_SMOOTH, p.f0, p.a + 1, p.L);
            xombe__dec_set_from_params(&s, XOMBE_CLASS_VOICE, p.f0, p.L, p.a, vb);
            xombe__dec_play(d, &s, vb, &p, vb);
        }
    }
    decided(d, c);
}

static const struct xombe_dec_ops model_ops = {model_start};

xombe_dec *xombe__dec_init_model(void *mem)
{
    xombe_dec *d = mem;
    if (!d)
        return NULL;
    xombe__dec_reset(d);
    d->c.rules = &model_rules;
    d->ops = &model_ops;
    return d;
}
