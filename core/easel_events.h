/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the triggers of one audio block, by sample position. Pure C99, header only, no libm, no malloc.
 * The common currency of the event sources (the pulser today, the five-stage sequencer later): a source appends its
 * events in time order; the app walks them to cut the block where something happens (envelope strikes, new random
 * values, a new step). At most EASEL_EV_MAX per block: more are dropped and counted. */
#ifndef EASEL_EVENTS_H
#define EASEL_EVENTS_H
#include <stdint.h>

#define EASEL_EV_MAX 16u

typedef struct {
    uint16_t n;                          /* events this block */
    uint16_t pos[EASEL_EV_MAX];          /* their sample positions, non-decreasing */
    uint32_t dropped;                    /* events lost to a full list, ever */
} easel_events_t;

static inline void easel_ev_clear(easel_events_t *e) { e->n = 0u; }

static inline int easel_ev_add(easel_events_t *e, uint32_t pos)   /* 1: kept, 0: dropped */
{
    if (e->n >= EASEL_EV_MAX) {
        e->dropped++;
        return 0;
    }
    e->pos[e->n++] = (uint16_t)pos;
    return 1;
}

static inline int easel_ev_at(const easel_events_t *e, uint32_t pos)   /* is there an event at pos? */
{
    uint32_t i;
    for (i = 0; i < e->n; i++)
        if (e->pos[i] == pos)
            return 1;
    return 0;
}

static inline uint32_t easel_ev_next(const easel_events_t *e, uint32_t after, uint32_t end)   /* first > after, or end */
{
    uint32_t i;
    for (i = 0; i < e->n; i++)
        if (e->pos[i] > after && e->pos[i] < end)
            return e->pos[i];
    return end;
}

/* d gets the events of s at the positions it lacks, kept in time order (one event per position: two sources striking
 * the same sample give one). d and s must differ. */
static inline void easel_ev_merge(easel_events_t *d, const easel_events_t *s)
{
    uint32_t i, j;
    if (d == s)
        return;
    for (i = 0; i < s->n; i++) {
        uint16_t p = s->pos[i];
        if (easel_ev_at(d, p))
            continue;
        if (d->n >= EASEL_EV_MAX) {
            d->dropped++;
            continue;
        }
        for (j = d->n; j > 0u && d->pos[j - 1u] > p; j--)
            d->pos[j] = d->pos[j - 1u];
        d->pos[j] = p;
        d->n++;
    }
}
#endif
