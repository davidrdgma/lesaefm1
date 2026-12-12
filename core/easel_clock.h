/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: an external MIDI clock follower (24 ticks a quarter note). Pure C99, no libm, no malloc.
 *
 * The caller hands it the real-time messages with the sample time they are taken at (a running count of samples:
 * the app's audio blocks, so a message is placed at its block's start):
 *   Start     (FA) back to the song's start, running: the next tick is the first beat and fires;
 *   Continue  (FB) running again from where Stop left it (no Song Position Pointer: Continue resumes the count);
 *   Stop      (FC) not running: ticks are counted for the tempo, nothing fires, the position holds;
 *   tick      (F8) while running, every `div` ticks from Start fires (easel_clock_tick returns 1): div 24 a quarter,
 *             12 an eighth, 6 a sixteenth, 8 and 4 the triplets.
 * The tempo: the tick period measured from the samples between ticks, over spans of 24 ticks (a quarter note)
 * once there are 24, before that from the first gap seen; successive spans within 10 % of it are averaged (a quarter
 * of each new one: the block jitter, up to one block a span, shrinks), a span further off is a new tempo, taken at
 * once; a tick more than a second after the last starts the measure again.
 * easel_clock_period() gives the firing period (div x the tick period) for the pulser's ramp; 0 while unknown. */
#ifndef EASEL_CLOCK_H
#define EASEL_CLOCK_H
#include "easel_math.h"

#define EASEL_CLOCK_PPQN 24u

typedef struct {                         /* fields private: the tests read them */
    uint32_t pos;                        /* ticks since Start (the position) */
    uint32_t ph;                         /* ticks into the current division, 0..div-1 */
    uint32_t div;                        /* ticks per firing, 1..96 */
    uint32_t last_t;                     /* the last tick's time, samples */
    uint32_t anchor_t, anchor_n;         /* the span being measured: its first tick's time, ticks in it so far */
    uint32_t ticks;                      /* ticks seen, ever */
    float    per;                        /* the tick period, samples (0: unknown) */
    float    gap_max;                    /* a longer gap starts the measure again (one second), samples */
    uint8_t  running, seen;              /* seen: a tick has come (last_t is valid) */
    uint8_t  measured;                   /* a whole span has been measured (per is a tempo, not a guess) */
} easel_clock_t;

void  easel_clock_init(easel_clock_t *c, float sample_rate);   /* stopped, div 6, tempo unknown */
void  easel_clock_set_div(easel_clock_t *c, uint32_t div);     /* clamped 1..96 */
void  easel_clock_start(easel_clock_t *c);
void  easel_clock_continue(easel_clock_t *c);
void  easel_clock_stop(easel_clock_t *c);
int   easel_clock_tick(easel_clock_t *c, uint32_t t);          /* a tick at time t (samples): 1 = it fires */
float easel_clock_period(const easel_clock_t *c);              /* samples per firing, 0 unknown */
#endif
