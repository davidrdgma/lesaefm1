/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Attack / Sustain / Decay envelope (Buchla Music Easel 208 style). Pure C99, float32, no libm, no malloc.
 *
 * Linear segments in the control domain (the vactrol, easel_vactrol, gives the curve):
 *   ATTACK   level rises at 1/attack per second from wherever it is (a retrigger never jumps);
 *   SUSTAIN  level held at 1 for at least `sustain` seconds; in SUSTAINED mode also as long as the gate stays high;
 *   DECAY    level falls at 1/decay per second to 0 (IDLE).
 * Modes (the 208's switch):
 *   SUSTAINED  (the default) the gate (a key held, the drone) holds the level at 1 after the sustain time;
 *   TRANSIENT  the gate's length does not matter: every strike gives the whole attack, sustain time and decay.
 * Strikes: a trigger (a new note, a pulse of the pulser or the sequencer) or a rising gate starts the attack again from
 * the level now. An attack always completes (a short tap still gives the whole A + S + D, in both modes); a strike
 * during the sustain starts its time again. Times: attack 0.5 ms..60 s, sustain 0..60 s, decay 1 ms..60 s
 * (NaN -> lower bound).
 * Changes while the envelope runs are continuous: a new attack or decay time changes the slope of the segment in
 * progress, never the level; a new sustain time is measured against the time already held (shorter than that: the
 * decay starts now); a mode change applies at the next sample of the sustain.
 * The level is an integer, 1 = 2^31: segments are exact in length (within 0.3 % at 60 s and 192 kHz) and drift-free
 * however slow; out is the level as float, 0..1.
 * For a modulation matrix: easel_env_time_from_norm() / easel_env_norm_from_time() map 0..1 to 0.5 ms..60 s on an
 * exponential curve (equal steps = equal ratios), the domain in which time modulation adds.
 * Control: easel_env_set() / easel_env_set_mode() / easel_env_gate() once per block (or per piece), then
 * easel_env_run(). */
#ifndef EASEL_ENV_H
#define EASEL_ENV_H
#include "easel_math.h"

typedef enum { EASEL_ENV_IDLE = 0, EASEL_ENV_ATTACK, EASEL_ENV_SUSTAIN, EASEL_ENV_DECAY } easel_env_stage_t;
typedef enum { EASEL_ENV_SUSTAINED = 0, EASEL_ENV_TRANSIENT, EASEL_ENV_MODES } easel_env_mode_t;

#define EASEL_ENV_ONE      2147483648u   /* level 1 (2^31) */
#define EASEL_ENV_T_MIN    0.0005f       /* the time curve's ends, s (attack's minimum) */
#define EASEL_ENV_T_MAX    60.0f
#define EASEL_ENV_D_MIN    0.001f        /* decay's minimum, s */
#define EASEL_ENV_T_OCT    16.8726751f   /* log2(T_MAX / T_MIN) */

typedef struct {                         /* fields are private: only the tests and the app's checks read them */
    float    fs;
    float    level;                      /* the last output, 0..1 */
    uint32_t q;                          /* the level, 1 = EASEL_ENV_ONE */
    uint32_t ra, rd;                     /* attack and decay steps per sample, >= 1 */
    uint32_t sus_n;                      /* sustain time, samples */
    uint32_t held;                       /* samples held in this sustain so far (stops counting at sus_n) */
    uint8_t  stage, gate, mode;
} easel_env_t;

void  easel_env_init(easel_env_t *e, float sample_rate);           /* idle, SUSTAINED, 5 ms / 0 / 500 ms */
void  easel_env_set(easel_env_t *e, float attack_s, float sustain_s, float decay_s);
void  easel_env_set_mode(easel_env_t *e, easel_env_mode_t m);      /* out of range -> SUSTAINED */
void  easel_env_gate(easel_env_t *e, int gate, int trig);          /* trig: a strike while the gate may already be high */
void  easel_env_run(easel_env_t *e, float *out, uint32_t n);       /* n control samples, 0..1 */
float easel_env_time_from_norm(float x);                           /* 0..1 -> 0.5 ms..60 s; NaN -> 0.5 ms */
float easel_env_norm_from_time(float t);                           /* the inverse, clamped to 0..1 */
#endif
