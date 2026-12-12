/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the modulation matrix (a virtual patch field, Buchla Music Easel 208 inspired). Pure C99, float32,
 * no libm, no malloc, fixed capacity.
 *
 * WHAT IT IS. A table of EASEL_MX_SLOTS connections, each: a source, a destination, a bipolar depth (-1..+1) and an
 * on/off switch. The matrix only ever produces OFFSETS: for each destination the sum of its active connections, in
 * the destination's unit. The caller adds them to its own value (the knob, plus the fixed "normalled" routes it
 * already has) once, at that destination's one summing point: the base value is never written, and a connection is
 * never applied twice. A (source, destination) pair holds one slot at most: easel_mx_connect() finds the slot that
 * has it; a slot set to a pair an earlier slot already holds is a duplicate and adds nothing (the lower slot wins).
 *
 * CONTROL RATE, NOT AUDIO. The matrix runs on a fixed grid of EASEL_MX_TICK samples counted from init (32: 1378 Hz at
 * 44.1 kHz), independent of how the caller splits its audio: at each tick the caller gives the sources' values
 * (easel_mx_set_source), calls easel_mx_tick(), and reads the destinations until the next tick. Audio-rate modulation
 * (the modulation oscillator's PM / AM / fold / pitch inside easel_cx, the LPG channels) stays where it is, outside.
 *
 * SOURCES (sampled at the tick; values outside the range are clamped, NaN -> 0):
 *   MODOSC   bipolar  -1..1   the modulation oscillator, as an LFO. A tick-rate sample of it would alias at audio
 *                             rates: the caller fades it out above EASEL_MX_MODOSC_HI (full below _LO).
 *   ENV      unipolar  0..1   the envelope's level.
 *   PULSER   unipolar  0..1   the pulser's decaying ramp.
 *   RND1..4  bipolar  -1..1   the Source of Uncertainty's four held values, 2 v - 1 (0 before the first draw).
 *   SEQ      unipolar  0..1   the sequencer's stage value (held, steps at each advance).
 *   PRESSURE -1..1            the keys' pressure: the caller gives it unipolar (0..1, 0 at rest) or bipolarised
 *                             (2 p - 1: -1 at rest, +1 at full pressure), smoothed.
 * DESTINATIONS (offset = clamp(sum of depth x source, -1, 1) x full scale; the caller clamps base + offset to the
 * destination's own legal range):
 *   PITCH    +-24 semitones     applied per tick (the oscillator ramps its increment); no smoothing: a stepped source
 *                               gives steps, as the 208's random and sequencer voltages do.
 *   PM       +-2 turns          PM index; smoothed (tau EASEL_MX_TAU_SMOOTH).
 *   TIMBRE   +-1                the wavefolder's amount; smoothed.
 *   AM       +-1                AM depth; smoothed.
 *   MODFREQ  +-4 octaves        the modulation oscillator's frequency (its ratio, or its free Hz); smoothed.
 *   LPG1     +-1                LPG 1's drive (into its vactrol: the cell smooths it further); per sample: linear
 *   LPG2     +-1                from the previous tick's value to this one's (easel_mx_ramp_add).
 *   PERIOD   +-4 octaves        the pulser's period (+ = longer, slower); read once per audio block.
 *
 * CONTINUITY. Every connection's gain ramps to depth x on at EASEL_MX_SLEW_S per unit (10 ms from 0 to 1): creating,
 * deleting, switching on or off, changing a depth never steps the output. Changing a live slot's source or
 * destination fades it out on the old route and in on the new one. A deleted slot fades out, then is free. The
 * smoothed destinations add a one-pole low-pass (tau 3 ms) on the sum, so a stepped source does not click an
 * amplitude. NaN depths -> 0, depths clamped to -1..1.
 *
 * ORDER AND DELAYS (deterministic, no recursion, no algebraic loop). easel_mx_tick() reads only the sources as set,
 * in slot order, and writes only the destinations: nothing it writes is read in the same tick. The caller sets each
 * source from state computed by the samples BEFORE the tick (the modulator's last sample, the envelope's last level,
 * the ramp and the values at the tick's first sample); a destination acts on the samples AFTER it. So every loop
 * through the matrix (MODOSC -> MODFREQ, MODOSC -> PM, PULSER -> PERIOD, ENV -> LPG ...) has an explicit delay: one
 * tick (EASEL_MX_TICK samples), or for PERIOD the rest of the audio block (applied at the next block).
 *
 * EXTENSION. Sources are numbered values the caller supplies, the matrix does not know where they come from: macros
 * will be new source ids (after EASEL_MX_SRC_PRESSURE), new destinations new ids; the connection
 * table is plain data (easel_mx_conn_t) for presets to store. None of them exists yet.
 * Cost per tick: one multiply-add per active connection, one clamp and one pole per destination. */
#ifndef EASEL_MATRIX_H
#define EASEL_MATRIX_H
#include "easel_math.h"

#define EASEL_MX_SLOTS       16u
#define EASEL_MX_TICK        32u          /* samples per control tick */
#define EASEL_MX_SLEW_S      0.010f       /* a connection's gain: seconds per unit of change */
#define EASEL_MX_TAU_SMOOTH  0.003f       /* the smoothed destinations' time constant, s */
#define EASEL_MX_MODOSC_LO   40.0f        /* MODOSC as a source: full below, faded to 0 at _HI (Hz) */
#define EASEL_MX_MODOSC_HI   80.0f

typedef enum { EASEL_MX_SRC_MODOSC = 0, EASEL_MX_SRC_ENV, EASEL_MX_SRC_PULSER, EASEL_MX_SRC_RND1, EASEL_MX_SRC_RND2,
               EASEL_MX_SRC_RND3, EASEL_MX_SRC_RND4, EASEL_MX_SRC_SEQ, EASEL_MX_SRC_PRESSURE,
               EASEL_MX_SRC_COUNT } easel_mx_src_t;
typedef enum { EASEL_MX_DST_PITCH = 0, EASEL_MX_DST_PM, EASEL_MX_DST_TIMBRE, EASEL_MX_DST_AM, EASEL_MX_DST_MODFREQ,
               EASEL_MX_DST_LPG1, EASEL_MX_DST_LPG2, EASEL_MX_DST_PERIOD, EASEL_MX_DST_COUNT } easel_mx_dst_t;

typedef struct {                          /* what a source is (the table: easel_mx_src_info) */
    const char *name, *unit;
    float       lo, hi;                   /* its range: -1..1 bipolar, 0..1 unipolar */
} easel_mx_src_info_t;
typedef struct {                          /* what a destination is (easel_mx_dst_info) */
    const char *name, *unit;
    float       scale;                    /* the offset for a sum of 1 (full scale), in unit */
    uint8_t     smooth;                   /* 1: one-pole smoothed (tau EASEL_MX_TAU_SMOOTH) */
    uint8_t     per_sample;               /* 1: read per sample (easel_mx_ramp_add); 0: per tick (or block) */
} easel_mx_dst_info_t;

typedef struct {                          /* one patch cord: plain data, what a preset will store */
    uint8_t src, dst;                     /* the route asked for */
    uint8_t on;                           /* switched on */
    uint8_t used;                         /* the slot holds a connection */
    float   depth;                        /* -1..1 */
} easel_mx_conn_t;

typedef struct {                          /* fields private: the tests read them */
    easel_mx_conn_t c[EASEL_MX_SLOTS];
    uint8_t  cur_src[EASEL_MX_SLOTS], cur_dst[EASEL_MX_SLOTS];   /* the route sounding (differs while it moves) */
    uint8_t  dup[EASEL_MX_SLOTS];         /* a duplicate of a lower slot's pair: adds nothing */
    uint8_t  dying[EASEL_MX_SLOTS];       /* deleted: fading out, then free */
    float    g[EASEL_MX_SLOTS];           /* each connection's gain now, ramping to its target */
    float    src[EASEL_MX_SRC_COUNT];     /* the sources at this tick */
    float    out[EASEL_MX_DST_COUNT];     /* each destination's sum at this tick, clamped, smoothed: -1..1 */
    float    prev[EASEL_MX_DST_COUNT];    /* the same at the previous tick (the per-sample ramps start there) */
    float    acc[EASEL_MX_DST_COUNT];     /* the tick's raw sums (here, not on the stack: no stack protector) */
    float    a_smooth, g_step;            /* the pole's coefficient and the gain's step per tick */
    uint32_t pos;                         /* samples since the last tick, 0..EASEL_MX_TICK - 1 */
    uint32_t ticks;                       /* ticks evaluated, ever */
} easel_mx_t;

void  easel_mx_init(easel_mx_t *m, float sample_rate);           /* empty: every destination 0, not busy */
int   easel_mx_connect(easel_mx_t *m, easel_mx_src_t s, easel_mx_dst_t d, float depth);   /* on; slot, or -1 (full) */
int   easel_mx_set(easel_mx_t *m, uint32_t slot, easel_mx_src_t s, easel_mx_dst_t d, float depth, int on);  /* 0: bad */
void  easel_mx_remove(easel_mx_t *m, uint32_t slot);             /* fades out, then frees the slot */
void  easel_mx_set_source(easel_mx_t *m, easel_mx_src_t s, float v);
void  easel_mx_tick(easel_mx_t *m);                              /* call when easel_mx_until_tick() == EASEL_MX_TICK */
uint32_t easel_mx_until_tick(const easel_mx_t *m);               /* samples left before the next tick, 1..TICK */
void  easel_mx_advance(easel_mx_t *m, uint32_t n);               /* n samples went by (n <= easel_mx_until_tick) */
int   easel_mx_busy(const easel_mx_t *m);                        /* a slot in use, or a destination not yet back at 0 */
float easel_mx_value(const easel_mx_t *m, easel_mx_dst_t d);     /* the offset now, in the destination's unit */
void  easel_mx_ramp_add(const easel_mx_t *m, easel_mx_dst_t d, float *buf, uint32_t n);   /* + the per-sample offset */
float easel_mx_modosc_gain(float hz);                            /* the MODOSC source's fade for its frequency */
const easel_mx_src_info_t *easel_mx_src_info(uint32_t s);        /* NULL past the last */
const easel_mx_dst_info_t *easel_mx_dst_info(uint32_t d);
#endif
