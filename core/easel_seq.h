/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the five-stage sequencer (Buchla Music Easel 208 style). Pure C99, float32, no libm, no malloc.
 *
 * Five stages, each a control value (0..1) and a pulse switch; a length of 3, 4 or 5 stages. Each advance event
 * (easel_events_t: the pulser's firings, note-ons... merged by the caller) moves to the next stage, 1 2 3 .. length 1 ..
 * Outputs, independent of each other:
 *   cv      the current stage's value, held (a step at the advance's sample; NULL: not written)
 *   events  an event at the advance's sample when the stage entered has its pulse on (NULL: not written)
 * After init or a reset the sequencer stands on stage 1 without having played it: the next advance plays stage 1
 * (its pulse included), the one after stage 2. A reset (easel_seq_reset) takes effect at the first sample of the next
 * run and gives no pulse. easel_seq_step is a manual advance at that same first sample. At most one advance per
 * sample (two sources on the same sample: one advance). A stage past a shortened length goes back to stage 1 at the
 * next advance. The output list must not be the advance list (no event can advance the sequencer that sent it): such
 * a call writes no events. Values NaN -> 0. */
#ifndef EASEL_SEQ_H
#define EASEL_SEQ_H
#include "easel_math.h"
#include "easel_events.h"

#define EASEL_SEQ_STAGES 5u

typedef struct {                         /* fields private: the tests read them */
    float    val[EASEL_SEQ_STAGES];
    uint8_t  pulse[EASEL_SEQ_STAGES];
    uint8_t  len, stage, started;        /* started: the stage it stands on has been played */
    uint8_t  step_req, reset_req;
    uint32_t steps, pulses;              /* advances and pulses out, ever */
} easel_seq_t;

void  easel_seq_init(easel_seq_t *s);                        /* values 0, pulses on, length 5, on stage 1 */
void  easel_seq_set_stage(easel_seq_t *s, uint32_t k, float value, int pulse_on);   /* k 0..4; others ignored */
void  easel_seq_set_length(easel_seq_t *s, uint32_t len);   /* 3..5 */
void  easel_seq_step(easel_seq_t *s);
void  easel_seq_reset(easel_seq_t *s);
float easel_seq_value(const easel_seq_t *s);                 /* the current stage's value */
void  easel_seq_run(easel_seq_t *s, const easel_events_t *adv, float *cv, uint32_t n, easel_events_t *out);
#endif
