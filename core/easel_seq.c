/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the five-stage sequencer. See easel_seq.h. */
#include "easel_seq.h"

void easel_seq_init(easel_seq_t *s)
{
    uint32_t k;
    for (k = 0; k < EASEL_SEQ_STAGES; k++) {
        s->val[k] = 0.0f;
        s->pulse[k] = 1u;
    }
    s->len = (uint8_t)EASEL_SEQ_STAGES;
    s->stage = 0u;
    s->started = 0u;
    s->step_req = s->reset_req = 0u;
    s->steps = s->pulses = 0u;
}

void easel_seq_set_stage(easel_seq_t *s, uint32_t k, float value, int pulse_on)
{
    if (k >= EASEL_SEQ_STAGES)
        return;
    s->val[k] = easel_clampf(value, 0.0f, 1.0f);
    s->pulse[k] = pulse_on ? 1u : 0u;
}

void easel_seq_set_length(easel_seq_t *s, uint32_t len)
{
    s->len = (uint8_t)(len < 3u ? 3u : (len > EASEL_SEQ_STAGES ? EASEL_SEQ_STAGES : len));
}

void easel_seq_step(easel_seq_t *s) { s->step_req = 1u; }
void easel_seq_reset(easel_seq_t *s) { s->reset_req = 1u; }
float easel_seq_value(const easel_seq_t *s) { return s->val[s->stage]; }

static void seq_advance(easel_seq_t *s, uint32_t pos, easel_events_t *out)
{
    if (!s->started) {
        s->started = 1u;                   /* stage 1 (or the reset's) plays now */
        s->stage = 0u;
    } else {
        s->stage = (uint8_t)(s->stage + 1u >= s->len ? 0u : s->stage + 1u);
    }
    s->steps++;
    if (s->pulse[s->stage]) {
        s->pulses++;
        if (out) easel_ev_add(out, pos);
    }
}

void easel_seq_run(easel_seq_t *s, const easel_events_t *adv, float *cv, uint32_t n, easel_events_t *out)
{
    uint32_t i = 0, e = 0, next;
    if (out && out == adv)                   /* no event may advance the sequencer that sent it */
        out = 0;
    if (n == 0u)
        return;
    if (s->reset_req) {
        s->reset_req = 0u;
        s->stage = 0u;
        s->started = 0u;
    }
    if (s->step_req) {                       /* the manual advance, at the first sample */
        s->step_req = 0u;
        seq_advance(s, 0u, out);
        while (adv && e < adv->n && adv->pos[e] == 0u)   /* an advance event there too: the same advance */
            e++;
    }
    while (i < n) {
        if (adv && e < adv->n && adv->pos[e] <= i) {
            uint32_t p = adv->pos[e];
            while (e < adv->n && adv->pos[e] == p)        /* one advance per sample */
                e++;
            if (p >= i && p < n)
                seq_advance(s, p, out);
        }
        next = (adv && e < adv->n && adv->pos[e] < n) ? adv->pos[e] : n;
        if (next <= i)
            next = i + 1u;                                /* (an out-of-order list: never stall) */
        if (cv) {
            float v = s->val[s->stage];
            for (; i < next; i++)
                cv[i] = v;
        } else {
            i = next;
        }
    }
}
