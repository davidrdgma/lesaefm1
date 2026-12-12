/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: sine oscillator (prototype). Pure C99: no libm, no hardware, no platform headers. */
#ifndef EASEL_OSC_H
#define EASEL_OSC_H
#include <stdint.h>

typedef struct {
    float phase;     /* turns, [0,1) */
    float inc;       /* turns per sample = hz / sample_rate */
    float inv_sr;    /* 1 / sample_rate */
    float max_inc;   /* Nyquist guard, 0.45 turns/sample */
} easel_osc_t;

float easel_sin_turns(float turns);                       /* sin(2*pi*turns), turns in [0,1) (not checked) */
void  easel_osc_init(easel_osc_t *o, float sample_rate);
void  easel_osc_set_freq(easel_osc_t *o, float hz);       /* clamped to 0 .. 0.45*sample_rate */
void  easel_osc_render(easel_osc_t *o, float *out, uint32_t n);   /* n mono samples in -1..1 */
#endif
