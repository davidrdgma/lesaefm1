/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: portamento, a glide of the pitch in semitones (MIDI note numbers, fractional). Pure C99, float32, no
 * libm, no malloc.
 *
 * An exponential lag (an RC, as an analog glide): after a new target, the distance left shrinks by e every
 * tau = time / 3 seconds, so at `time` 1 - e^-3 = 95 % of the interval is covered (whatever the interval). Exponential in
 * semitones: equal-tempered steps glide at the same musical speed up and down. The caller decides, note by note,
 * whether the change glides or jumps (the modes OFF, ON, LEGATO are the app's: easel_glide_set's `glide`).
 * easel_glide_run(n) advances n samples with one exp2 (2^(-n / (tau fs ln 2))): the result does not depend on how
 * the samples are split, up to float rounding. Within 1e-4 st of the target it lands exactly on it.
 * Times 0..10 s (0 or NaN: a jump). */
#ifndef EASEL_GLIDE_H
#define EASEL_GLIDE_H
#include "easel_math.h"

#define EASEL_GLIDE_MAX_S 10.0f

typedef struct { float cur, tgt, d, fs; } easel_glide_t;   /* pitch, target, distance (cur - tgt); private */

void  easel_glide_init(easel_glide_t *g, float sample_rate, float note);   /* at rest on note */
void  easel_glide_set(easel_glide_t *g, float note, int glide);            /* a new target; glide 0: jump there now */
float easel_glide_run(easel_glide_t *g, uint32_t n, float time_s);         /* n samples on; the pitch after them */
#endif
