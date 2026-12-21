/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: RANDOM PATCH (easel_rpatch.h). */
#include "easel_rpatch.h"

#define NS EASEL_MX_SRC_COUNT
#define ND EASEL_MX_DST_COUNT
#define NC EASEL_PR_CORDS
enum { ST_EMPTY = 0, ST_OFF = 1, ST_ON = 2 };   /* (the app's PAT_*: a preset's cord states) */

typedef struct {
    const char *name;
    uint8_t  sw[NS], dw[ND];              /* source, destination weights (0: never) */
    uint8_t  pair[6][3];                  /* relationships: source, destination, bonus (x(1 + bonus)) */
    uint8_t  nmin, nmax;                  /* cords at intensity 100 (nmin + (nmax - nmin) i / 100, one at least) */
    uint8_t  dmin, dmax;                  /* a new depth's size at intensity 100, % (x (25 + 75 i / 100) / 100) */
    uint8_t  neg;                         /* % chance a depth is negative (never into an LPG) */
    uint8_t  pitch_q;                     /* pitch in musical intervals (a fourth, a fifth, an octave) */
    uint8_t  pcap;                        /* pitch's sum of |depth| at most, % (0: never pitch) */
    uint8_t  dcap;                        /* every other destination's sum, % (x 2 in the table: up to 255 -> 510) */
    uint8_t  mut_touch, mut_route;        /* MUTATE at 100: % chance a cord moves; that it changes route */
    uint8_t  ev_step;                     /* EVOLVE: a walk's step at 100, % of the depth span */
    uint8_t  ev_route, ev_grow;           /* EVOLVE at 100: % chance of a route's change; of a cord made / taken out */
    uint8_t  ev_touch;                    /* % chance each cord moves at an event */
    uint8_t  momentum;                    /* 1: the walks keep their direction (correlated) */
    uint16_t ev_ms;                       /* the interval at rate 4, ms */
    uint8_t  jitter;                      /* its spread, % either way */
    uint16_t glide;                       /* % a second */
} prof_t;

/*                   sources: MODOSC ENV PULSER RND1 RND2 RND3 RND4 SEQ PRESS
 *                   destinations: PITCH PM TIMBRE AM MODFREQ LPG1 LPG2 PERIOD */
static const prof_t P[EASEL_RP_PROFILES] = {
    {"ORGANIC", {6, 8, 2, 2, 2, 1, 1, 2, 5}, {1, 5, 8, 5, 2, 6, 3, 1},
     {{EASEL_MX_SRC_ENV, EASEL_MX_DST_TIMBRE, 4}, {EASEL_MX_SRC_ENV, EASEL_MX_DST_LPG1, 3},
      {EASEL_MX_SRC_MODOSC, EASEL_MX_DST_PM, 3}, {EASEL_MX_SRC_PRESSURE, EASEL_MX_DST_TIMBRE, 3},
      {EASEL_MX_SRC_MODOSC, EASEL_MX_DST_AM, 2}, {EASEL_MX_SRC_MODOSC, EASEL_MX_DST_PITCH, 2}},
     2, 5, 12, 45, 25, 0, 5, 45, 55, 25, 20, 6, 0, 60, 1, 2600, 30, 35},
    {"RHYTHMIC", {1, 5, 9, 3, 2, 1, 1, 9, 1}, {5, 3, 7, 4, 1, 8, 4, 4},
     {{EASEL_MX_SRC_PULSER, EASEL_MX_DST_LPG1, 5}, {EASEL_MX_SRC_SEQ, EASEL_MX_DST_PITCH, 5},
      {EASEL_MX_SRC_PULSER, EASEL_MX_DST_TIMBRE, 3}, {EASEL_MX_SRC_SEQ, EASEL_MX_DST_TIMBRE, 3},
      {EASEL_MX_SRC_ENV, EASEL_MX_DST_PM, 2}, {EASEL_MX_SRC_SEQ, EASEL_MX_DST_PERIOD, 2}},
     3, 6, 20, 70, 15, 1, 50, 60, 60, 35, 0, 12, 0, 100, 0, 500, 0, 600},
    {"CHAOTIC", {7, 4, 6, 5, 5, 5, 5, 5, 2}, {4, 7, 5, 5, 8, 3, 3, 8},
     {{EASEL_MX_SRC_MODOSC, EASEL_MX_DST_MODFREQ, 5}, {EASEL_MX_SRC_PULSER, EASEL_MX_DST_PERIOD, 5},
      {EASEL_MX_SRC_RND1, EASEL_MX_DST_MODFREQ, 3}, {EASEL_MX_SRC_RND2, EASEL_MX_DST_PM, 3},
      {EASEL_MX_SRC_SEQ, EASEL_MX_DST_PERIOD, 2}, {EASEL_MX_SRC_ENV, EASEL_MX_DST_MODFREQ, 2}},
     4, 9, 15, 90, 50, 0, 40, 80, 80, 60, 45, 35, 15, 70, 0, 900, 90, 220},
    {"DRONE", {9, 2, 1, 4, 4, 3, 3, 3, 4}, {0, 7, 8, 5, 6, 2, 4, 1},
     {{EASEL_MX_SRC_MODOSC, EASEL_MX_DST_TIMBRE, 4}, {EASEL_MX_SRC_MODOSC, EASEL_MX_DST_PM, 3},
      {EASEL_MX_SRC_RND1, EASEL_MX_DST_MODFREQ, 3}, {EASEL_MX_SRC_SEQ, EASEL_MX_DST_AM, 2},
      {EASEL_MX_SRC_PRESSURE, EASEL_MX_DST_TIMBRE, 2}, {EASEL_MX_SRC_RND2, EASEL_MX_DST_LPG2, 2}},
     2, 5, 10, 50, 30, 0, 0, 40, 40, 20, 16, 4, 0, 55, 1, 6000, 40, 10},
    {"NOISE", {7, 2, 5, 7, 7, 6, 6, 3, 1}, {2, 9, 7, 7, 9, 1, 2, 3},
     {{EASEL_MX_SRC_RND1, EASEL_MX_DST_PM, 4}, {EASEL_MX_SRC_RND2, EASEL_MX_DST_MODFREQ, 4},
      {EASEL_MX_SRC_MODOSC, EASEL_MX_DST_AM, 3}, {EASEL_MX_SRC_PULSER, EASEL_MX_DST_PM, 3},
      {EASEL_MX_SRC_RND3, EASEL_MX_DST_TIMBRE, 3}, {EASEL_MX_SRC_MODOSC, EASEL_MX_DST_MODFREQ, 3}},
     5, 10, 40, 100, 50, 0, 60, 110, 90, 50, 60, 25, 15, 80, 0, 350, 60, 900},
};
static const uint8_t RATE_X16[EASEL_RP_RATES] = {45, 32, 23, 16, 11, 8, 6, 4};   /* the interval x n / 16 */
static const uint8_t PITCH_Q[3] = {21, 29, 50};   /* 5, 7, 12 semitones of the matrix's 24 (4 cents at most off) */

static uint32_t rnd(easel_rp_t *r)
{
    uint32_t x = r->s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return r->s = x;
}
static uint32_t rn(easel_rp_t *r, uint32_t n)   /* 0..n-1 (a roulette's total: past 16 bits, by remainder) */
{
    uint32_t x = rnd(r);
    return !n ? 0u : n <= 65536u ? ((x >> 16) * n) >> 16 : x % n;
}
static int pct(easel_rp_t *r, uint32_t p) { return rn(r, 100) < p; }
static int32_t iabs(int32_t v) { return v < 0 ? -v : v; }
static int unipolar(uint32_t d) { return d == EASEL_MX_DST_LPG1 || d == EASEL_MX_DST_LPG2; }

void easel_rp_seed(easel_rp_t *r, uint32_t seed)
{
    uint32_t k;
    r->s = seed ? seed : 0x52504154u;     /* ("RPAT") */
    r->beat = 0;
    for (k = 0; k < NC; k++)
        r->vel[k] = r->home[k] = 0;
}
void easel_rp_adopt(easel_rp_t *r, const easel_pr_cord_t *c, uint32_t which)
{
    uint32_t k;
    for (k = 0; k < NC; k++)
        if (which >> k & 1u) {
            r->home[k] = c[k].state != ST_EMPTY ? c[k].depth : 0;
            r->vel[k] = 0;
        }
}
const char *easel_rp_name(uint32_t prof) { return prof < EASEL_RP_PROFILES ? P[prof].name : 0; }
uint32_t easel_rp_glide(uint32_t prof) { return prof < EASEL_RP_PROFILES ? P[prof].glide : 100u; }
int easel_rp_on_beat(uint32_t prof) { return prof == EASEL_RP_RHYTHMIC; }

uint32_t easel_rp_interval(easel_rp_t *r, uint32_t prof, uint32_t rate)
{
    const prof_t *p = &P[prof < EASEL_RP_PROFILES ? prof : 0];
    uint32_t base, spread;
    if (!rate)
        return 0;
    base = (uint32_t)p->ev_ms * RATE_X16[(rate > EASEL_RP_RATES ? EASEL_RP_RATES : rate) - 1u] / 16u;
    spread = base * p->jitter / 100u;
    base = base - spread + rn(r, 2u * spread + 1u);
    return base < 40u ? 40u : base;
}

uint32_t easel_rp_count(const easel_pr_cord_t *c)
{
    uint32_t k, n = 0;
    for (k = 0; k < NC; k++)
        n += c[k].state != ST_EMPTY;
    return n;
}

static uint32_t cap(const prof_t *p, uint32_t d) { return d == EASEL_MX_DST_PITCH ? p->pcap : 2u * p->dcap; }
static int32_t dst_sum(const easel_pr_cord_t *c, uint32_t d, int32_t skip)   /* |depth| into d, slot skip aside */
{
    int32_t k, s = 0;
    for (k = 0; k < (int32_t)NC; k++)
        if (k != skip && c[k].state != ST_EMPTY && c[k].dst == d)
            s += iabs(c[k].depth);
    return s;
}
static int has_pair(const easel_pr_cord_t *c, uint32_t s, uint32_t d, int32_t skip)
{
    int32_t k;
    for (k = 0; k < (int32_t)NC; k++)
        if (k != skip && c[k].state != ST_EMPTY && c[k].src == s && c[k].dst == d)
            return 1;
    return 0;
}
static uint32_t nfor(const prof_t *p, uint32_t i, int most)   /* cords for intensity i: as made (most), the fewest */
{
    uint32_t n = most ? p->nmin + (uint32_t)(p->nmax - p->nmin) * i / 100u
                      : 1u + (uint32_t)(p->nmin > 1 ? p->nmin - 1 : 0) * i / 100u;
    return n < 1u ? 1u : n;
}

/* a pair for slot skip (fs, fd: its source or destination fixed, -1 free): weighted by the profile, the activity and
 * the relationships; never one in the patch, never a destination without room. source x ND + destination; -1: none */
static int32_t pick(easel_rp_t *r, const easel_pr_cord_t *c, const prof_t *p, const easel_rp_act_t *act, int32_t skip,
                    int32_t fs, int32_t fd)
{
    static uint32_t w[NS][ND];               /* (not on the stack: no stack protector; main loop only) */
    uint32_t s, d, k, tot = 0, x;
    for (s = 0; s < NS; s++)
        for (d = 0; d < ND; d++) {
            w[s][d] = 0;
            if ((fs >= 0 && (int32_t)s != fs) || (fd >= 0 && (int32_t)d != fd) || !p->sw[s] || !p->dw[d])
                continue;
            if (has_pair(c, s, d, skip) || dst_sum(c, d, skip) + 4 > (int32_t)cap(p, d))
                continue;
            w[s][d] = (uint32_t)p->sw[s] * p->dw[d] * (10u + (act ? act->a[s] : 100u));
            for (k = 0; k < 6u; k++)
                if (p->pair[k][0] == s && p->pair[k][1] == d)
                    w[s][d] *= 1u + p->pair[k][2];
            tot += w[s][d];
        }
    if (!tot)
        return -1;
    x = rn(r, tot);
    for (s = 0; s < NS; s++)
        for (d = 0; d < ND; d++) {
            if (x < w[s][d])
                return (int32_t)(s * ND + d);
            x -= w[s][d];
        }
    return -1;
}

static int32_t fit(const easel_pr_cord_t *c, const prof_t *p, uint32_t d, int32_t slot, int32_t v)   /* the rules */
{
    int32_t room = (int32_t)cap(p, d) - dst_sum(c, d, slot);
    if (unipolar(d) && v < 0)
        v = -v;
    v = v > 100 ? 100 : v < -100 ? -100 : v;
    room = room < 0 ? 0 : room;
    return v > room ? room : v < -room ? -room : v;
}

static int32_t make_depth(easel_rp_t *r, const easel_pr_cord_t *c, const prof_t *p, uint32_t d, int32_t slot,
                          uint32_t i)
{
    int32_t m;
    if (d == EASEL_MX_DST_PITCH && p->pitch_q) {   /* an interval, the largest that fits if the one drawn does not */
        int32_t room = (int32_t)cap(p, d) - dst_sum(c, d, slot), j = (int32_t)rn(r, 3);
        while (j >= 0 && PITCH_Q[j] > room)
            j--;
        if (j < 0)
            return 0;
        return pct(r, p->neg) ? -PITCH_Q[j] : PITCH_Q[j];
    } else {
        m = (int32_t)p->dmin + (int32_t)rn(r, (uint32_t)(p->dmax - p->dmin) + 1u);
        m = m * (25 + 75 * (int32_t)i / 100) / 100;
        m = m < 2 ? 2 : m;
    }
    if (!unipolar(d) && pct(r, p->neg))
        m = -m;
    return fit(c, p, d, slot, m);
}

static int put(easel_rp_t *r, easel_pr_cord_t *c, const prof_t *p, const easel_rp_act_t *act, int32_t k, uint32_t i)
{                                             /* a new cord in slot k: 1 made */
    uint32_t s, d;
    int32_t v, q = pick(r, c, p, act, k, -1, -1);
    if (q < 0)
        return 0;
    s = (uint32_t)q / ND;
    d = (uint32_t)q % ND;
    v = make_depth(r, c, p, d, k, i);
    if (!v)
        return 0;
    c[k].src = (uint8_t)s;
    c[k].dst = (uint8_t)d;
    c[k].state = ST_ON;
    c[k].depth = (int8_t)v;
    r->home[k] = (int8_t)v;
    r->vel[k] = 0;
    return 1;
}

static int reroute(easel_rp_t *r, easel_pr_cord_t *c, const prof_t *p, const easel_rp_act_t *act, int32_t k, uint32_t i)
{                                             /* slot k: its source or its destination another (1: changed) */
    uint32_t s, d, by_src = (uint32_t)pct(r, 50);
    int32_t q = pick(r, c, p, act, k, by_src ? -1 : c[k].src, by_src ? c[k].dst : -1);
    if (q < 0)
        q = pick(r, c, p, act, k, by_src ? c[k].src : -1, by_src ? -1 : c[k].dst);
    if (q < 0)
        return 0;
    s = (uint32_t)q / ND;
    d = (uint32_t)q % ND;
    if (s == c[k].src && d == c[k].dst)
        return 0;
    c[k].src = (uint8_t)s;
    if (d != c[k].dst) {                      /* another destination: a depth of its own */
        int32_t v = make_depth(r, c, p, d, k, i);
        if (!v)
            return 0;
        c[k].dst = (uint8_t)d;
        c[k].depth = (int8_t)v;
        r->home[k] = (int8_t)v;
    }
    r->vel[k] = 0;
    return 1;
}

static int32_t free_slot(const easel_pr_cord_t *c, uint32_t keep)   /* an empty slot not kept (-1: none) */
{
    int32_t k;
    for (k = 0; k < (int32_t)NC; k++)
        if (c[k].state == ST_EMPTY && !(keep >> k & 1u))
            return k;
    return -1;
}
static int32_t any_used(easel_rp_t *r, const easel_pr_cord_t *c, uint32_t keep)   /* a used cord not kept, -1 none */
{
    int32_t k, n = 0, pickn;
    for (k = 0; k < (int32_t)NC; k++)
        n += c[k].state != ST_EMPTY && !(keep >> k & 1u);
    if (!n)
        return -1;
    pickn = (int32_t)rn(r, (uint32_t)n);
    for (k = 0; k < (int32_t)NC; k++)
        if (c[k].state != ST_EMPTY && !(keep >> k & 1u) && !pickn--)
            return k;
    return -1;
}
static void empty(easel_pr_cord_t *c, int32_t k)
{
    c[k].src = c[k].dst = 0;
    c[k].state = ST_EMPTY;
    c[k].depth = 0;
}

uint32_t easel_rp_generate(easel_rp_t *r, easel_pr_cord_t *c, uint32_t prof, uint32_t intensity,
                           const easel_rp_act_t *act)
{
    const prof_t *p = &P[prof < EASEL_RP_PROFILES ? prof : 0];
    static easel_pr_cord_t was[NC];          /* (as w: not on the stack) */
    uint32_t k, n, made = 0, ch = 0;
    if (!intensity || prof >= EASEL_RP_PROFILES)
        return 0;
    intensity = intensity > 100u ? 100u : intensity;
    for (k = 0; k < NC; k++) {
        was[k] = c[k];
        empty(c, (int32_t)k);
        r->vel[k] = r->home[k] = 0;
    }
    n = nfor(p, intensity, 1);
    for (k = 0; k < NC && made < n; k++)
        if (put(r, c, p, act, (int32_t)k, intensity))
            made++;
        else
            break;                            /* (nothing more fits) */
    for (k = 0; k < NC; k++)
        ch += was[k].state != c[k].state || (c[k].state != ST_EMPTY && (was[k].src != c[k].src ||
              was[k].dst != c[k].dst || was[k].depth != c[k].depth));
    return ch ? ch : 1u;                      /* (the same patch drawn again: still an operation done) */
}

static int revive(easel_rp_t *r, easel_pr_cord_t *c, const prof_t *p, const easel_rp_act_t *act, int32_t k)
{                                             /* EVOLVE (ORGANIC, RHYTHMIC, DRONE): slot k's source standing still now
                                               * (its activity under 20: a modulator at audio rate, the pulser, the
                                               * sequencer off, the random values not drawn), its depth unheard however
                                               * it moves: a source moving now, the same destination, the depth kept
                                               * (task 13). 1 done */
    int32_t q = -1, n;
    if (!act || act->a[c[k].src] >= 20u)
        return 0;
    for (n = 0; n < 4 && (q < 0 || act->a[(uint32_t)q / ND] < 20u); n++)   /* (the draw a still source again, its
                                                                          * weight and bonus: drawn again) */
        q = pick(r, c, p, act, k, -1, (int32_t)c[k].dst);
    if (q < 0 || act->a[(uint32_t)q / ND] < 20u)
        return 0;
    c[k].src = (uint8_t)((uint32_t)q / ND);
    r->vel[k] = 0;
    return 1;
}

static int step(easel_rp_t *r, easel_pr_cord_t *c, const prof_t *p, int32_t k, int32_t amt, int walk)
{                                             /* slot k's depth a step (walk: with its momentum): 1 changed */
    int32_t v = c[k].depth, d, span = (int32_t)p->dmax - (int32_t)p->dmin + 10, h = r->home[k] ? r->home[k] : v;
    amt = amt < 1 ? 1 : amt;
    d = (int32_t)rn(r, (uint32_t)(2 * amt + 1)) - amt;
    if (walk) {                               /* correlated: the direction kept a while */
        int32_t ve = (3 * r->vel[k] + 4 * d) / 4;
        ve = ve > amt ? amt : ve < -amt ? -amt : ve;
        r->vel[k] = (int8_t)ve;
        d = ve ? ve : d;
    }
    if (!d)
        d = pct(r, 50) ? 1 : -1;
    v += d;
    if (walk && (v > h + span / 2 || v < h - span / 2)) {   /* (round its own centre: back the other way) */
        v -= 2 * d;
        r->vel[k] = (int8_t)(-r->vel[k] / 2);
    }
    v = fit(c, p, c[k].dst, k, v);
    if (v == c[k].depth) {
        if (walk)                             /* (its destination full: back the other way, as at its window's
                                               * edge, not pressed against it event after event) */
            r->vel[k] = (int8_t)(-r->vel[k]);
        return 0;
    }
    c[k].depth = (int8_t)v;
    return 1;
}

uint32_t easel_rp_mutate(easel_rp_t *r, easel_pr_cord_t *c, uint32_t prof, uint32_t intensity,
                         const easel_rp_act_t *act, uint32_t keep)
{
    const prof_t *p = &P[prof < EASEL_RP_PROFILES ? prof : 0];
    uint32_t k, ch = 0, n;
    int32_t amt;
    if (!intensity || prof >= EASEL_RP_PROFILES)
        return 0;
    intensity = intensity > 100u ? 100u : intensity;
    amt = ((int32_t)p->dmax - (int32_t)p->dmin + 10) * (int32_t)intensity / 200;
    for (k = 0; k < NC; k++) {
        if (c[k].state == ST_EMPTY || (keep >> k & 1u))
            continue;
        if (!pct(r, 10u + (uint32_t)p->mut_touch * intensity / 100u))
            continue;
        if (pct(r, (uint32_t)p->mut_route * intensity / 100u))
            ch += (uint32_t)reroute(r, c, p, act, (int32_t)k, intensity);
        else if (p->pitch_q && c[k].dst == EASEL_MX_DST_PITCH) {   /* (another interval) */
            int32_t v = make_depth(r, c, p, c[k].dst, (int32_t)k, intensity);
            if (v && v != c[k].depth) {
                c[k].depth = (int8_t)v;
                ch++;
            }
        } else
            ch += (uint32_t)step(r, c, p, (int32_t)k, amt, 0);
        r->home[k] = c[k].depth;
    }
    n = easel_rp_count(c);
    if (intensity >= 40u && n < nfor(p, intensity, 1) && pct(r, intensity / 2u) && free_slot(c, keep) >= 0)
        ch += (uint32_t)put(r, c, p, act, free_slot(c, keep), intensity);
    else if (n > nfor(p, intensity, 0) && pct(r, (uint32_t)p->mut_route * intensity / 200u)) {
        int32_t j = any_used(r, c, keep);
        if (j >= 0) {
            empty(c, j);
            ch++;
        }
    }
    if (!ch) {                                /* a MUTATE always changes something (at intensity above 0) */
        int32_t j = any_used(r, c, keep);
        if (j >= 0)
            ch += (uint32_t)(step(r, c, p, j, amt > 2 ? amt : 2, 0) || reroute(r, c, p, act, j, intensity));
        else if (free_slot(c, keep) >= 0)
            ch += (uint32_t)put(r, c, p, act, free_slot(c, keep), intensity);
    }
    return ch;
}

uint32_t easel_rp_evolve(easel_rp_t *r, easel_pr_cord_t *c, uint32_t prof, uint32_t intensity,
                         const easel_rp_act_t *act, uint32_t keep)
{
    static const uint8_t LEVEL[8] = {100, 50, 75, 25, 100, 60, 85, 40};   /* RHYTHMIC: the accents, x home / 100 */
    const prof_t *p = &P[prof < EASEL_RP_PROFILES ? prof : 0];
    uint32_t k, ch = 0, n;
    int32_t amt;
    if (!intensity || prof >= EASEL_RP_PROFILES)
        return 0;
    intensity = intensity > 100u ? 100u : intensity;
    r->beat++;
    for (k = 0, n = 0; k < NC; k++)           /* fewer cords to move than the profile's fewest (an empty patch, a CLEAR,
                                               * every cord held): one made, from 0. ORGANIC, DRONE, RHYTHMIC make none
                                               * else, CHAOTIC, NOISE none past their count with the held ones: no
                                               * event changed anything, ever */
        n += c[k].state != ST_EMPTY && !(keep >> k & 1u);
    if (n < nfor(p, intensity, 0) && free_slot(c, keep) >= 0)
        ch += (uint32_t)put(r, c, p, act, free_slot(c, keep), intensity);
    if (prof == EASEL_RP_RHYTHMIC) {          /* on the beat: one cord to its next level; a route on the bar */
        static uint8_t sel[NC];               /* (as pick's w: not on the stack, no stack protector; main loop only) */
        uint32_t ne = 0, at = 0;
        int32_t j = -1, m = 0;
        for (k = 0; k < NC; k++)              /* (the beats' cords: the used ones in turn, pitch's intervals aside) */
            if (c[k].state != ST_EMPTY && !(keep >> k & 1u) && !(p->pitch_q && c[k].dst == EASEL_MX_DST_PITCH))
                sel[ne++] = (uint8_t)k;
        if (ne) {                             /* each cord in turn, each turn its next level (every cord through the
                                               * whole pattern: the slots' count, 16, a multiple of the pattern's 8,
                                               * left most cords on one level) */
            at = r->beat % ne;
            j = (int32_t)sel[at];
        }
        if (j >= 0 && revive(r, c, p, act, j)) {
            ch++;                             /* (a cord no beat is heard on: a moving source first) */
            j = -1;
        }
        if (j >= 0) {
            int32_t h, v;
            if (!r->home[j])                  /* (a cord not RANDOM PATCH's, a preset's: its depth now its own; each
                                               * level of the last one shrank it to nothing, and there it stood) */
                r->home[j] = c[j].depth;
            h = r->home[j];
            m = (int32_t)LEVEL[(r->beat / ne + at) % 8u];
            m = 100 - (100 - m) * (50 + (int32_t)intensity / 2) / 100;   /* (a lower intensity: shallower accents,
                                                                          * still accents at 50 %: 3 / 4 of them) */
            v = fit(c, p, c[j].dst, j, h * m / 100);
            if (v && v != c[j].depth) {           /* (a level that does not fit: the cord as it is) */
                c[j].depth = (int8_t)v;
                ch++;
            }
        }
        if (r->beat % 8u == 0u && pct(r, (uint32_t)p->ev_route * intensity / 100u)) {
            int32_t q = any_used(r, c, keep);
            if (q >= 0)
                ch += (uint32_t)reroute(r, c, p, act, q, intensity);
        }
        return ch;
    }
    amt = ((int32_t)p->dmax - (int32_t)p->dmin + 10) * (int32_t)p->ev_step * (int32_t)intensity / 10000;
    if (p->momentum)                          /* the correlated walks (ORGANIC, DRONE): the intensity's share as a new
                                               * depth's (25 + 75 i / 100 %), rounded (the same at 100); not down to
                                               * single steps, momentum lost, below DRONE's 67 %, ORGANIC's 47 % */
        amt = (((int32_t)p->dmax - (int32_t)p->dmin + 10) * (int32_t)p->ev_step * (25 + 75 * (int32_t)intensity / 100) +
               5000) / 10000;
    for (k = 0; k < NC; k++) {
        if (c[k].state == ST_EMPTY || (keep >> k & 1u) || !pct(r, p->ev_touch))
            continue;
        if (prof == EASEL_RP_CHAOTIC && pct(r, 40)) {   /* a jump */
            int32_t v = make_depth(r, c, p, c[k].dst, (int32_t)k, intensity);
            if (v && v != c[k].depth) {
                c[k].depth = (int8_t)v;
                ch++;
            }
        } else if (prof == EASEL_RP_NOISE && !unipolar(c[k].dst) && pct(r, 20)) {   /* a polarity flip */
            c[k].depth = (int8_t)fit(c, p, c[k].dst, (int32_t)k, -c[k].depth);
            ch++;
        } else if (p->momentum && revive(r, c, p, act, (int32_t)k))
            ch++;
        else
            ch += (uint32_t)step(r, c, p, (int32_t)k, amt, p->momentum);
    }
    if (pct(r, (uint32_t)p->ev_route * intensity / 100u)) {
        int32_t q = any_used(r, c, keep);
        if (q >= 0)
            ch += (uint32_t)reroute(r, c, p, act, q, intensity);
    }
    if (p->ev_grow && pct(r, (uint32_t)p->ev_grow * intensity / 100u)) {   /* cords coming and going */
        n = easel_rp_count(c);
        if (n < nfor(p, intensity, 1) && (n <= nfor(p, intensity, 0) || pct(r, 50)) && free_slot(c, keep) >= 0)
            ch += (uint32_t)put(r, c, p, act, free_slot(c, keep), intensity);
        else if (n > nfor(p, intensity, 0)) {
            int32_t q = any_used(r, c, keep);
            if (q >= 0) {
                empty(c, q);
                ch++;
            }
        }
    }
    return ch;
}

int easel_rp_valid(const easel_pr_cord_t *c, uint32_t prof)
{
    uint32_t k, d;
    for (k = 0; k < NC; k++) {
        if (c[k].state > ST_ON)
            return 0;
        if (c[k].state == ST_EMPTY)
            continue;
        if (c[k].src >= NS || c[k].dst >= ND || c[k].depth < -100 || c[k].depth > 100)
            return 0;
        if (has_pair(c, c[k].src, c[k].dst, (int32_t)k))
            return 0;
        if (prof < EASEL_RP_PROFILES && unipolar(c[k].dst) && c[k].depth < 0)
            return 0;
    }
    if (prof < EASEL_RP_PROFILES)
        for (d = 0; d < ND; d++)
            if (dst_sum(c, d, -1) > (int32_t)cap(&P[prof], d))
                return 0;
    return 1;
}
