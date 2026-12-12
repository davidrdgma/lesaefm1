/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: two-channel mixer. See easel_mix.h. */
#include "easel_mix.h"

void easel_mix_init(easel_mix_t *m, float level1, float level2)
{
    easel_mix_set(m, level1, level2);
    m->g[0] = m->t[0];
    m->g[1] = m->t[1];
}

void easel_mix_set(easel_mix_t *m, float level1, float level2)
{
    m->t[0] = easel_clampf(level1, 0.0f, 1.0f);
    m->t[1] = easel_clampf(level2, 0.0f, 1.0f);
}

static inline float mix_step(float g, float t)        /* one ramp step, landing exactly on t */
{
    const float s = 1.0f / (float)EASEL_MIX_RAMP;
    float d = t - g;
    return (d > s) ? g + s : ((d < -s) ? g - s : t);
}

void easel_mix_run(easel_mix_t *m, const float *a, const float *b, float *out, uint32_t n)
{
    uint32_t i;
    float g1 = m->g[0], g2 = m->g[1];
    const float t1 = m->t[0], t2 = m->t[1];
    for (i = 0; i < n; i++) {
        float y;
        g1 = mix_step(g1, t1);
        g2 = mix_step(g2, t2);
        y = g1 * a[i] + g2 * b[i];
        out[i] = (y - y == 0.0f) ? y : 0.0f;          /* NaN or inf in: silence, not noise */
    }
    m->g[0] = g1;
    m->g[1] = g2;
}
