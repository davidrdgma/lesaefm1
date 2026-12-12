/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: portamento. See easel_glide.h. */
#include "easel_glide.h"

#define GLIDE_LOG2E 1.44269504f          /* 1 / ln 2 */

/* The state is the distance to the target, not the pitch: a small step taken off a pitch near 69 would round away
 * (half an ulp of 69 is 3.8e-6 st), and the glide would stall short of its target. The distance has no such floor. */

void easel_glide_init(easel_glide_t *g, float sample_rate, float note)
{
    g->fs = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    g->tgt = easel_clampf(note, 0.0f, 127.0f);
    g->d = 0.0f;
    g->cur = g->tgt;
}

void easel_glide_set(easel_glide_t *g, float note, int glide)
{
    float t = easel_clampf(note, 0.0f, 127.0f);
    g->d = glide ? g->cur - t : 0.0f;    /* from where it is now */
    g->tgt = t;
    g->cur = t + g->d;
}

float easel_glide_run(easel_glide_t *g, uint32_t n, float time_s)
{
    float tau = easel_clampf(time_s, 0.0f, EASEL_GLIDE_MAX_S) * (1.0f / 3.0f), d = g->d;
    if (tau <= 0.0f || !(d == d))
        d = 0.0f;
    else if (d != 0.0f) {
        d *= easel_exp2f(-(float)n * GLIDE_LOG2E / (tau * g->fs));
        if (d > -1e-4f && d < 1e-4f)     /* within 1e-4 st: there */
            d = 0.0f;
    }
    g->d = d;
    g->cur = g->tgt + d;
    return g->cur;
}
