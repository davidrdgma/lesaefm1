/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pattern sequencer. Pure C99, no libm, no libc, no malloc, fixed size.
 *
 * A pattern is a loop of 1..64 STEPS of the division (a step: 1/4 .. 1/32 of the tempo's beat) holding at most 64
 * NOTES, in time order and never overlapping (one monophonic voice): each its start and length in sub-ticks (512 a
 * step), its note and velocity. A silence is where no note is. The 64 steps are the loop's grid and its capacity, not a
 * quantisation: a note recorded LIVE keeps its own start and length to 1/512 of a step, shorter than an audio block
 * (5.8 ms) at every tempo (40..240 BPM) and division the app offers (the longest: a quarter at 40 BPM, 1.5 s a step,
 * 2.9 ms a sub-tick). Only the loop's end is put on the grid (the nearest whole step). STEP entry puts each note on a
 * step, 3/4 of it long. Since the times are in steps, a new tempo or division plays the same pattern faster or slower.
 *
 * The position: in 1/EASEL_PAT_POS_STEP of a step (3 x 2^22 a step: divisible by each division's MIDI clock ticks, 24,
 * 12, 8, 6, 4 and 3 a step, so a clock follower can keep exactly in step; 64 steps fit in 32 bits).
 *
 * The app plays and records at each audio block's start: the player (easel_pat_play_*) is run by the position's
 * advance since the last block's start and says what sounds from this one's: a note sounds from the first block that
 * starts at or after its onset, to the first that starts at or after its end, and a note that began in a run sounds
 * through the next block at least (a note shorter than a block is not lost); at the loop's end every note ends and the
 * loop starts again. The recorder (easel_pat_rec_*) builds a pattern from the notes played, each at its block's start,
 * the time a running count of the same position: it starts with the first note, ends at a time given (the loop's
 * length: the nearest whole step, but never short of the last note's end: no note dropped or cut; 1..64) or when full
 * (64 notes, or 64 steps: only there is a note cut). LENGTH (steps) may be set shorter or longer afterwards: the notes
 * stay as they are; a note beginning at or past the loop's end is not played (one held across it ends there). A note recorded at a block's start
 * (truncated to its sub-tick, shorter than a block) is played again from that same block of the loop: the take comes
 * back as it was heard, not moved to a grid. */
#ifndef EASEL_PATTERN_H
#define EASEL_PATTERN_H
#include <stdint.h>

#define EASEL_PAT_STEPS 64u
#define EASEL_PAT_NOTES 64u
#define EASEL_PAT_SUB 512u                               /* sub-ticks a step */
#define EASEL_PAT_POS_STEP 12582912u                     /* the position's units a step (3 x 2^22) */
#define EASEL_PAT_POS_SUB (EASEL_PAT_POS_STEP / EASEL_PAT_SUB)   /* 24576 a sub-tick */
#define EASEL_PAT_STEP_LEN 384u                          /* a STEP-entered note: 3/4 of its step */

typedef struct { uint16_t t, len; uint8_t note, vel; } easel_pat_note_t;   /* sub-ticks from the loop's start */

typedef struct {
    easel_pat_note_t ev[EASEL_PAT_NOTES];
    uint8_t n;                           /* notes */
    uint8_t steps;                       /* the loop's length, 1..64 */
} easel_pattern_t;

void easel_pat_clear(easel_pattern_t *p, uint32_t steps);   /* no note, steps (clamped 1..64) */
int  easel_pat_valid(const easel_pattern_t *p);             /* 1: steps 1..64, n <= 64, notes in order, apart, in 64
                                                             * steps, length >= 1, note 0..127, velocity 1..127 */
uint32_t easel_pat_loop(const easel_pattern_t *p);          /* the loop's length in position units */

/* the player */
typedef struct {
    uint32_t pos;                        /* where it is in the loop, 0 .. loop - 1 */
    uint32_t cur_end;                    /* the sounding note's end (position; 0 after the loop wrapped: ends at once) */
    uint32_t loops;                      /* loops completed */
    int16_t  cur;                        /* the note sounding (its index), -1 none */
    uint8_t  next;                       /* the next note to begin */
    uint8_t  fresh;                      /* cur began in the last run: it sounds through the block that follows */
} easel_pat_player_t;

typedef struct {
    int16_t note;                        /* sounding from the run's end (the block's start), -1 none */
    uint8_t vel;                         /* its velocity */
    uint8_t on;                          /* a note began in this run (the one sounding) */
} easel_pat_out_t;

/* from pos (0: the loop's start; wrapped into the loop when run), silent: the first run (advance 0 too) takes the
 * notes at pos itself */
void easel_pat_play_start(easel_pat_player_t *pl, uint32_t pos);
void easel_pat_play_run(easel_pat_player_t *pl, const easel_pattern_t *p, uint32_t adv, easel_pat_out_t *o);
void easel_pat_play_silence(easel_pat_player_t *pl);               /* the note sounding ends now (the position stays) */
/* cued: `before` units before the loop's start, silent until it gets there, then the loop from its start (a clock's
 * next tick: MIDI Start, or PLAY under the clock). loops counts from that start; before 0: as easel_pat_play_start(0) */
void easel_pat_play_cue(easel_pat_player_t *pl, const easel_pattern_t *p, uint32_t before);
int  easel_pat_play_cued(const easel_pat_player_t *pl);           /* 1: not at the loop's start yet */

/* the recorder: rec->take is written; the pattern in use is not touched */
typedef struct {
    easel_pattern_t *take;
    uint32_t origin;                     /* the first note's time (the loop's start) */
    int16_t  open;                       /* the note being held (its index), -1 none */
    uint8_t  started;                    /* a note came */
    uint8_t  full;                       /* 64 notes, or 64 steps: the take is over */
} easel_pat_rec_t;

void easel_pat_rec_begin(easel_pat_rec_t *r, easel_pattern_t *take);
/* the note played changed at time `at` (a running count from the recording's start, non-decreasing): note 0..127 a
 * new note (a new press of the same note too), -1 none held. 0: taken; 1: full (the take is over, this note not in it) */
int  easel_pat_rec_note(easel_pat_rec_t *r, uint32_t at, int32_t note, uint32_t vel);
int  easel_pat_rec_full(const easel_pat_rec_t *r, uint32_t at);    /* 1: the take reached 64 steps at `at` */
/* the take ends at `at`: the note held ends there; the loop the nearest whole step from the first note, or more, to the
 * last note's end (1..64; at 64 notes past it dropped, one held across it cut). 1: a pattern (in take); 0: no note came
 * (take untouched as a pattern: n 0) */
int  easel_pat_rec_end(easel_pat_rec_t *r, uint32_t at);
uint32_t easel_pat_rec_elapsed(const easel_pat_rec_t *r, uint32_t at);   /* from the first note (0 before it) */

/* STEP entry: a note at step s (3/4 of it); 0 ok, 1 full or s past 63. Undo: the note at step s, if any, removed */
int  easel_pat_step_add(easel_pattern_t *p, uint32_t s, uint8_t note, uint8_t vel);
void easel_pat_step_undo(easel_pattern_t *p, uint32_t s);

/* MIDI clock ticks per step for a division in ticks a quarter (24 1/4 .. 3 1/32): the position per tick */
static inline uint32_t easel_pat_tick_units(uint32_t ticks_per_step) { return EASEL_PAT_POS_STEP / ticks_per_step; }

/* the record (the store's object): 'E' 'P' 'A' 'T', version, mode, division, tempo, steps, n, then n x 6 bytes */
#define EASEL_PAT_REC_HEAD 10u
#define EASEL_PAT_REC_MAX (EASEL_PAT_REC_HEAD + 6u * EASEL_PAT_NOTES)
#define EASEL_PAT_VERSION 1u
typedef struct { uint8_t mode, div, tempo; } easel_pat_cfg_t;   /* the app's: checked by it, kept as they are here */
uint32_t easel_pat_pack(const easel_pattern_t *p, const easel_pat_cfg_t *c, uint8_t *buf);   /* bytes written */
int easel_pat_unpack(easel_pattern_t *p, easel_pat_cfg_t *c, const uint8_t *buf, uint32_t n);   /* 1: a valid one */
#endif
