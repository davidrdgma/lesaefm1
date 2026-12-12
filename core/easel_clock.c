/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: MIDI clock follower. See easel_clock.h. */
#include "easel_clock.h"

void easel_clock_init(easel_clock_t *c, float sample_rate)
{
    c->pos = c->ph = 0u;
    c->div = 6u;
    c->last_t = c->anchor_t = 0u;
    c->anchor_n = 0u;
    c->ticks = 0u;
    c->per = 0.0f;
    c->gap_max = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    c->running = c->seen = c->measured = 0u;
}

void easel_clock_set_div(easel_clock_t *c, uint32_t div) { c->div = div < 1u ? 1u : (div > 96u ? 96u : div); }

void easel_clock_start(easel_clock_t *c)
{
    c->pos = c->ph = 0u;
    c->running = 1u;
}

void easel_clock_continue(easel_clock_t *c) { c->running = 1u; }

void easel_clock_stop(easel_clock_t *c) { c->running = 0u; }

int easel_clock_tick(easel_clock_t *c, uint32_t t)
{
    int fire = 0;
    uint32_t gap = t - c->last_t;        /* (wrap-safe) */
    c->ticks++;
    if (!c->seen || (float)gap > c->gap_max) {   /* the first tick, or after a long silence: measure afresh */
        c->anchor_t = t;
        c->anchor_n = 0u;
    } else {
        c->anchor_n++;
        if (c->per <= 0.0f && gap > 0u)  /* a first guess from one span */
            c->per = (float)gap;
        if (c->anchor_n >= EASEL_CLOCK_PPQN) {   /* a quarter note measured: the tempo */
            float span = (float)(t - c->anchor_t) * (1.0f / (float)EASEL_CLOCK_PPQN), r = span / c->per;
            if (c->measured && r > 0.9f && r < 1.1f)   /* the same tempo: averaged (each span's block jitter) */
                c->per += (span - c->per) * 0.25f;
            else                                 /* the first, or a new tempo: taken as it is */
                c->per = span;
            c->measured = 1u;
            c->anchor_t = t;
            c->anchor_n = 0u;
        }
    }
    c->last_t = t;
    c->seen = 1u;
    if (c->running) {
        if (c->ph == 0u)                 /* a counter, not pos % div: no integer division on the device */
            fire = 1;
        if (++c->ph >= c->div)
            c->ph = 0u;
        c->pos++;
    }
    return fire;
}

float easel_clock_period(const easel_clock_t *c) { return c->per * (float)c->div; }
