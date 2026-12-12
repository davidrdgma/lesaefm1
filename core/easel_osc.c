/* SPDX-License-Identifier: MPL-2.0 */
#include "easel_osc.h"

/* sin(2*pi*t), t in [0,1): fold to [-1/4, 1/4] turns, then the Taylor series of sin(y) to y^11 (y in [-pi/2, pi/2]:
 * truncation error ~6e-8). Single precision only; no division, no libm. */
float easel_sin_turns(float t)
{
    float y, y2;
    if (t > 0.5f)
        t -= 1.0f;                       /* (-0.5, 0.5] */
    if (t > 0.25f)
        t = 0.5f - t;                    /* sin(pi - x) = sin(x) */
    else if (t < -0.25f)
        t = -0.5f - t;
    y = t * 6.28318530718f;
    y2 = y * y;
    return y * (1.0f + y2 * (-1.66666667e-1f + y2 * (8.33333333e-3f + y2 * (-1.98412698e-4f +
           y2 * (2.75573192e-6f + y2 * -2.50521084e-8f)))));
}

void easel_osc_init(easel_osc_t *o, float sample_rate)
{
    o->phase = 0.0f;
    o->inc = 0.0f;
    o->inv_sr = 1.0f / sample_rate;
    o->max_inc = 0.45f;
}

void easel_osc_set_freq(easel_osc_t *o, float hz)
{
    float inc = hz * o->inv_sr;
    o->inc = inc < 0.0f ? 0.0f : inc > o->max_inc ? o->max_inc : inc;
}

void easel_osc_render(easel_osc_t *o, float *out, uint32_t n)
{
    uint32_t i;
    float p = o->phase, inc = o->inc;
    for (i = 0; i < n; i++) {
        out[i] = easel_sin_turns(p);
        p += inc;
        if (p >= 1.0f)
            p -= 1.0f;
    }
    o->phase = p;
}
