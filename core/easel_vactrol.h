/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: vactrol (LED + photoresistor) response for the low pass gate. Pure C99, float32, no libm, no malloc.
 *
 * The cell's conductance l (0..1) follows the drive d (0..1) with one pole whose time constant depends on direction
 * and on l itself:
 *   d > l (light on):  tau = 3 ms                                       (fast, the LED)
 *   d < l (light off): rate interpolated with l, tau = 25 ms at l = 1 .. 350 ms as l -> 0
 * so a release starts quickly and slows down as the cell darkens: the long, "organic" tail of a Buchla 292. Coefficients
 * a = 1 / (1 + tau * fs) (no exp; stable and exact for a step's final value). Below 1e-5 (-100 dB) with no drive the
 * cell is taken as dark (exactly 0): silence is digital zero. Cost: one compare, ~4 multiply-adds per sample. */
#ifndef EASEL_VACTROL_H
#define EASEL_VACTROL_H
#include "easel_math.h"

#define EASEL_VAC_TAU_ON    0.003f
#define EASEL_VAC_TAU_FAST  0.025f
#define EASEL_VAC_TAU_SLOW  0.350f
#define EASEL_VAC_FLOOR     1e-5f

typedef struct { float l, a_on, a_fast, a_slow; } easel_vactrol_t;   /* fields private: the tests read them */

void easel_vactrol_init(easel_vactrol_t *v, float sample_rate);
void easel_vactrol_run(easel_vactrol_t *v, float *ctl, uint32_t n);   /* in place: drive 0..1 -> cell 0..1 */
#endif
