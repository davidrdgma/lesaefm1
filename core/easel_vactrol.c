/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: vactrol response. See easel_vactrol.h. */
#include "easel_vactrol.h"

void easel_vactrol_init(easel_vactrol_t *v, float sample_rate)
{
    float fs = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    v->l = 0.0f;
    v->a_on = 1.0f / (1.0f + EASEL_VAC_TAU_ON * fs);
    v->a_fast = 1.0f / (1.0f + EASEL_VAC_TAU_FAST * fs);
    v->a_slow = 1.0f / (1.0f + EASEL_VAC_TAU_SLOW * fs);
}

void easel_vactrol_run(easel_vactrol_t *v, float *ctl, uint32_t n)
{
    uint32_t i;
    float l = v->l, da = v->a_fast - v->a_slow;
    if (!(l >= 0.0f && l <= 1.0f))           /* NaN or out of range: start dark */
        l = 0.0f;
    for (i = 0; i < n; i++) {
        float d = easel_clampf(ctl[i], 0.0f, 1.0f);
        if (d > l)
            l += (d - l) * v->a_on;
        else {
            l += (d - l) * (v->a_slow + da * l);
            if (l < EASEL_VAC_FLOOR && d <= 0.0f)
                l = 0.0f;
        }
        ctl[i] = l;
    }
    v->l = l;
}
