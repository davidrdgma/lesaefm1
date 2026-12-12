/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pulser. See easel_pulser.h. */
#include "easel_pulser.h"

#define Q8 256u                                         /* time in 1/256 samples */

void easel_pulser_init(easel_pulser_t *p, float sample_rate)
{
    p->fs = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    p->acc = 0u;
    p->per = 0u;
    p->count = 0u;
    p->mode = EASEL_PULSER_OFF;
    p->active = p->armed = 0u;
    easel_pulser_set(p, EASEL_PULSER_OFF, 0.5f);
}

void easel_pulser_set(easel_pulser_t *p, easel_pulser_mode_t mode, float period_s)
{
    uint8_t m = ((uint32_t)mode >= (uint32_t)EASEL_PULSER_COUNT) ? (uint8_t)EASEL_PULSER_OFF : (uint8_t)mode;
    uint32_t per = (uint32_t)(easel_clampf(period_s, 0.001f, 60.0f) * p->fs * (float)Q8 + 0.5f);  /* <= 2.95e9 */
    if (per != p->per) {
        if (p->per && p->acc) {                          /* keep the phase: the ramp bends, it does not jump */
            float a = (float)p->acc * ((float)per / (float)p->per);
            p->acc = a < (float)per ? (uint32_t)a : per - 1u;
        }
        p->per = per;
        p->inv_per = 1.0f / (float)per;
    }
    if (m == p->mode)
        return;
    if (m == EASEL_PULSER_OFF) {
        p->active = p->armed = 0u;
        p->acc = 0u;
    } else if (m == EASEL_PULSER_CYCLE && !p->active) {
        p->armed = 1u;                                   /* starts cycling: fires at once */
    }
    p->mode = m;
}

void easel_pulser_trigger(easel_pulser_t *p)
{
    if (p->mode != EASEL_PULSER_OFF)
        p->armed = 1u;
}

void easel_pulser_run(easel_pulser_t *p, float *cv, uint32_t n, easel_events_t *ev)
{
    uint32_t i, acc = p->acc;
    const uint32_t per = p->per;
    for (i = 0; i < n; i++) {
        if (p->armed) {                                  /* a trigger, or CYCLE just entered */
            p->armed = 0u;
            p->active = 1u;
            acc = 0u;
            p->count++;
            if (ev) easel_ev_add(ev, i);
        } else if (p->active) {
            acc += Q8;                                   /* acc < per <= 2.95e9: no overflow */
            if (acc >= per) {                            /* the period is over */
                if (p->mode == EASEL_PULSER_CYCLE) {     /* fire again, keeping the remainder: no drift */
                    acc -= per;
                    p->count++;
                    if (ev) easel_ev_add(ev, i);
                } else {                                 /* TRIG: one cycle done */
                    p->active = 0u;
                    acc = 0u;
                }
            }
        }
        if (cv) {
            float c = p->active ? 1.0f - (float)acc * p->inv_per : 0.0f;
            cv[i] = c > 0.0f ? c : 0.0f;                 /* (a long period's last step may round to -1e-7) */
        }
    }
    p->acc = acc;
}
