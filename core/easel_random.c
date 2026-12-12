/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Source of Uncertainty. See easel_random.h. */
#include "easel_random.h"

void easel_random_init(easel_random_t *r, uint32_t seed)
{
    uint32_t k;
    r->s = seed ? seed : 0x2081A5EDu;
    r->count = 0u;
    for (k = 0; k < EASEL_RND_N; k++)
        r->v[k] = r->sm[k] = 0.5f;
}

uint32_t easel_random_u32(easel_random_t *r)       /* xorshift32 (Marsaglia 13, 17, 5): period 2^32 - 1 */
{
    uint32_t x = r->s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->s = x;
    return x;
}

void easel_random_trigger(easel_random_t *r)
{
    uint32_t k;
    for (k = 0; k < EASEL_RND_N; k++)
        r->v[k] = (float)(easel_random_u32(r) >> 8) * (1.0f / 16777216.0f);   /* exact: 24 bits, 0 .. 1 - 2^-24 */
    r->count++;
}

void easel_random_smooth(easel_random_t *r, uint32_t n, float sample_rate, float tau_s)
{
    uint32_t k;
    float d = easel_clampf(tau_s, 0.0f, 10.0f) * easel_clampf(sample_rate, 8000.0f, 192000.0f) + (float)n;
    float a = d > 0.0f ? (float)n / d : 1.0f;
    for (k = 0; k < EASEL_RND_N; k++)
        r->sm[k] += (r->v[k] - r->sm[k]) * a;
}
