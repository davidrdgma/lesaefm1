/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Attack / Sustain / Decay envelope (Buchla Music Easel style). Pure C99, float32, no libm, no malloc.
 *
 * Linear segments in the control domain (the vactrol, easel_vactrol, gives the curve):
 *   ATTACK   level rises at 1/attack per second from wherever it is (a retrigger never jumps);
 *   SUSTAIN  level held at 1 for at least `sustain` seconds, and as long as the gate stays high;
 *   DECAY    level falls at 1/decay per second to 0 (IDLE).
 * An attack always completes (a short tap still gives the whole A + S + D). A trigger (a new note) or a rising gate
 * starts the attack again from the level now. Times: attack 0.5 ms..20 s, sustain 0..20 s, decay 1 ms..30 s
 * (NaN -> lower bound). Changing a time changes the slope of the segment in progress, never the level.
 * Control: easel_env_set() / easel_env_gate() once per block, then easel_env_run(). */
#ifndef EASEL_ENV_H
#define EASEL_ENV_H
#include "easel_math.h"

typedef enum { EASEL_ENV_IDLE = 0, EASEL_ENV_ATTACK, EASEL_ENV_SUSTAIN, EASEL_ENV_DECAY } easel_env_stage_t;

typedef struct {                         /* fields are private: only the tests read them */
    float    fs;
    float    level;                      /* 0..1 */
    float    ra, rd;                     /* attack and decay steps per sample */
    float    sus_s;                      /* sustain time, seconds */
    uint32_t hold;                       /* sustain samples left */
    uint8_t  stage, gate;
} easel_env_t;

void easel_env_init(easel_env_t *e, float sample_rate);
void easel_env_set(easel_env_t *e, float attack_s, float sustain_s, float decay_s);
void easel_env_gate(easel_env_t *e, int gate, int trig);   /* trig: a new note while the gate may already be high */
void easel_env_run(easel_env_t *e, float *out, uint32_t n); /* n control samples, 0..1 */
#endif
