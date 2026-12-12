/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: two-channel mixer (the Music Easel's output mix of the two low pass gates). Pure C99, float32, no libm,
 * no malloc.
 *
 *   out = g1 * a + g2 * b,   g1, g2 in 0..1 (unity at most: no gain is added, so headroom is the caller's choice;
 *                            the app gives each channel at most 0.25 of full scale, so both at unity sum to -6 dBFS)
 * A level change ramps linearly at 1/EASEL_MIX_RAMP per sample (0 -> 1 in 256 samples, 5.8 ms) and lands exactly on
 * its target: with g1 = 1 and g2 = 0 out is a, bit for bit. |out| <= g1 |a| + g2 |b|. Levels NaN -> 0; a non-finite
 * sum gives 0. */
#ifndef EASEL_MIX_H
#define EASEL_MIX_H
#include "easel_math.h"

#define EASEL_MIX_RAMP 256u

typedef struct { float g[2], t[2]; } easel_mix_t;    /* levels now and their targets (private: the tests read them) */

void easel_mix_init(easel_mix_t *m, float level1, float level2);   /* start at these levels, no ramp */
void easel_mix_set(easel_mix_t *m, float level1, float level2);    /* new targets, 0..1 */
void easel_mix_run(easel_mix_t *m, const float *a, const float *b, float *out, uint32_t n);   /* out may be a or b */
#endif
