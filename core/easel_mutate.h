/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: MUTATE, a controlled variation of a sound's values. Pure C99, integers only, no libc, no libm.
 *
 * Its own generator (xorshift32 13/17/5, never the Source of Uncertainty's: the sound's random values are not drawn
 * here, and a mutation never moves them): the same seed and the same calls give the same variations, on any machine.
 * AMOUNT 0..100 (%): 0 changes nothing (and draws nothing). Each value is a parameter with a kind:
 *   KEEP    never changed (the tuning, the MIDI and performance set-up, the levels: the app's choice)
 *   CONT    a step: touched with chance 20 + 80 a / 100 %, by up to span x k(a), k(a) = a (5 + 45 a / 100) / 10000
 *           (a = 10: 1 % of its range; 30: 5.6 %; 50: 14 %; 100: 50 %), in both directions alike
 *   CHOICE  a mode: only above a = 50, with chance 0.6 (a - 50) % (100: 30 %), any of its values
 * and a safe range (cap_lo .. cap_hi, inside lo .. hi): a step never takes a value out of it, nor further out if the
 * value already is (a level the player set higher is left as high, not raised). The matrix's cords: a used one's depth
 * steps as a CONT of range -100..100 (a cord to a protected destination untouched); above a = 60 a new cord with
 * chance (a - 60) % in the first empty slot (a random source, an unprotected destination, a depth of 10..40 % either
 * way), never to a protected one. The values out are always in their ranges. */
#ifndef EASEL_MUTATE_H
#define EASEL_MUTATE_H
#include <stdint.h>
#include "easel_preset.h"

enum { EASEL_MUT_KEEP = 0, EASEL_MUT_CONT = 1, EASEL_MUT_CHOICE = 2 };
typedef struct {
    int16_t lo, hi;                       /* the parameter's range */
    int16_t cap_lo, cap_hi;               /* where a mutation may take it (inside lo..hi) */
    uint8_t kind;
} easel_mut_param_t;
typedef struct { uint32_t s; } easel_mut_rng_t;

void     easel_mut_seed(easel_mut_rng_t *r, uint32_t seed);          /* 0 -> a fixed nonzero seed */
uint32_t easel_mut_next(easel_mut_rng_t *r);
/* v[0..n-1] mutated in place: the number of values changed */
uint32_t easel_mutate_params(int16_t *v, const easel_mut_param_t *d, uint32_t n, uint32_t amount, easel_mut_rng_t *r);
/* the cords (EASEL_PR_CORDS of them): protect_dst a bit a destination never touched nor routed to; the number changed
 * (a new cord counts one) */
uint32_t easel_mutate_cords(easel_pr_cord_t *c, uint32_t protect_dst, uint32_t amount, easel_mut_rng_t *r);
#endif
