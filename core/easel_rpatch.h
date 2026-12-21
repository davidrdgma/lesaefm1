/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: RANDOM PATCH, the modulation matrix's routing made, varied and evolved by chance with a character.
 * Pure C99, integers only (one float-free generator), no libc, no libm, no malloc.
 *
 * WHAT IT WORKS ON. The patch as a preset stores it: EASEL_PR_CORDS cords (easel_pr_cord_t: a source, a destination,
 * a state EMPTY / OFF / ON, a depth -100..100 %), the matrix's routing (core/easel_matrix). It writes cords only, never
 * a parameter, a phase, an envelope, a sequencer or a transport: the caller takes the cords to the matrix (which fades
 * every change: its own continuity), and may glide them there.
 *
 * ITS OWN GENERATOR (xorshift32 13/17/5, easel_rp_t.s), never the Source of Uncertainty's nor MUTATE's: the same seed
 * and the same calls give the same patches, on any machine. INTENSITY 0..100: at 0 nothing changes and nothing is
 * drawn (every call returns 0, the state untouched).
 *
 * PROFILES (EASEL_RP_*): each its own table, not a seed: which sources and destinations it favours, which pairs it
 * hears as a relationship (a bonus), how many cords and how deep, how often a depth may go negative, how a MUTATE
 * moves a patch, and how EVOLVE moves it (the events' interval and spread, a depth's walk, a route's change, the glide
 * the caller should use, events on the beat or on a clock):
 *   ORGANIC   smooth sources (the envelope, the slow modulator, pressure) into timbre, the gates, PM and AM; few
 *             cords, moderate; the depths walk with momentum (correlated: they keep a direction a while), gradually
 *             (RATE 8: most of a walk's way in some 5 s); routes rarely change
 *   RHYTHMIC  the pulser, the sequencer and the envelope into the gates, timbre, pitch (in musical intervals: a fifth,
 *             an octave) and the pulser's period; positive mostly; events on the beat (the caller's), each moving one
 *             cord to another of four levels of its own depth (an accent pattern), a route now and then on the bar
 *   CHAOTIC   every source, into the modulator's frequency, the period, PM, pitch: loops through the matrix (the
 *             modulator into its own frequency, the pulser into its own period) favoured; deep, either sign; events at
 *             random intervals (widely spread), depths jumping, routes often changing, cords coming and going, every
 *             destination's sum bounded
 *   DRONE     the slow modulator, the random values and the sequencer into timbre, PM, the modulator's frequency, AM;
 *             never pitch; few cords, shallow to moderate; slow events, correlated walks, a long glide (RATE 8: a
 *             walk's way in some 10 s, never at rest)
 *   NOISE     the random values, the modulator and the pulser into PM, the modulator's frequency, AM, timbre; many
 *             cords, deep, either sign; fast events, large steps, a short glide; every destination's sum bounded
 *             (controlled instability: never past the matrix's full scale twice over)
 * ORGANIC, RHYTHMIC, DRONE: EVOLVE moves what is heard. A cord whose source stands still (its activity under 20: the
 * modulator at audio rate, the pulser or the sequencer off, the random values not drawn) is given a moving source, its
 * destination and depth kept; a walk (ORGANIC, DRONE) at a full destination turns back as at its window's edge.
 *
 * MEANINGFUL ROUTES. A pair's chance is its source's weight x its destination's weight x the source's activity now
 * (easel_rp_act: the caller's 0..100 per source: a pulser switched off, a sequencer standing, a modulator at audio
 * rate (the matrix fades it) count for little), x its bonus if the profile hears it as a relationship. Never a pair
 * already in the patch (no duplicates), never a source or destination past the matrix's, never a negative depth into
 * an LPG's drive (a gate shut by a cord: silence), every destination's sum of |depth| within the profile's cap (pitch
 * its own), the depths within -100..100. */
#ifndef EASEL_RPATCH_H
#define EASEL_RPATCH_H
#include <stdint.h>
#include "easel_preset.h"
#include "easel_matrix.h"

enum { EASEL_RP_ORGANIC, EASEL_RP_RHYTHMIC, EASEL_RP_CHAOTIC, EASEL_RP_DRONE, EASEL_RP_NOISE, EASEL_RP_PROFILES };
#define EASEL_RP_RATES 8u                 /* EVOLVE's rates 1..8 (4: the profile's own interval) */

typedef struct {
    uint32_t s;                           /* the generator */
    int8_t   vel[EASEL_PR_CORDS];         /* each cord's walk: its direction and speed (ORGANIC, DRONE: momentum) */
    int8_t   home[EASEL_PR_CORDS];        /* each depth as made or taken (RHYTHMIC's levels; the walks' centre) */
    uint32_t beat;                        /* EVOLVE's events so far (RHYTHMIC: the bar) */
} easel_rp_t;
typedef struct { uint8_t a[EASEL_MX_SRC_COUNT]; } easel_rp_act_t;   /* each source's activity now, 0..100 */

void        easel_rp_seed(easel_rp_t *r, uint32_t seed);   /* 0 -> a fixed nonzero seed; the walks reset */
/* the cords of c whose bit is set in which taken as they are (a preset's, a RECALL's, a RESTORE's, the player's): each
 * walk's centre, RHYTHMIC's levels, its depth now, at rest (not the centre a cord before it in the slot had) */
void        easel_rp_adopt(easel_rp_t *r, const easel_pr_cord_t *c, uint32_t which);
const char *easel_rp_name(uint32_t prof);                  /* "ORGANIC" .. ; NULL past the last */
uint32_t    easel_rp_glide(uint32_t prof);                 /* the depth glide the profile asks for, % a second */
int         easel_rp_on_beat(uint32_t prof);               /* 1: EVOLVE's events on the beat (RHYTHMIC) */
/* EVOLVE: ms until the next event at rate 1..8 (draws for the spread; rate 0: 0, nothing drawn) */
uint32_t    easel_rp_interval(easel_rp_t *r, uint32_t prof, uint32_t rate);
/* the operations, on c[EASEL_PR_CORDS] in place: the number of cords changed (a cord made, removed, re-routed or
 * moved counts one). keep: a bit a cord never touched (the player's own, held); intensity 0: nothing, 0 */
uint32_t    easel_rp_generate(easel_rp_t *r, easel_pr_cord_t *c, uint32_t prof, uint32_t intensity,
                              const easel_rp_act_t *act);   /* a new patch, the whole table (kept cords: none) */
uint32_t    easel_rp_mutate(easel_rp_t *r, easel_pr_cord_t *c, uint32_t prof, uint32_t intensity,
                            const easel_rp_act_t *act, uint32_t keep);   /* a part changed, the rest as it was */
uint32_t    easel_rp_evolve(easel_rp_t *r, easel_pr_cord_t *c, uint32_t prof, uint32_t intensity,
                            const easel_rp_act_t *act, uint32_t keep);   /* one event of EVOLVE (fewer cords it may
                                                                          * move than the profile's fewest: one made) */
/* 1: every cord in range, no pair twice, no negative LPG drive, every destination within cap (prof < PROFILES: that
 * profile's caps; else the matrix's limits only) */
int         easel_rp_valid(const easel_pr_cord_t *c, uint32_t prof);
uint32_t    easel_rp_count(const easel_pr_cord_t *c);       /* cords in use */
#endif
