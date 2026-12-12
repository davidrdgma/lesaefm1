/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: low pass gate (Buchla 292 inspired), driven by a vactrol cell (easel_vactrol). Pure C99, float32, no libm,
 * no malloc.
 *
 * Per sample, with l the cell (0..1):
 *   filter  two cascaded one-pole low-passes (trapezoidal / TPT), no resonance, coefficient
 *           k = k_min * 2^(l * oct), k <= 1/2;  k = G / (1 + G), G = tan(pi fc / fs) for each pole:
 *           fc = 20 Hz at l = 0 .. fs/4 at l = 1 (11.0 kHz at 44.1 kHz), exponential in between (in k).
 *           k <= 1/2 keeps each pole's impulse response non-negative: |y| <= max |x| for any input.
 *   VCA     y = l * x
 *   LPF     y = min(1, 20 l) * lp(x)     (the gain only takes the last -26 dB of the tail: closed is silent)
 *   BOTH    y = l * lp(x)
 * The filter runs in every mode, so a mode change finds it warm; the change is a linear crossfade over 256 samples
 * (a change asked during a crossfade waits for it to finish: call easel_lpg_set_mode() every block).
 * |y| <= max |x| in every mode and during crossfades; a non-finite input resets the filter at the next block. */
#ifndef EASEL_LPG_H
#define EASEL_LPG_H
#include "easel_math.h"

typedef enum { EASEL_LPG_VCA = 0, EASEL_LPG_LPF, EASEL_LPG_BOTH, EASEL_LPG_COUNT } easel_lpg_mode_t;

#define EASEL_LPG_FC_MIN  20.0f
#define EASEL_LPG_K_MAX   0.5f
#define EASEL_LPG_LEAK    20.0f
#define EASEL_LPG_XFADE   256u

typedef struct {                         /* fields private: the tests read them */
    float    k_min, oct;                 /* k = k_min * 2^(l * oct) */
    float    s1, s2;                     /* the two poles' states */
    uint8_t  mode, prev;
    uint32_t xf;                         /* crossfade samples left (prev -> mode) */
} easel_lpg_t;

void  easel_lpg_init(easel_lpg_t *g, float sample_rate);
int   easel_lpg_set_mode(easel_lpg_t *g, easel_lpg_mode_t m);   /* 1: taken (or already so), 0: wait (crossfade) */
float easel_lpg_k(const easel_lpg_t *g, float cell);            /* the filter coefficient for a cell value */
void  easel_lpg_run(easel_lpg_t *g, float *x, const float *cell, uint32_t n);   /* x in place */
#endif
