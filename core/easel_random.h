/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Source of Uncertainty (Buchla Music Easel 208 style): four stored random values. Pure C99, float32, no
 * libm, no malloc.
 *
 * Each trigger draws four new values in 0..1 (uniform, 24 bits) from one xorshift32 generator, in order 0, 1, 2, 3:
 * the same seed gives the same values, on any machine (integer arithmetic only). Between triggers the values hold.
 * Each output also has a smoothed copy (one pole, easel_random_smooth: a = n / (tau fs + n) per call of n samples),
 * for destinations where a step would be heard (timbre); a stepped destination (pitch) takes the held value.
 * At init every value is 0.5 (a bipolar use reads it as 0: no offset before the first trigger). Seed 0 -> 0x2081A5ED. */
#ifndef EASEL_RANDOM_H
#define EASEL_RANDOM_H
#include "easel_math.h"

#define EASEL_RND_N 4u

typedef struct {                         /* fields private: the tests read them */
    uint32_t s;                          /* generator state, never 0 */
    uint32_t count;                      /* triggers ever */
    float    v[EASEL_RND_N];             /* held values, 0..1 */
    float    sm[EASEL_RND_N];            /* smoothed copies */
} easel_random_t;

void     easel_random_init(easel_random_t *r, uint32_t seed);
void     easel_random_trigger(easel_random_t *r);
uint32_t easel_random_u32(easel_random_t *r);                    /* the generator's next word (what a trigger uses) */
void     easel_random_smooth(easel_random_t *r, uint32_t n, float sample_rate, float tau_s);
#endif
