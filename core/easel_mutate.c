/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: MUTATE. See easel_mutate.h. */
#include "easel_mutate.h"

void easel_mut_seed(easel_mut_rng_t *r, uint32_t seed) { r->s = seed ? seed : 0x6D757461u; }

uint32_t easel_mut_next(easel_mut_rng_t *r)
{
    uint32_t x = r->s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->s = x;
    return x;
}

static uint32_t below(easel_mut_rng_t *r, uint32_t n) { return n ? (easel_mut_next(r) >> 8) % n : 0u; }   /* 0..n-1 */
static int32_t imin(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t imax(int32_t a, int32_t b) { return a > b ? a : b; }

static int32_t step_of(easel_mut_rng_t *r, int32_t span, uint32_t a)   /* a CONT's step: span x k(a) x u, u in -1..1 */
{
    int32_t u = (int32_t)below(r, 2001u) - 1000;                    /* x 1/1000 */
    int32_t k = (int32_t)(a * (500u + 45u * a));                  /* k(a) x 1 000 000, <= 500 000 */
    int32_t s = imin(span, 4000) * (k / 100);                     /* span x k(a) x 10 000, <= 2e7 */
    int32_t x = (s / 1000) * u;                                   /* span x k(a) x u x 10 000, |x| <= 2e7 */
    return x >= 0 ? (x + 5000) / 10000 : -((-x + 5000) / 10000);  /* (32 bits only: no helper call) */
}

static int touched(easel_mut_rng_t *r, uint32_t a) { return below(r, 100u) < 20u + 80u * a / 100u; }

uint32_t easel_mutate_params(int16_t *v, const easel_mut_param_t *d, uint32_t n, uint32_t amount, easel_mut_rng_t *r)
{
    uint32_t i, changed = 0, a = amount > 100u ? 100u : amount;
    if (!a)
        return 0;
    for (i = 0; i < n; i++) {
        int32_t lo = d[i].lo, hi = d[i].hi, x = v[i], y = x;
        if (hi < lo || d[i].kind == EASEL_MUT_KEEP)
            continue;
        x = imax(lo, imin(hi, x));                                /* (a value out of its range: in it, touched or not) */
        y = x;
        if (d[i].kind == EASEL_MUT_CONT) {
            int32_t cl = imax(lo, d[i].cap_lo), ch = imin(hi, d[i].cap_hi);
            if (touched(r, a)) {
                y = x + step_of(r, hi - lo, a);
                y = imax(imin(x, cl), imin(imax(x, ch), y));     /* inside the safe range, or no further out */
            }
        } else if (d[i].kind == EASEL_MUT_CHOICE && a > 50u && below(r, 1000u) < 6u * (a - 50u))
            y = lo + (int32_t)below(r, (uint32_t)(hi - lo + 1));
        if (y != v[i]) {
            v[i] = (int16_t)y;
            changed++;
        }
    }
    return changed;
}

uint32_t easel_mutate_cords(easel_pr_cord_t *c, uint32_t protect_dst, uint32_t amount, easel_mut_rng_t *r)
{
    uint32_t i, changed = 0, a = amount > 100u ? 100u : amount, free_dst = 0;
    if (!a)
        return 0;
    for (i = 0; i < EASEL_PR_CORDS; i++) {
        int32_t dp;
        if (!c[i].state || (protect_dst >> c[i].dst & 1u) || !touched(r, a))
            continue;
        dp = imax(-100, imin(100, c[i].depth + step_of(r, 200, a)));
        if (dp != c[i].depth) {
            c[i].depth = (int8_t)dp;
            changed++;
        }
    }
    for (i = 0; i < EASEL_PR_DSTS; i++)
        free_dst += !(protect_dst >> i & 1u);
    if (a > 60u && free_dst && below(r, 100u) < a - 60u)          /* a new cord, now and then */
        for (i = 0; i < EASEL_PR_CORDS; i++)
            if (!c[i].state) {
                uint32_t k = below(r, free_dst), dst = 0;
                int32_t dp = 10 + (int32_t)below(r, 31u);
                for (dst = 0; dst < EASEL_PR_DSTS; dst++)        /* the kth unprotected destination */
                    if (!(protect_dst >> dst & 1u) && k-- == 0u)
                        break;
                c[i].src = (uint8_t)below(r, EASEL_PR_SRCS);
                c[i].dst = (uint8_t)dst;
                c[i].state = 2u;                                  /* ON */
                c[i].depth = (int8_t)(below(r, 2u) ? dp : -dp);
                changed++;
                break;
            }
    return changed;
}
