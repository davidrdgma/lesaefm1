/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: low pass gate. See easel_lpg.h. */
#include "easel_lpg.h"

/* log2(x) for x > 0, init only: exponent from the bits, then Newton on easel_exp2f (|error| < 1e-6). */
static float lpg_log2(float x)
{
    easel_fu_t v;
    float m, y;
    int i;
    v.f = x;
    y = (float)((int32_t)((v.u >> 23) & 0xFFu) - 127);
    v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;             /* mantissa in [1, 2) */
    m = v.f;
    {
        float t = m - 1.0f;
        for (i = 0; i < 4; i++) {
            float p = easel_exp2f(t);
            t -= (p - m) / (p * 0.693147181f);
        }
        y += t;
    }
    return y;
}

void easel_lpg_init(easel_lpg_t *g, float sample_rate)
{
    float fs = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    float t = EASEL_LPG_FC_MIN / (2.0f * fs);             /* pi fc / fs in turns of 2 pi */
    float G = easel_sin_c(t) / easel_sin_c(t + 0.25f);    /* tan(pi fc / fs) */
    g->k_min = G / (1.0f + G);
    g->oct = lpg_log2(EASEL_LPG_K_MAX / g->k_min);
    g->s1 = g->s2 = 0.0f;
    g->mode = g->prev = EASEL_LPG_BOTH;
    g->xf = 0u;
}

int easel_lpg_set_mode(easel_lpg_t *g, easel_lpg_mode_t m)
{
    uint8_t mm = ((uint32_t)m >= (uint32_t)EASEL_LPG_COUNT) ? (uint8_t)EASEL_LPG_BOTH : (uint8_t)m;
    if (mm == g->mode)
        return 1;
    if (g->xf)
        return 0;
    g->prev = g->mode;
    g->mode = mm;
    g->xf = EASEL_LPG_XFADE;
    return 1;
}

float easel_lpg_k(const easel_lpg_t *g, float cell)
{
    float k = g->k_min * easel_exp2f(easel_clampf(cell, 0.0f, 1.0f) * g->oct);
    return k > EASEL_LPG_K_MAX ? EASEL_LPG_K_MAX : k;
}

static inline float lpg_out(uint8_t mode, float x, float lp, float l)
{
    if (mode == EASEL_LPG_VCA)
        return l * x;
    if (mode == EASEL_LPG_LPF) {
        float a = l * EASEL_LPG_LEAK;
        return (a < 1.0f ? a : 1.0f) * lp;
    }
    return l * lp;
}

void easel_lpg_run(easel_lpg_t *g, float *x, const float *cell, uint32_t n)
{
    uint32_t i;
    float s1 = g->s1, s2 = g->s2;
    const float inv_xf = 1.0f / (float)EASEL_LPG_XFADE;
    if (!(s1 >= -2.0f && s1 <= 2.0f && s2 >= -2.0f && s2 <= 2.0f))   /* NaN / inf got in: start again */
        s1 = s2 = 0.0f;
    for (i = 0; i < n; i++) {
        float l = easel_clampf(cell[i], 0.0f, 1.0f), in = x[i], k, v, y1, y2, y;
        k = g->k_min * easel_exp2f(l * g->oct);
        if (k > EASEL_LPG_K_MAX)
            k = EASEL_LPG_K_MAX;
        v = (in - s1) * k;
        y1 = v + s1;
        s1 = y1 + v;
        v = (y1 - s2) * k;
        y2 = v + s2;
        s2 = y2 + v;
        y = lpg_out(g->mode, in, y2, l);
        if (g->xf) {
            float w = (float)g->xf * inv_xf;                /* weight of the old mode: 1 -> 1/256 */
            y += w * (lpg_out(g->prev, in, y2, l) - y);
            g->xf--;
        }
        x[i] = y;
    }
    if (s1 > -1e-20f && s1 < 1e-20f)                       /* no denormals in a long silence */
        s1 = 0.0f;
    if (s2 > -1e-20f && s2 < 1e-20f)
        s2 = 0.0f;
    g->s1 = s1;
    g->s2 = s2;
}
