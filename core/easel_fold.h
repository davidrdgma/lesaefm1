/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: wavefolders. Pure C99, float32, no libm. fold_bias is reserved and NOT implemented. */
#ifndef EASEL_FOLD_H
#define EASEL_FOLD_H
#include "easel_math.h"

#define EASEL_FOLD_BETA_MAX  25.132741228718345f      /* 8*pi */

/* Hard (triangular) fold: F(u) = 1 - |((u+1) mod 4) - 2|, u = g*x. Transparent for g = 1, |x| <= 1. Needs |g*x| < 2^22. */
static inline float easel_fold_hard(float x, float g)
{
    float v = x * g + 1.0f;
    float a;
    v = v - 4.0f * easel_floor_s(v * 0.25f);
    a = v - 2.0f;
    if (a < 0.0f) a = -a;
    return 1.0f - a;
}

/* Smooth fold: y = x + w (sin(beta x) - x), w = min(2 beta / pi, 1).  beta = 0 -> y = x exactly.
 * |y| <= max(|x|, 1) because y is a convex combination of x and sin(beta x). */
static inline float easel_fold_smooth(float x, float beta)
{
    float w = 0.63661977236758134f * beta;
    if (w > 1.0f) w = 1.0f;
    return x + w * (easel_sin_c(beta * x * EASEL_INV_TWO_PI) - x);
}

#endif
