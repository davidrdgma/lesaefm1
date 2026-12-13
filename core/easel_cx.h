/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Complex Oscillator (Buchla 208-inspired). Pure C99, float32, no libm, no platform headers, no malloc.
 *
 *   MOD OSC (Q32 phase, ratio or Hz) --m--> pitch_mod (slow, per chunk) -> MAIN OSC phase increment
 *                                       --m--> PM: Phi = phi + idx*m   -> wave + PolyBLEP/BLAMP
 *                                       --m--> tim_mod: fold drive      -> FOLD (smooth or hard)
 *                                       --m--> am_depth                 -> AM (unipolar or balanced) -> clip +-1
 *
 * Latency: one sample (22.7 us) on the whole wave path. The modulator seen by PM is one further sample behind the
 * carrier phase, which only shifts the modulator's phase by fm/fs turns (free-running oscillators).
 * Control: easel_cx_set() once per block; every parameter that has a "_cur" ramps linearly over each chunk of at
 * most EASEL_BLOCK_MAX samples. pitch_hz is applied through the same exact integer ramp.
 * fold_bias is reserved: the field exists, is forced to 0 and is ignored.
 * A change of wave, main or modulator, cross-fades the old wave into the new one over EASEL_CX_XFADE samples, linearly,
 * from the next rendered sample (each wave keeps its own BLEP pipeline meanwhile): no step in the output, nor in what the
 * modulator drives (PM, pitch, fold, AM). The fade's length and shape do not depend on how the render is split (its
 * position is kept between calls). A change during a fade waits for it to end (the latest change wins) and starts at
 * once on the sample it ends, so a burst of changes never cuts a fade short.
 *
 * Guarantees (what is tested):
 *   - output is finite and within [-1, 1] for any parameter values, including NaN/inf;
 *   - defaults give the sine of the prototype (delayed by one sample);
 *   - fm_bw bounds PM aliasing ONLY for a sine carrier, a sine modulator and no AM / fold / tim_mod / pitch_mod
 *     (Carson rule); with saw/pulse/tri either side the aliasing is inherent and only the BLEP/BLAMP applies;
 *   - fold_bw: measured ONLY for fold_shape = SMOOTH, fold = 1 held constant, fold_bw = 0.30, a plain sine carrier at
 *     fs = 44100 Hz (501, 1001, 2003, 5006 Hz), fm_index = 0, tim_mod = 0, pitch_mod_oct = 0, am_depth = 0 (AM follows the
 *     fold and creates sidebands that are not covered). Result: alias <= -46 dB (<= -79 dB up to 2 kHz). No guarantee for other
 *     fold_bw values, fold < 1, a non-sine carrier, PM, tim_mod, pitch_mod, AM or other sample rates; the hard fold is "raw".
 *   - control grid: pitch_mod_oct is updated on absolute 256-sample control boundaries, independent of how
 *     easel_cx_render() calls are split (tested). Other ramps still restart at each set()/render piece.
 */
#ifndef EASEL_CX_H
#define EASEL_CX_H
#include "easel_wave.h"
#include "easel_fold.h"

#define EASEL_BLOCK_MAX 256u
#define EASEL_CX_XFADE  256u           /* wave change cross-fade, samples */

typedef enum { EASEL_FOLD_SMOOTH = 0, EASEL_FOLD_HARD, EASEL_FOLD_COUNT } easel_fold_shape_t;

typedef struct {                       /* what the app sets, once per block */
    float              pitch_hz;       /* main oscillator, 8.18 .. 0.45*fs */
    float              pitch_mod_oct;  /* slow pitch modulation by m, octaves for m = +-1, 0..2 (control rate) */
    easel_wave_t       wave;
    float              pw;             /* pulse width 0.02..0.98 */
    uint8_t            mod_track;      /* 1: modulator = pitch_hz * mod_ratio; 0: modulator = mod_hz */
    float              mod_ratio;      /* 0.125..16 */
    float              mod_hz;         /* 0.02..5000 */
    easel_wave_t       mod_wave;
    float              fm_index;       /* PM depth in turns for m = +-1, 0..4 */
    float              fm_bw;          /* highest sideband as a fraction of fs: 0.05..8; 0.30 clean, >= 8 raw (no limit) */
    float              tim_mod;        /* m -> fold drive, 0..1 */
    float              am_depth;       /* 0..1 */
    uint8_t            am_ring;        /* 0 unipolar, 1 balanced */
    easel_fold_shape_t fold_shape;
    float              fold;           /* 0..1 */
    float              fold_bw;        /* smooth fold: caps the drive, beta <= fold_bw*fs/pitch_hz - 1 (pitch_hz is the set pitch,
                                        * not the modulated one); 0.05..8, >= 8 = no cap. See the guarantee note above. */
    float              fold_bias;      /* reserved, ignored (forced to 0) */
} easel_cx_params_t;

typedef struct {                       /* fields are private: only the tests read them. Static storage, ~2.2 KiB */
    float             sample_rate, inv_sr;
    easel_cx_params_t p;               /* last targets, sanitised */
    easel_wv_t        main, main_prev, mod, mod_prev;
    easel_wave_t      wave_cur, wave_prev, mod_wave_cur, mod_wave_prev;   /* the waves running, and the outgoing ones */
    float             fold_cur, cap_cur, idx_cur, tim_cur, am_cur, pw_cur;   /* ramped values */
    float             oct_cur;         /* slow pitch modulation state, octaves (updated on control-block boundaries only) */
    float             oct_gain;        /* exp2(oct_cur), computed once per control block */
    float             m_ctl;           /* modulator sample at the end of the previous control block (feeds pitch_mod) */
    float             m_last;          /* previous modulator sample (fold/AM alignment across render pieces) */
    uint32_t          ctl_pos;         /* position inside the 256-sample control block, 0..255 */
    uint32_t          ctl_inc0, ctl_end, ctl_base;   /* pitch ramp line: start increment, target, block position where it starts */
    int32_t           ctl_q, ctl_r;    /* its integer slope (quotient, remainder) over 256 - ctl_base steps */
    uint8_t           cur_valid;       /* 0 until the first chunk: ramps start at their targets */
    uint16_t          xf_left;         /* main wave cross-fade: samples left (0: none) */
    uint16_t          mxf_left;        /* the modulator's */
    float             mod_buf[EASEL_BLOCK_MAX];
    float             xbuf[EASEL_BLOCK_MAX];
} easel_cx_t;

typedef char easel_assert_block[(EASEL_BLOCK_MAX >= 1u) ? 1 : -1];

void easel_cx_init(easel_cx_t *c, float sample_rate);
void easel_cx_params_default(easel_cx_params_t *p);
void easel_cx_set(easel_cx_t *c, const easel_cx_params_t *p);        /* sanitises everything; NaN -> lower bound */
void easel_cx_render(easel_cx_t *c, float *out, uint32_t n);         /* any n; internal chunks of 256 */
/* The same, and the modulation oscillator's own signal as well (mod_out, may be NULL): the very samples that drive the
 * PM (no second oscillator, nothing in the modulation changes), one sample late like the main output (first sample 0); band-limited like the main wave (a sine stays in -1..1; a corrected edge may overshoot a
 * little). out is identical to easel_cx_render()'s. */
void easel_cx_render_mod(easel_cx_t *c, float *out, float *mod_out, uint32_t n);
/* The modulator's state, for a control-rate reader (the modulation matrix): its last rendered sample (0 before any),
 * and its frequency as last set (ratio x pitch, or its own Hz), Hz. Neither changes anything. */
float easel_cx_mod_last(const easel_cx_t *c);
float easel_cx_mod_hz(const easel_cx_t *c);
/* The main oscillator's own phase (Q32 turns, before the PM offset) and its increment per sample (inc, may be NULL), as
 * the last render left them: for a display that starts its picture where the wave's cycle starts. Changes nothing. */
uint32_t easel_cx_main_phase(const easel_cx_t *c, uint32_t *inc);
#endif
