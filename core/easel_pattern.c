/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pattern sequencer. See easel_pattern.h. No struct copies (no memcpy for a compiler to emit). */
#include "easel_pattern.h"

#define FULL_POS (EASEL_PAT_STEPS * EASEL_PAT_POS_STEP)   /* 64 steps: 805,306,368 (fits 32 bits) */
#define FULL_SUB (EASEL_PAT_STEPS * EASEL_PAT_SUB)

void easel_pat_clear(easel_pattern_t *p, uint32_t steps)
{
    p->n = 0;
    p->steps = (uint8_t)(steps < 1u ? 1u : steps > EASEL_PAT_STEPS ? EASEL_PAT_STEPS : steps);
}

int easel_pat_valid(const easel_pattern_t *p)
{
    uint32_t i;
    if (p->steps < 1u || p->steps > EASEL_PAT_STEPS || p->n > EASEL_PAT_NOTES)
        return 0;
    for (i = 0; i < p->n; i++) {
        const easel_pat_note_t *e = &p->ev[i];
        if (e->len < 1u || (uint32_t)e->t + e->len > FULL_SUB || e->note > 127u || e->vel < 1u || e->vel > 127u)
            return 0;
        if (i && (uint32_t)e->t < (uint32_t)p->ev[i - 1u].t + p->ev[i - 1u].len)
            return 0;
    }
    return 1;
}

uint32_t easel_pat_loop(const easel_pattern_t *p)
{
    uint32_t s = p->steps < 1u ? 1u : p->steps > EASEL_PAT_STEPS ? EASEL_PAT_STEPS : p->steps;
    return s * EASEL_PAT_POS_STEP;
}

/* ------------------------------------------------------------------ player --- */
static uint32_t note_end(const easel_pattern_t *p, uint32_t i)   /* its end, cut at the loop's end */
{
    uint32_t e = (uint32_t)p->ev[i].t + p->ev[i].len, l = easel_pat_loop(p) / EASEL_PAT_POS_SUB;
    return (e < l ? e : l) * EASEL_PAT_POS_SUB;
}

void easel_pat_play_start(easel_pat_player_t *pl, uint32_t pos)
{
    pl->pos = pos;
    pl->cur = -1;
    pl->cur_end = 0;
    pl->next = 0xFFu;                    /* (found at the first run: the first note at or after pos) */
    pl->fresh = 0;
    pl->loops = 0;
}

void easel_pat_play_silence(easel_pat_player_t *pl) { pl->cur = -1; }

void easel_pat_play_cue(easel_pat_player_t *pl, const easel_pattern_t *p, uint32_t before)
{
    uint32_t L = easel_pat_loop(p);
    if (!before) {
        easel_pat_play_start(pl, 0);
        return;
    }
    if (before > L)
        before = L;
    pl->pos = L - before;
    pl->next = p->n;                     /* no note before the start */
    pl->cur = -1;
    pl->cur_end = 0;
    pl->fresh = 0;
    pl->loops = 0xFFFFFFFFu;             /* (0 at the loop's start) */
}

int easel_pat_play_cued(const easel_pat_player_t *pl) { return pl->loops == 0xFFFFFFFFu; }

void easel_pat_play_run(easel_pat_player_t *pl, const easel_pattern_t *p, uint32_t adv, easel_pat_out_t *o)
{
    uint32_t L = easel_pat_loop(p), left = adv;
    int fresh = 0;
    o->on = 0;
    if (pl->pos >= L) {                  /* the loop shortened under it: from the start */
        pl->pos = 0;
        pl->next = 0;
        pl->cur_end = 0;
    }
    if (pl->next == 0xFFu) {             /* a start: the first note at or after the position */
        pl->next = 0;
        while (pl->next < p->n && (uint32_t)p->ev[pl->next].t * EASEL_PAT_POS_SUB < pl->pos)
            pl->next++;
    }
    if (pl->next > p->n)                 /* (the pattern changed under it) */
        pl->next = p->n;
    if (pl->cur >= 0 && ((uint32_t)pl->cur >= p->n || pl->cur_end <= pl->pos))
        pl->cur = -1;                    /* a note held through the last block only (shorter than it), or past its end */
    for (;;) {                           /* each piece up to the loop's end: the notes begun by its end (each once a
                                          * loop: `next`), the one sounding ended there */
        uint32_t seg = left < L - pl->pos ? left : L - pl->pos, e = pl->pos + seg;
        while (pl->next < p->n && (uint32_t)p->ev[pl->next].t * EASEL_PAT_POS_SUB <= e &&
               (uint32_t)p->ev[pl->next].t * EASEL_PAT_POS_SUB < L) {   /* (a note at or past the loop's end, LENGTH
                                          * shortened: kept, never played) */
            uint32_t i = pl->next++;     /* a note begins: the one before it ends (monophonic) */
            pl->cur = (int16_t)i;
            pl->cur_end = note_end(p, i);
            fresh = 1;
            o->on = 1;
        }
        if (pl->cur >= 0 && !fresh && pl->cur_end <= e)
            pl->cur = -1;
        pl->pos = e;
        left -= seg;
        if (pl->pos >= L) {              /* the loop's end: every note ends (one just begun: after the next block), and
                                          * the notes at the start begin (the piece of 0 that follows) */
            pl->pos = 0;
            pl->next = 0;
            pl->loops++;
            if (pl->cur >= 0) {
                if (fresh)
                    pl->cur_end = 0;
                else
                    pl->cur = -1;
            }
            continue;
        }
        if (!left)
            break;
    }
    pl->fresh = (uint8_t)fresh;
    if (pl->cur >= 0) {
        o->note = (int16_t)p->ev[pl->cur].note;
        o->vel = p->ev[pl->cur].vel;
    } else {
        o->note = -1;
        o->vel = 0;
    }
}

/* ---------------------------------------------------------------- recorder --- */
void easel_pat_rec_begin(easel_pat_rec_t *r, easel_pattern_t *take)
{
    r->take = take;
    take->n = 0;
    take->steps = 1;
    r->origin = 0;
    r->open = -1;
    r->started = 0;
    r->full = 0;
}

uint32_t easel_pat_rec_elapsed(const easel_pat_rec_t *r, uint32_t at) { return r->started ? at - r->origin : 0u; }

static void rec_close(easel_pat_rec_t *r, uint32_t rel)   /* the note held ends at rel */
{
    easel_pat_note_t *e;
    uint32_t t;
    if (r->open < 0)
        return;
    e = &r->take->ev[r->open];
    t = rel / EASEL_PAT_POS_SUB;
    if (t > FULL_SUB)
        t = FULL_SUB;
    e->len = (uint16_t)(t > e->t ? t - e->t : 1u);   /* at least a sub-tick */
    if ((uint32_t)e->t + e->len > FULL_SUB)
        e->len = (uint16_t)(FULL_SUB - e->t);
    r->open = -1;
}

int easel_pat_rec_full(const easel_pat_rec_t *r, uint32_t at) { return r->started && at - r->origin >= FULL_POS; }

int easel_pat_rec_note(easel_pat_rec_t *r, uint32_t at, int32_t note, uint32_t vel)
{
    easel_pattern_t *p = r->take;
    uint32_t rel, t;
    if (r->full)
        return 1;
    if (note < 0) {                      /* let go: the note held ends */
        if (r->started)
            rec_close(r, at - r->origin);
        return 0;
    }
    if (!r->started) {                   /* the first note: the loop starts here */
        r->started = 1;
        r->origin = at;
    }
    rel = at - r->origin;
    if (rel >= FULL_POS) {               /* 64 steps */
        rec_close(r, FULL_POS);
        r->full = 1;
        return 1;
    }
    t = rel / EASEL_PAT_POS_SUB;
    vel = vel < 1u ? 1u : vel > 127u ? 127u : vel;
    if (p->n && p->ev[p->n - 1u].t == t) {   /* the same sub-tick as the last note: the later one takes its place */
        p->ev[p->n - 1u].note = (uint8_t)(note & 0x7F);
        p->ev[p->n - 1u].vel = (uint8_t)vel;
        p->ev[p->n - 1u].len = 1;
        r->open = (int16_t)(p->n - 1u);
        return 0;
    }
    rec_close(r, rel);
    if (p->n && (uint32_t)p->ev[p->n - 1u].t + p->ev[p->n - 1u].len > t)   /* (a press and release within a sub-tick) */
        p->ev[p->n - 1u].len = (uint16_t)(t - p->ev[p->n - 1u].t);
    if (p->n >= EASEL_PAT_NOTES) {       /* 64 notes */
        r->full = 1;
        return 1;
    }
    p->ev[p->n].t = (uint16_t)t;
    p->ev[p->n].len = 1;
    p->ev[p->n].note = (uint8_t)(note & 0x7F);
    p->ev[p->n].vel = (uint8_t)vel;
    r->open = (int16_t)p->n;
    p->n++;
    return 0;
}

int easel_pat_rec_end(easel_pat_rec_t *r, uint32_t at)
{
    easel_pattern_t *p = r->take;
    uint32_t rel, steps, l, i;
    if (!r->started) {
        r->full = 1;
        return 0;
    }
    rel = at - r->origin;
    if (rel > FULL_POS)
        rel = FULL_POS;
    rec_close(r, rel);
    steps = (rel + EASEL_PAT_POS_STEP / 2u) / EASEL_PAT_POS_STEP;   /* the nearest whole step */
    if (p->n) {                              /* but never short of the last note's end: no note lost or cut */
        uint32_t e = (uint32_t)p->ev[p->n - 1u].t + p->ev[p->n - 1u].len;
        uint32_t need = (e + EASEL_PAT_SUB - 1u) / EASEL_PAT_SUB;
        steps = need > steps ? need : steps;
    }
    steps = steps < 1u ? 1u : steps > EASEL_PAT_STEPS ? EASEL_PAT_STEPS : steps;
    l = steps * EASEL_PAT_SUB;
    while (p->n && p->ev[p->n - 1u].t >= l)   /* (only at 64 steps) begun past the end: not in it */
        p->n--;
    for (i = 0; i < p->n; i++)               /* (only at 64 steps) held past it: cut there */
        if ((uint32_t)p->ev[i].t + p->ev[i].len > l)
            p->ev[i].len = (uint16_t)(l - p->ev[i].t);
    p->steps = (uint8_t)steps;
    r->full = 1;
    return 1;
}

/* -------------------------------------------------------------- STEP entry --- */
int easel_pat_step_add(easel_pattern_t *p, uint32_t s, uint8_t note, uint8_t vel)
{
    uint32_t t = s * EASEL_PAT_SUB;
    if (s >= EASEL_PAT_STEPS || p->n >= EASEL_PAT_NOTES || (p->n && p->ev[p->n - 1u].t >= t))
        return 1;
    p->ev[p->n].t = (uint16_t)t;
    p->ev[p->n].len = EASEL_PAT_STEP_LEN;
    p->ev[p->n].note = (uint8_t)(note & 0x7F);
    p->ev[p->n].vel = (uint8_t)(vel < 1u ? 1u : vel > 127u ? 127u : vel);
    p->n++;
    return 0;
}

void easel_pat_step_undo(easel_pattern_t *p, uint32_t s)
{
    if (p->n && p->ev[p->n - 1u].t == s * EASEL_PAT_SUB)
        p->n--;
}

/* ------------------------------------------------------------------ record --- */
uint32_t easel_pat_pack(const easel_pattern_t *p, const easel_pat_cfg_t *c, uint8_t *b)
{
    uint32_t i, k = EASEL_PAT_REC_HEAD;
    b[0] = 'E';
    b[1] = 'P';
    b[2] = 'A';
    b[3] = 'T';
    b[4] = EASEL_PAT_VERSION;
    b[5] = c->mode;
    b[6] = c->div;
    b[7] = c->tempo;
    b[8] = p->steps;
    b[9] = p->n;
    for (i = 0; i < p->n && i < EASEL_PAT_NOTES; i++, k += 6u) {
        b[k] = (uint8_t)(p->ev[i].t & 0xFFu);
        b[k + 1u] = (uint8_t)(p->ev[i].t >> 8);
        b[k + 2u] = (uint8_t)(p->ev[i].len & 0xFFu);
        b[k + 3u] = (uint8_t)(p->ev[i].len >> 8);
        b[k + 4u] = p->ev[i].note;
        b[k + 5u] = p->ev[i].vel;
    }
    return k;
}

int easel_pat_unpack(easel_pattern_t *p, easel_pat_cfg_t *c, const uint8_t *b, uint32_t n)
{
    uint32_t i, k = EASEL_PAT_REC_HEAD, cnt;
    if (n < EASEL_PAT_REC_HEAD || b[0] != 'E' || b[1] != 'P' || b[2] != 'A' || b[3] != 'T' || b[4] != EASEL_PAT_VERSION)
        return 0;
    cnt = b[9];
    if (cnt > EASEL_PAT_NOTES || n < EASEL_PAT_REC_HEAD + 6u * cnt)
        return 0;
    c->mode = b[5];
    c->div = b[6];
    c->tempo = b[7];
    p->steps = b[8];
    p->n = (uint8_t)cnt;
    for (i = 0; i < cnt; i++, k += 6u) {
        p->ev[i].t = (uint16_t)(b[k] | b[k + 1u] << 8);
        p->ev[i].len = (uint16_t)(b[k + 2u] | b[k + 3u] << 8);
        p->ev[i].note = b[k + 4u];
        p->ev[i].vel = b[k + 5u];
    }
    if (!easel_pat_valid(p)) {
        easel_pat_clear(p, 16u);
        return 0;
    }
    return 1;
}
