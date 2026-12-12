// SPDX-License-Identifier: GPL-2.0-or-later
/* DSP support for the transcoder object (linked into xcode.o, then made local):
   memmove/memcmp (hook.c has memcpy/memset) and the synthesis entry points mbelib-neo's decoder files
   reference but the transcoder never calls (they abort to a tight loop if ever reached). */
#include <stddef.h>
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *p = d; const unsigned char *q = s;
    if (p < q) while (n--) *p++ = *q++;
    else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p < *q ? -1 : 1;
    return 0;
}
#define STUB(n) int n(void) __attribute__((weak)); int n(void) { for (;;) ; return 0; }
STUB(mbe_advance_subframes) STUB(mbe_dvsi_noise_skip_frame) STUB(mbe_fft_plan_alloc) STUB(mbe_fft_plan_free)
STUB(mbe_floattoshort) STUB(mbe_floattoshort_nearest) STUB(mbe_spec_frame_noise) STUB(mbe_subframe_state_adopt)
STUB(mbe_subframe_state_is_marked) STUB(mbe_synthesize_subframes) STUB(mbe_applyAdaptiveSmoothing)
STUB(mbe_applyAdaptiveSmoothingWithRm0Limit) STUB(mbe_golay2312Soft) STUB(mbe_isMaxFrameRepeat)
STUB(mbe_requiresMuting) STUB(mbe_seedComfortNoiseRng) STUB(mbe_seedUnvoicedNoiseLcg)
STUB(mbe_synthesizeComfortNoisef) STUB(mbe_synthesizeUniformNoisef) STUB(mbe_synthesizeUnvoicedFFTFrom)
void m_sincosf(float x, float *s, float *c);
void sincosf(float x, float *s, float *c) { m_sincosf(x, s, c); }
