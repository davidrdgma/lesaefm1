/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: numeric helpers. Pure C99, float32, no libm, no platform headers, no malloc.
 * Everything is static inline so the core links without external symbols.
 * Requires: no -ffast-math (the magic-number rounding relies on IEEE evaluation order),
 *           round-to-nearest, no x87 excess precision.
 * Note: functions never take the address of a local variable (keeps stack protectors out of the core). */
#ifndef EASEL_MATH_H
#define EASEL_MATH_H
#include <stdint.h>

#define EASEL_MAGIC       12582912.0f          /* 1.5 * 2^23 */
#define EASEL_TWO32       4294967296.0f
#define EASEL_INV_TWO32   2.3283064365386963e-10f
#define EASEL_INC_MAX     1932735232u          /* 0.45 * 2^32, the Nyquist guard in Q32 turns */
#define EASEL_TWO_PI      6.28318530717958647692f
#define EASEL_INV_TWO_PI  0.15915494309189533577f

typedef union { float f; uint32_t u; } easel_fu_t;

/* NaN maps to lo. */
static inline float easel_clampf(float x, float lo, float hi)
{
    if (!(x >= lo)) x = lo;
    if (x > hi) x = hi;
    return x;
}

/* Round to nearest (ties to even), valid for |x| < 2^22. */
static inline float easel_rnd(float x) { return (x + EASEL_MAGIC) - EASEL_MAGIC; }

/* floor() for |x| < 2^22. */
static inline float easel_floor_s(float x)
{
    float r = easel_rnd(x);
    return (r > x) ? r - 1.0f : r;
}

/* x - floor(x), guaranteed in [0,1): a tiny negative x would give exactly 1.0f, which is mapped to 0. */
static inline float easel_frac01(float x)
{
    float f = x - easel_floor_s(x);
    return (f >= 1.0f) ? 0.0f : f;
}

/* Q32 accumulator -> float in [0,1) without any int/float conversion (exact: 23 bits). */
static inline float easel_phase01(uint32_t ph)
{
    easel_fu_t v;
    v.u = 0x3F800000u | (ph >> 9);
    return v.f - 1.0f;
}

/* sin(2*pi*t), t in turns, any |t| < 2^22. Odd polynomial of degree 9 on [-1/4, 1/4]. */
static inline float easel_sin_c(float t)
{
    float r = t - easel_rnd(t);                 /* [-0.5, 0.5] */
    float r2;
    if (r > 0.25f) r = 0.5f - r;
    else if (r < -0.25f) r = -0.5f - r;
    r2 = r * r;
    return r * (6.28318516f + r2 * (-41.3416549f + r2 * (81.6009982f + r2 * (-76.5496568f + r2 * 39.5358137f))));
}

/* 2^x, minimax degree-5 fit on [0,1): relative error < 1e-7 (+ float rounding), exact on integers; x clamped to [-126,126], NaN -> 2^-126. */
static inline float easel_exp2f(float x)
{
    float n, f, p;
    easel_fu_t s;
    x = easel_clampf(x, -126.0f, 126.0f);
    n = easel_floor_s(x);
    f = x - n;
    p = 1.0f + f * (0.693151311f + f * (0.240164459f + f * (0.0557998810f + f * (0.00901707616f + f * 0.00186710811f))));
    s.u = (uint32_t)((int32_t)n + 127) << 23;
    return p * s.f;
}

/* log2(x) for x > 0 (normal floats): exponent from the bits, then Newton on easel_exp2f (|error| < 1e-6). Four
 * exp2f: for set-up and control-rate code, not per sample. */
static inline float easel_log2f(float x)
{
    easel_fu_t v;
    float m, y, t;
    int i;
    v.f = x;
    y = (float)((int32_t)((v.u >> 23) & 0xFFu) - 127);
    v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;             /* mantissa in [1, 2) */
    m = v.f;
    t = m - 1.0f;
    for (i = 0; i < 4; i++) {
        float p = easel_exp2f(t);
        t -= (p - m) / (p * 0.693147181f);
    }
    return y + t;
}

/* turns/sample -> Q32 increment. Negative, NaN -> 0; >= 0.45 -> EASEL_INC_MAX. Round to nearest. */
static inline uint32_t easel_inc_from_turns(float t)
{
    if (!(t > 0.0f)) return 0u;
    if (t >= 0.45f) return EASEL_INC_MAX;
    {
        uint32_t v = (uint32_t)(t * EASEL_TWO32 + 0.5f);
        return (v > EASEL_INC_MAX) ? EASEL_INC_MAX : v;
    }
}

/* ---- integer increment ramp (Bresenham): goes from a to b in exactly n steps, never leaves [a,b],
 * no float, no 64-bit, no overflow: a,b <= EASEL_INC_MAX < 2^31 so the signed difference fits in int32. ---- */
typedef struct { int32_t q, r; } easel_dinc_t;     /* per-step quotient and remainder, |r| < n, sign(r) = sign(b-a) */
typedef struct { uint32_t inc; int32_t err; } easel_rs_t;

static inline easel_dinc_t easel_dinc(uint32_t a, uint32_t b, uint32_t n)
{
    easel_dinc_t k;
    int32_t diff, nn;
    if (a > EASEL_INC_MAX) a = EASEL_INC_MAX;
    if (b > EASEL_INC_MAX) b = EASEL_INC_MAX;
    nn = (n == 0u) ? 1 : (int32_t)n;           /* n <= 256 in practice; any n < 2^31 works */
    diff = (int32_t)b - (int32_t)a;
    k.q = diff / nn;                           /* C99: truncates toward zero */
    k.r = diff - k.q * nn;
    return k;
}

static inline easel_rs_t easel_ramp_step(uint32_t inc, int32_t err, easel_dinc_t k, int32_t n)
{
    easel_rs_t s;
    inc += (uint32_t)k.q;                      /* modular arithmetic, defined for unsigned */
    err += k.r;
    if (k.r >= 0) { if (err >= n)  { err -= n; inc += 1u; } }
    else          { if (err <= -n) { err += n; inc -= 1u; } }
    s.inc = inc;
    s.err = err;
    return s;
}

#endif
