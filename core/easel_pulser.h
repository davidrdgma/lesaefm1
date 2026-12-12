/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pulser (Buchla Music Easel 208 style). Pure C99, float32, no libm, no malloc.
 *
 * Time is counted in 1/256 samples against the period in the same unit (integers, the remainder kept at each firing):
 * no drift: the period is set to 1/256 sample, firing k within one sample of k * that period, any period. Each firing gives
 *   an event      (easel_events_t: its sample position in the block), and
 *   a control     cv = 1 at the firing, falling linearly to 0 over the period (the decaying "pulser ramp").
 * The two are independent: asking for the events never needs the cv (cv may be NULL) and vice versa.
 * Modes:
 *   OFF    nothing: no events, cv 0; triggers are ignored.
 *   TRIG   one cycle per trigger (manual or external): fires, ramps down over the period, stops at 0.
 *          A trigger during the ramp fires again from the top.
 *   CYCLE  repeats on its own every period; entering CYCLE fires at once; a trigger restarts the period (sync).
 * Period 1 ms .. 60 s (NaN -> 1 ms); a change keeps the phase (the ramp bends, it does not jump).
 * easel_pulser_trigger() fires at the first sample of the next easel_pulser_run(). */
#ifndef EASEL_PULSER_H
#define EASEL_PULSER_H
#include "easel_math.h"
#include "easel_events.h"

typedef enum { EASEL_PULSER_OFF = 0, EASEL_PULSER_TRIG, EASEL_PULSER_CYCLE, EASEL_PULSER_COUNT } easel_pulser_mode_t;

typedef struct {                         /* fields private: the tests read them */
    float    fs, inv_per;
    uint32_t acc, per;                   /* time since the firing and the period, in 1/256 samples */
    uint32_t count;                      /* firings ever */
    uint8_t  mode, active, armed;        /* armed: fires at the next sample */
} easel_pulser_t;

void easel_pulser_init(easel_pulser_t *p, float sample_rate);
void easel_pulser_set(easel_pulser_t *p, easel_pulser_mode_t mode, float period_s);
void easel_pulser_trigger(easel_pulser_t *p);
void easel_pulser_run(easel_pulser_t *p, float *cv, uint32_t n, easel_events_t *ev);   /* ev may be NULL; appended */
#endif
