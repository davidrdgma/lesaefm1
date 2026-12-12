/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: spring reverb (after the Buchla Music Easel 208's spring tank). Pure C99, float32, no libm, no malloc;
 * static buffers (~15 KiB, sized for fs <= 48 kHz).
 *
 *   in -> band-limit (one-pole high-pass 100 Hz, low-pass 4.5 kHz: a tank's transducers) -> two springs, summed:
 *   spring k:  v = in + g * LP( AP^M( delay_Dk(v) ) )         wet_k = AP^M( delay_Dk(v) )
 *     delay    D1 = 29.5 ms, D2 = 40.3 ms: the transit times (periodic, distinct echoes: not a dense hall tail)
 *     AP^M     M = 16 stretched allpasses (a + z^-K) / (1 + a z^-K), K = 3, a < 0: the low frequencies are delayed
 *              more than the high ones, and more at each round trip: the spring's dispersion, its falling "chirp";
 *              group delay of the cascade M K (1 - a^2) / (1 + 2 a cos(K w) + a^2) samples. Normalised lattice
 *              form (y = a x + kc d, w = kc x - a d, kc = sqrt(1 - a^2)): orthogonal, so a character changed while
 *              the springs ring cannot pump energy into the loops (a direct form did: x4.5 louder in a test)
 *     LP       one pole in the loop (damping): the highs die sooner (decay depends on frequency)
 *     g        from the decay time: RT60 at low frequency = decay (the loop length counts the cascade's delay at DC)
 *   out = dry + amount * wet, through a soft limiter: exactly linear while |out| <= 0.5, never beyond +-0.98
 *   (the app's mix is at most 0.5: its dry signal is never touched; only a loud wet sum is rounded off).
 * Controls (easel_spring_set, once per block): amount 0..1 (a ramp of 1/256 per sample), decay 0.2..10 s, damping
 * 0..1 (loop low-pass 10 kHz .. 1 kHz), character 0..1 (dispersion a = -0.4 .. -0.8; the second spring 0.92 x).
 * Decay, damping and character glide over each block (no zipper). NaN -> the lower bound.
 * Off (amount 0, and the ramp at 0): the call returns at once, the buffer untouched (bit for bit) and the springs
 * idle; turning it on again starts from empty springs. While on, the springs ring on after the input stops (tails).
 * A non-finite input sample enters as 0; a non-finite state (never expected) empties the springs. Below 1e-15 the
 * recirculating values are flushed to 0 (no denormals; a tail ends in exact silence). */
#ifndef EASEL_SPRING_H
#define EASEL_SPRING_H
#include "easel_math.h"

#define EASEL_SPR_M   16u                /* allpasses per spring */
#define EASEL_SPR_K   3u                 /* their stretch */
#define EASEL_SPR_N1  1420u              /* delay buffers: 29.5 ms and 40.3 ms at <= 48 kHz */
#define EASEL_SPR_N2  1940u
#define EASEL_SPR_D1_S 0.0295f
#define EASEL_SPR_D2_S 0.0403f

typedef struct {                         /* fields private: the tests read them */
    float    fs;
    float    buf1[EASEL_SPR_N1], buf2[EASEL_SPR_N2];
    uint32_t d1, d2, p1, p2;             /* delays (samples) and write positions */
    float    ap1[EASEL_SPR_M][EASEL_SPR_K], ap2[EASEL_SPR_M][EASEL_SPR_K];
    uint32_t kp;                         /* the allpasses' common phase, 0..K-1 */
    float    lp1, lp2;                   /* loop low-pass states */
    float    hp_x, hp_y, bl_y;           /* band-limit states */
    float    hp_c, bl_c;
    float    amt, amt_t;                 /* amount now and target */
    float    g, g2, c, a;                /* loop gains (spring 1, 2), damping coefficient, dispersion: now */
    float    g_t, g2_t, c_t, a_t;        /* and targets */
    uint8_t  active;
} easel_spring_t;

void easel_spring_init(easel_spring_t *s, float sample_rate);
void easel_spring_set(easel_spring_t *s, float amount, float decay_s, float damping, float character);
void easel_spring_process(easel_spring_t *s, float *x, uint32_t n);     /* in place: dry in, dry + wet out */
float easel_spring_loop_gain(float decay_s, float a, uint32_t d, float fs);   /* g for a decay (the tests use it) */
#endif
