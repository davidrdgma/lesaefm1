/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: band-limited oscillator with phase modulation. Pure C99, float32, no libm, no malloc.
 *
 * One generator = one Q32 phase accumulator + an optional phase offset o[n] = idx[n]*m[n] (PM).
 * Total phase  Phi[n] = phi[n] + o[n]  (turns, unwrapped),  q[n] = frac(Phi[n]).
 * Effective increment d[n] = Phi[n] - Phi[n-1] = inc[n-1] + o[n] - o[n-1]  (can be negative).
 * Discontinuities (saw/pulse: steps -> PolyBLEP; triangle: slope changes -> PolyBLAMP) are located by
 * counting edge crossings between q[n-1] and q[n-1]+d, and corrected exactly under the hypothesis that
 * Phi is linear inside each sample interval. Correction needs one sample of delay: out[i] is wave(q[i-1]).
 * The correction is switched off for the samples where |d| >= 0.45 (the phase is then under-sampled).
 */
#ifndef EASEL_WAVE_H
#define EASEL_WAVE_H
#include "easel_math.h"

typedef enum { EASEL_WAVE_SINE = 0, EASEL_WAVE_TRI, EASEL_WAVE_SAW, EASEL_WAVE_PULSE, EASEL_WAVE_COUNT } easel_wave_t;

typedef struct {
    uint32_t ph;          /* accumulator, turns in Q32 (wraps by overflow) */
    uint32_t inc;         /* last applied increment */
    float    incf;        /* same, as float turns/sample (used only for d) */
    float    q_prev;      /* wrapped phase of the previous sample */
    float    o_prev;      /* PM offset of the previous sample */
    float    corr_after;  /* pending correction for the sample about to be emitted */
    float    pw_last;     /* pulse width used by the previous sample (moving PWM edge) */
    uint8_t  primed;
} easel_wv_t;

void  easel_wv_init(easel_wv_t *s, uint32_t ph, uint32_t inc);
void  easel_wv_set_inc(easel_wv_t *s, uint32_t inc);       /* jump (no ramp) to a new increment, keeps phase and pipeline */

/* Uncorrected waveform at wrapped phase q in [0,1). sine: sin(2 pi q); tri: 0 at q=0 rising, +1 at 1/4;
 * saw: 2q-1; pulse: +1 for q < pw, -1 otherwise, DC removed and scaled to peak <= 1 (dc = 2pw-1, sc = 1/(1+|dc|)). */
float easel_wave_naive(easel_wave_t wave, float q, float pw, float dc, float sc);
float easel_pulse_scale(float pw);                       /* 1 / (1 + |2 pw - 1|) */

/* Renders n samples (any n >= 1). The increment ramps linearly (exact integer ramp) from s->inc to inc_end.
 * pw ramps by dpw per sample. m (may be NULL) is the modulator, idx the PM depth in turns for m = +-1, which
 * ramps by didx per sample. out[i] is the wave at sample i-1 (first sample after init: 0). */
void  easel_wv_run(easel_wv_t *s, easel_wave_t wave, float pw, float dpw, uint32_t inc_end,
                   const float *m, float idx, float didx, uint32_t n, float *out);
#endif
