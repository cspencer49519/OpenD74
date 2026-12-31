/* Freestanding float math for the DSP vocoder (single precision, ~1e-6 rel). */
#include <stdint.h>
#include "mini_libc.h"

#define PI_F      3.14159265358979f
#define TWO_PI_F  6.28318530717959f
#define INV_2PI_F 0.159154943091895f
#define LN2_F     0.693147180559945f

static float wrap_pi(float x)
{
    float k = x * INV_2PI_F;
    int n = (int)(k >= 0 ? k + 0.5f : k - 0.5f);
    return x - (float)n * TWO_PI_F;           /* [-pi, pi] */
}

/* sin on [-pi/2, pi/2]: odd polynomial, max err ~1e-7 */
static float sin_core(float x)
{
    float x2 = x * x;
    return x * (1.0f + x2 * (-1.6666667e-1f + x2 * (8.3333310e-3f + x2 * (-1.9840874e-4f +
                x2 * (2.7525562e-6f + x2 * -2.3889859e-8f)))));
}

void m_sincosf(float x, float *s, float *c)
{
    float r = wrap_pi(x), cs = 1.0f;
    /* reflect into [-pi/2, pi/2]: sin(pi - r) = sin r, cos(pi - r) = -cos r */
    if (r > 0.5f * PI_F) { r = PI_F - r; cs = -1.0f; }
    else if (r < -0.5f * PI_F) { r = -PI_F - r; cs = -1.0f; }
    {
        float x2 = r * r;
        /* even polynomial for cos on [-pi/2, pi/2], max err ~1e-7 */
        float cv = 1.0f + x2 * (-0.5f + x2 * (4.1666664e-2f + x2 * (-1.3888664e-3f +
                   x2 * (2.4800802e-5f + x2 * (-2.7538346e-7f + x2 * 2.0e-9f)))));
        *s = sin_core(r);
        *c = cs * cv;
    }
}

float m_sinf(float x) { float s, c; m_sincosf(x, &s, &c); return s; }
float m_cosf(float x) { float s, c; m_sincosf(x, &s, &c); return c; }

float m_fabsf(float x) { return x < 0 ? -x : x; }

float m_sqrtf(float x)
{
    union { float f; uint32_t u; } v;
    float y;
    if (x <= 0) return 0;
    v.f = x;
    v.u = 0x5F3759DFu - (v.u >> 1);           /* 1/sqrt initial guess */
    y = v.f;
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return x * y;
}

float m_expf(float x)
{
    union { float f; uint32_t u; } v;
    float n, r, p;
    if (x > 88.0f) x = 88.0f;
    if (x < -87.0f) return 0.0f;
    n = (float)(int)(x * 1.44269504f + (x >= 0 ? 0.5f : -0.5f));
    r = x - n * LN2_F;                         /* |r| <= ln2/2 */
    p = 1.0f + r * (1.0f + r * (0.5f + r * (1.6666667e-1f + r * (4.1666667e-2f +
              r * (8.3333333e-3f + r * 1.3888889e-3f)))));
    v.u = (uint32_t)((int)n + 127) << 23;
    return p * v.f;
}

float m_logf(float x)
{
    union { float f; uint32_t u; } v;
    int e;
    float m, t, t2;
    if (x <= 0) return -1e30f;
    v.f = x;
    e = (int)((v.u >> 23) & 0xFF) - 127;
    v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;  /* m in [1,2) */
    m = v.f;
    if (m > 1.41421356f) { m *= 0.5f; e++; }
    t = (m - 1.0f) / (m + 1.0f);               /* atanh series */
    t2 = t * t;
    return 2.0f * t * (1.0f + t2 * (0.33333333f + t2 * (0.2f + t2 * (0.14285714f + t2 * 0.11111111f))))
           + (float)e * LN2_F;
}

float m_powf(float x, float y)
{
    if (x <= 0) return 0;
    return m_expf(y * m_logf(x));
}

static uint32_t rng = 0x2545F491u;
int m_rand_const;
int m_rand(void) { if (m_rand_const) return 16384; rng = rng * 1103515245u + 12345u; return (int)((rng >> 16) & 0x7FFF); }
void m_srand(unsigned s) { rng = s; }

#ifdef __TMS320C6X__
/* 64-bit unsigned division (xombe's running error rate, once per frame): libgcc's version pulls in its unwinder
   (abort, __exidx_*), which this image does not have */
unsigned long long __c6xabi_divull(unsigned long long n, unsigned long long d)
{
    unsigned long long q = 0, r = 0;
    int i;
    for (i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= 1ull << i; }
    }
    return q;
}
#endif
