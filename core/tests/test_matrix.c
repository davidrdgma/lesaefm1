/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_matrix: empty by default, polarity and units, sums and saturation, continuity when routes
 * change while sounding, one cord per pair, capacity, smoothing, independence of how the audio is split, loops through
 * the matrix (with the complex oscillator and the pulser), cost. libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_matrix.c core/easel_matrix.c core/easel_cx.c \
 *    core/easel_wave.c core/easel_pulser.c -lm */
#include <string.h>
#include <time.h>
#include "test_util.h"
#include "../easel_matrix.h"
#include "../easel_cx.h"
#include "../easel_pulser.h"

#define FS 44100.0f
#define T EASEL_MX_TICK
static easel_mx_t m;

static void ticks(easel_mx_t *x, int n) { int i; for (i = 0; i < n; i++) { easel_mx_tick(x); easel_mx_advance(x, T); } }
static int settle_ticks(void) { return (int)(2.0f * EASEL_MX_SLEW_S * FS / (float)T) + 2; }   /* a gain from -1 to 1 */

/* ---------------------------------------------------------------------------------------------- empty matrix */
static void t_empty(void)
{
    float buf[T]; int i, d;
    easel_mx_init(&m, FS);
    TU_CHECK(!easel_mx_busy(&m), "empty: not busy");
    for (i = 0; i < EASEL_MX_SRC_COUNT; i++) easel_mx_set_source(&m, (easel_mx_src_t)i, 0.9f);
    ticks(&m, 100);
    for (d = 0; d < EASEL_MX_DST_COUNT; d++) TU_CHECK(easel_mx_value(&m, (easel_mx_dst_t)d) == 0.0f, "empty: dst %d", d);
    for (i = 0; i < (int)T; i++) buf[i] = (float)i * 0.37f;
    easel_mx_ramp_add(&m, EASEL_MX_DST_LPG1, buf, T);
    for (i = 0; i < (int)T; i++) TU_CHECK(buf[i] == (float)i * 0.37f, "empty: a ramp changed the buffer");
    TU_CHECK(!easel_mx_busy(&m), "empty: still not busy");
    TU_CHECK(easel_mx_src_info(EASEL_MX_SRC_COUNT) == 0 && easel_mx_dst_info(EASEL_MX_DST_COUNT) == 0, "info past the end");
}

/* ------------------------------------------------------------------------------------- polarity and units */
static void t_polarity_units(void)
{
    int s;
    easel_mx_init(&m, FS);
    s = easel_mx_connect(&m, EASEL_MX_SRC_ENV, EASEL_MX_DST_PITCH, 1.0f);
    TU_CHECK(s == 0, "first slot");
    easel_mx_set_source(&m, EASEL_MX_SRC_ENV, 0.5f);
    ticks(&m, settle_ticks());
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_PITCH) - 12.0) < 1e-5, "ENV 0.5 x +1 -> +12 st (%g)", easel_mx_value(&m, EASEL_MX_DST_PITCH));
    easel_mx_set(&m, (uint32_t)s, EASEL_MX_SRC_ENV, EASEL_MX_DST_PITCH, -1.0f, 1);
    ticks(&m, settle_ticks());
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_PITCH) + 12.0) < 1e-5, "depth -1 -> -12 st (%g)", easel_mx_value(&m, EASEL_MX_DST_PITCH));
    /* a bipolar source, negative, a positive depth: a negative offset; each destination in its own unit */
    easel_mx_init(&m, FS);
    easel_mx_connect(&m, EASEL_MX_SRC_RND1, EASEL_MX_DST_PM, 0.5f);
    easel_mx_connect(&m, EASEL_MX_SRC_RND1, EASEL_MX_DST_MODFREQ, 0.5f);
    easel_mx_connect(&m, EASEL_MX_SRC_RND1, EASEL_MX_DST_PERIOD, -0.25f);
    easel_mx_set_source(&m, EASEL_MX_SRC_RND1, -1.0f);
    ticks(&m, 200);
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_PM) + 1.0) < 1e-5, "RND -1 x 0.5 -> -1 turn (%g)", easel_mx_value(&m, EASEL_MX_DST_PM));
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_MODFREQ) + 2.0) < 1e-5, "-> -2 octaves");
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_PERIOD) - 1.0) < 1e-5, "-> +1 octave of period");
    /* sources clamped to their range by polarity; NaN -> 0 */
    easel_mx_set_source(&m, EASEL_MX_SRC_ENV, 2.0f);     TU_CHECK(m.src[EASEL_MX_SRC_ENV] == 1.0f, "unipolar > 1");
    easel_mx_set_source(&m, EASEL_MX_SRC_ENV, -0.5f);    TU_CHECK(m.src[EASEL_MX_SRC_ENV] == 0.0f, "unipolar < 0");
    easel_mx_set_source(&m, EASEL_MX_SRC_RND2, -3.0f);   TU_CHECK(m.src[EASEL_MX_SRC_RND2] == -1.0f, "bipolar < -1");
    easel_mx_set_source(&m, EASEL_MX_SRC_MODOSC, NAN);   TU_CHECK(m.src[EASEL_MX_SRC_MODOSC] == 0.0f, "NaN -> 0");
    easel_mx_set_source(&m, EASEL_MX_SRC_SEQ, INFINITY); TU_CHECK(m.src[EASEL_MX_SRC_SEQ] == 1.0f, "inf -> 1");
    easel_mx_set_source(&m, (easel_mx_src_t)99, 1.0f);   /* ignored */
    /* the MODOSC fade */
    TU_CHECK(easel_mx_modosc_gain(0.1f) == 1.0f && easel_mx_modosc_gain(40.0f) == 1.0f && fabs(easel_mx_modosc_gain(60.0f) - 0.5) < 1e-6
             && easel_mx_modosc_gain(80.0f) == 0.0f && easel_mx_modosc_gain(5000.0f) == 0.0f && easel_mx_modosc_gain(NAN) == 0.0f,
             "MODOSC fade 40..80 Hz");
}

/* --------------------------------------------------------------------------------------- sums, saturation */
static void t_sum_saturation(void)
{
    int k;
    easel_mx_init(&m, FS);
    easel_mx_set_source(&m, EASEL_MX_SRC_ENV, 1.0f);
    easel_mx_set_source(&m, EASEL_MX_SRC_SEQ, 1.0f);
    easel_mx_set_source(&m, EASEL_MX_SRC_RND1, 1.0f);
    easel_mx_connect(&m, EASEL_MX_SRC_ENV, EASEL_MX_DST_LPG2, 0.5f);
    easel_mx_connect(&m, EASEL_MX_SRC_SEQ, EASEL_MX_DST_LPG2, 0.3f);
    ticks(&m, settle_ticks());
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_LPG2) - 0.8) < 1e-6, "0.5 + 0.3 = %g", easel_mx_value(&m, EASEL_MX_DST_LPG2));
    k = easel_mx_connect(&m, EASEL_MX_SRC_RND1, EASEL_MX_DST_LPG2, 0.6f);
    ticks(&m, settle_ticks());
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_LPG2) == 1.0f, "1.4 saturates at full scale (%g)", easel_mx_value(&m, EASEL_MX_DST_LPG2));
    easel_mx_set(&m, (uint32_t)k, EASEL_MX_SRC_RND1, EASEL_MX_DST_LPG2, -1.0f, 1);
    easel_mx_set_source(&m, EASEL_MX_SRC_RND1, 1.0f);
    ticks(&m, settle_ticks());
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_LPG2) + 0.2) < 1e-6, "0.8 - 1 = %g", easel_mx_value(&m, EASEL_MX_DST_LPG2));
    easel_mx_set(&m, 0, EASEL_MX_SRC_ENV, EASEL_MX_DST_LPG2, -1.0f, 1);
    easel_mx_set(&m, 1, EASEL_MX_SRC_SEQ, EASEL_MX_DST_LPG2, -1.0f, 1);
    ticks(&m, settle_ticks());
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_LPG2) == -1.0f, "-3 saturates at -full scale");
    /* the other destinations untouched: a route adds only to its own */
    for (k = 0; k < EASEL_MX_DST_COUNT; k++) if (k != EASEL_MX_DST_LPG2) TU_CHECK(easel_mx_value(&m, (easel_mx_dst_t)k) == 0.0f, "dst %d moved", k);
    /* 16 cords at +1 on one destination from a source at 1: still exactly full scale */
    easel_mx_init(&m, FS);
    for (k = 0; k < EASEL_MX_SRC_COUNT; k++) easel_mx_set_source(&m, (easel_mx_src_t)k, 1.0f);
    for (k = 0; k < EASEL_MX_SRC_COUNT; k++) easel_mx_connect(&m, (easel_mx_src_t)k, EASEL_MX_DST_PITCH, 1.0f);
    ticks(&m, settle_ticks());
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_PITCH) == 24.0f, "8 cords: +24 st, not more (%g)", easel_mx_value(&m, EASEL_MX_DST_PITCH));
}

/* ----------------------------------------------------- continuity: create, delete, toggle, re-route, re-depth */
static double worst_step;
static void watch(easel_mx_dst_t d, float *last, double lim, const char *what)
{
    float v = easel_mx_value(&m, d); double s = fabs(v - *last);
    if (s > lim + 1e-6) TU_CHECK(0, "%s: step %g > %g", what, s, lim);
    if (s / lim > worst_step) worst_step = s / lim;
    *last = v;
}
static void t_continuity(void)
{
    int i, s, both = 0; float lp = 0, la = 0, lq = 0;
    double gstep = (double)T / (EASEL_MX_SLEW_S * FS), lim_p = gstep * 24.0;
    easel_mx_init(&m, FS);
    easel_mx_set_source(&m, EASEL_MX_SRC_SEQ, 1.0f);
    s = easel_mx_connect(&m, EASEL_MX_SRC_SEQ, EASEL_MX_DST_PITCH, 1.0f);       /* create */
    for (i = 0; i < 40; i++) { ticks(&m, 1); watch(EASEL_MX_DST_PITCH, &lp, lim_p, "create"); }
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_PITCH) == 24.0f, "created at full depth");
    easel_mx_set(&m, (uint32_t)s, EASEL_MX_SRC_SEQ, EASEL_MX_DST_PITCH, -1.0f, 1);   /* +1 -> -1 */
    for (i = 0; i < 60; i++) { ticks(&m, 1); watch(EASEL_MX_DST_PITCH, &lp, lim_p, "re-depth"); }
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_PITCH) == -24.0f, "re-depth reached");
    easel_mx_set(&m, (uint32_t)s, EASEL_MX_SRC_SEQ, EASEL_MX_DST_PITCH, -1.0f, 0);   /* off, on */
    for (i = 0; i < 40; i++) { ticks(&m, 1); watch(EASEL_MX_DST_PITCH, &lp, lim_p, "off"); }
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_PITCH) == 0.0f && m.c[s].used, "off: 0, the slot kept");
    easel_mx_set(&m, (uint32_t)s, EASEL_MX_SRC_SEQ, EASEL_MX_DST_PITCH, -1.0f, 1);
    for (i = 0; i < 40; i++) { ticks(&m, 1); watch(EASEL_MX_DST_PITCH, &lp, lim_p, "on"); }
    /* re-route while sounding: PITCH -> AM. The old route fades out first, then the new one in; never both at once */
    easel_mx_set(&m, (uint32_t)s, EASEL_MX_SRC_SEQ, EASEL_MX_DST_AM, 1.0f, 1);
    for (i = 0; i < 80; i++) {
        ticks(&m, 1); watch(EASEL_MX_DST_PITCH, &lp, lim_p, "re-route (old)"); watch(EASEL_MX_DST_AM, &la, gstep, "re-route (new)");
        if (easel_mx_value(&m, EASEL_MX_DST_PITCH) != 0.0f && easel_mx_value(&m, EASEL_MX_DST_AM) != 0.0f) both++;
    }
    TU_CHECK(both == 0, "re-route: old and new sounded together %d ticks", both);
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_PITCH) == 0.0f && fabs(easel_mx_value(&m, EASEL_MX_DST_AM) - 1.0) < 1e-4, "re-routed");
    /* delete: fades out, then the slot is free; the matrix comes back to rest (not busy, every value exactly 0) */
    easel_mx_remove(&m, (uint32_t)s);
    TU_CHECK(m.c[s].used, "still fading");
    for (i = 0; i < 400; i++) { ticks(&m, 1); watch(EASEL_MX_DST_AM, &la, gstep, "delete"); }
    TU_CHECK(!m.c[s].used && !easel_mx_busy(&m), "deleted: free, at rest");
    for (i = 0; i < EASEL_MX_DST_COUNT; i++) TU_CHECK(m.out[i] == 0.0f && m.prev[i] == 0.0f, "rest is exact 0 (%d)", i);
    /* a stepped source on an unsmoothed destination keeps its steps (the 208's stepped voltages); on a smoothed one it
     * is a one-pole glide: no step larger than a_smooth of the jump */
    easel_mx_init(&m, FS);
    easel_mx_set_source(&m, EASEL_MX_SRC_RND1, 0.0f);
    easel_mx_connect(&m, EASEL_MX_SRC_RND1, EASEL_MX_DST_PITCH, 1.0f);
    easel_mx_connect(&m, EASEL_MX_SRC_RND1, EASEL_MX_DST_TIMBRE, 1.0f);
    ticks(&m, settle_ticks());
    lq = easel_mx_value(&m, EASEL_MX_DST_TIMBRE);
    easel_mx_set_source(&m, EASEL_MX_SRC_RND1, 1.0f);
    ticks(&m, 1);
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_PITCH) == 24.0f, "PITCH: the step stays a step");
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_TIMBRE) - lq - m.a_smooth) < 1e-6, "TIMBRE: one pole (%g)", easel_mx_value(&m, EASEL_MX_DST_TIMBRE));
    ticks(&m, (int)(5.0f * EASEL_MX_TAU_SMOOTH * FS / (float)T) + 1);
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_TIMBRE) - 1.0) < 0.01, "TIMBRE within 1 %% after 5 tau");
    printf("matrix continuity: create, re-depth +1 -> -1, off / on, re-route, delete: worst step / allowed %.4f\n", worst_step);
}

/* ------------------------------------------------------------------------------ one cord per pair, capacity */
static void t_pairs_capacity(void)
{
    int a, b, k, n = 0; float v1, vmin = 9, vmax = -9;
    easel_mx_init(&m, FS);
    a = easel_mx_connect(&m, EASEL_MX_SRC_ENV, EASEL_MX_DST_TIMBRE, 0.4f);
    b = easel_mx_connect(&m, EASEL_MX_SRC_ENV, EASEL_MX_DST_TIMBRE, 0.7f);
    TU_CHECK(a == b && m.c[a].depth == 0.7f, "the same pair: the same slot, new depth (%d %d)", a, b);
    easel_mx_set_source(&m, EASEL_MX_SRC_ENV, 1.0f);
    ticks(&m, 200);
    v1 = easel_mx_value(&m, EASEL_MX_DST_TIMBRE);
    TU_CHECK(easel_mx_set(&m, 5, EASEL_MX_SRC_ENV, EASEL_MX_DST_TIMBRE, 1.0f, 1) && m.dup[5] && !m.dup[a], "slot 5: a duplicate");
    ticks(&m, 200);
    TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_TIMBRE) == v1, "a duplicate adds nothing (%g, %g)", easel_mx_value(&m, EASEL_MX_DST_TIMBRE), v1);
    /* the first is deleted: the duplicate takes over, crossfading (never above the larger depth, never below the smaller) */
    easel_mx_remove(&m, (uint32_t)a);
    TU_CHECK(!m.dup[5], "slot 5 takes over");
    for (k = 0; k < 200; k++) {
        float v; ticks(&m, 1); v = easel_mx_value(&m, EASEL_MX_DST_TIMBRE);
        if (v < vmin) vmin = v;
        if (v > vmax) vmax = v;
    }
    TU_CHECK(vmin >= 0.7f - 1e-5f && vmax <= 1.0f + 1e-6f && fabs(easel_mx_value(&m, EASEL_MX_DST_TIMBRE) - 1.0) < 1e-4,
             "takeover from 0.7 to 1.0 within [%g, %g]", vmin, vmax);
    /* capacity: 16 different pairs, then full */
    easel_mx_init(&m, FS);
    for (k = 0; k < 16; k++) n += easel_mx_connect(&m, (easel_mx_src_t)(k % EASEL_MX_SRC_COUNT), (easel_mx_dst_t)(k / EASEL_MX_SRC_COUNT), 0.1f) == k;
    TU_CHECK(n == 16, "16 slots (%d)", n);
    TU_CHECK(easel_mx_connect(&m, EASEL_MX_SRC_SEQ, EASEL_MX_DST_PERIOD, 0.5f) == -1, "the 17th: full");
    TU_CHECK(easel_mx_connect(&m, EASEL_MX_SRC_ENV, EASEL_MX_DST_PITCH, 0.5f) == 1, "an existing pair still edits");
    easel_mx_remove(&m, 3);
    TU_CHECK(easel_mx_connect(&m, EASEL_MX_SRC_SEQ, EASEL_MX_DST_PERIOD, 0.5f) == -1, "a fading slot is not free yet");
    ticks(&m, 100);
    TU_CHECK(easel_mx_connect(&m, EASEL_MX_SRC_SEQ, EASEL_MX_DST_PERIOD, 0.5f) == 3, "free once faded");
    /* bad arguments */
    TU_CHECK(!easel_mx_set(&m, 16, EASEL_MX_SRC_ENV, EASEL_MX_DST_AM, 1, 1), "slot 16");
    TU_CHECK(!easel_mx_set(&m, 0, EASEL_MX_SRC_COUNT, EASEL_MX_DST_AM, 1, 1), "src past the last");
    TU_CHECK(!easel_mx_set(&m, 0, EASEL_MX_SRC_ENV, (easel_mx_dst_t)-1, 1, 1), "dst -1");
    TU_CHECK(easel_mx_connect(&m, EASEL_MX_SRC_ENV, (easel_mx_dst_t)8, 1) == -1, "connect dst 8");
    easel_mx_set(&m, 0, EASEL_MX_SRC_MODOSC, EASEL_MX_DST_PITCH, NAN, 1); TU_CHECK(m.c[0].depth == 0.0f, "NaN depth -> 0");
    easel_mx_set(&m, 0, EASEL_MX_SRC_MODOSC, EASEL_MX_DST_PITCH, 7.0f, 1); TU_CHECK(m.c[0].depth == 1.0f, "depth 7 -> 1");
    easel_mx_remove(&m, 99);              /* ignored */
}

/* ------------------------------------------ independence of how the audio is split (ticks on an absolute grid) */
#define LEN (44100 * 2)
/* the same sources at the same ticks, the audio split in pieces of 256 or of 1..300 at random (never across a tick):
 * the per-sample offset and the per-tick values must be identical */
static void t_blocks(void)
{
    int i; double jump = 0;
    {
        static float pa[LEN], pb[LEN], ta[LEN], tb[LEN]; uint32_t seed;
        for (seed = 0; seed < 4; seed++) {
            uint32_t i2 = 0, k = 0; float *o = seed ? pb : pa, *tv = seed ? tb : ta;
            easel_mx_init(&m, FS);
            easel_mx_connect(&m, EASEL_MX_SRC_RND1, EASEL_MX_DST_LPG1, 0.8f);
            easel_mx_connect(&m, EASEL_MX_SRC_PULSER, EASEL_MX_DST_LPG1, -0.5f);
            easel_mx_connect(&m, EASEL_MX_SRC_SEQ, EASEL_MX_DST_TIMBRE, 1.0f);
            tu_rng_state = 1000u + seed;
            memset(o, 0, sizeof pa);
            while (i2 < LEN) {
                uint32_t n = seed ? 1u + tu_rand() % 300u : 256u, room = easel_mx_until_tick(&m), j;
                if (n > room) n = room;                  /* a piece never crosses a tick */
                if (n > LEN - i2) n = LEN - i2;
                if (room == T) {                         /* at a tick: the sources, from the absolute tick number */
                    easel_mx_set_source(&m, EASEL_MX_SRC_RND1, (float)sin(k * 0.11));
                    easel_mx_set_source(&m, EASEL_MX_SRC_PULSER, (float)((k % 40) / 40.0));
                    easel_mx_set_source(&m, EASEL_MX_SRC_SEQ, (float)((k / 50) % 5) * 0.25f);
                    easel_mx_tick(&m); k++;
                }
                easel_mx_ramp_add(&m, EASEL_MX_DST_LPG1, o + i2, n);
                for (j = 0; j < n; j++) tv[i2 + j] = easel_mx_value(&m, EASEL_MX_DST_TIMBRE);   /* a per-tick reader */
                easel_mx_advance(&m, n);
                i2 += n;
            }
            if (seed) {
                TU_CHECK(!memcmp(pa, pb, sizeof pa), "pieces of 1..300 (seed %u): the per-sample ramp differs", (unsigned)seed);
                TU_CHECK(!memcmp(ta, tb, sizeof ta), "pieces of 1..300 (seed %u): the per-tick value differs", (unsigned)seed);
            }
        }
        for (i = 1; i < LEN; i++) { double d = fabs(pa[i] - pa[i - 1]); if (d > jump) jump = d; }
        printf("matrix: per-sample LPG offset identical for pieces of 256 and of 1..300 at random (3 splits); largest step "
               "between samples %.4f (a source jump of 1.3 spread over %u samples)\n", jump, (unsigned)T);
        TU_CHECK(jump < 1.31 / T + 1e-4, "the ramp steps %g", jump);
    }
}

/* ------------------------------------------------------------------------------ loops through the matrix */
static void t_loops(void)
{
    /* the complex oscillator's modulator (free, 3 Hz) drives its own frequency (+-4 oct at depth 1) and its PM index:
     * the source is the modulator's last sample before the tick, the destination acts after it. Bounded, finite,
     * deterministic; and a source set after the tick changes nothing until the next one (the explicit delay) */
    static easel_cx_t c; easel_cx_params_t p; static float o[T], mo[T], run1[4000], run2[4000];
    int r, k; float lo = 1e9f, hi = 0; double mx_abs = 0;
    for (r = 0; r < 2; r++) {
        float *rec = r ? run2 : run1;
        easel_cx_init(&c, FS); easel_cx_params_default(&p);
        p.pitch_hz = 220.0f; p.mod_track = 0; p.mod_hz = 3.0f; p.fm_index = 0.3f;
        easel_mx_init(&m, FS);
        easel_mx_connect(&m, EASEL_MX_SRC_MODOSC, EASEL_MX_DST_MODFREQ, 1.0f);
        easel_mx_connect(&m, EASEL_MX_SRC_MODOSC, EASEL_MX_DST_PM, 1.0f);
        for (k = 0; k < 4000; k++) {
            float hz, v;
            easel_mx_set_source(&m, EASEL_MX_SRC_MODOSC, easel_cx_mod_last(&c) * easel_mx_modosc_gain(easel_cx_mod_hz(&c)));
            easel_mx_tick(&m);
            v = easel_mx_value(&m, EASEL_MX_DST_MODFREQ);
            easel_mx_set_source(&m, EASEL_MX_SRC_MODOSC, 1.0f);              /* too late for this tick */
            TU_CHECK(easel_mx_value(&m, EASEL_MX_DST_MODFREQ) == v, "a source set after the tick acted at once");
            p.mod_hz = 3.0f * easel_exp2f(v);
            p.fm_index = easel_clampf(0.3f + easel_mx_value(&m, EASEL_MX_DST_PM), 0.0f, 4.0f);
            easel_cx_set(&c, &p);
            easel_cx_render_mod(&c, o, mo, T);
            easel_mx_advance(&m, T);
            hz = easel_cx_mod_hz(&c);
            if (hz < lo) lo = hz;
            if (hz > hi) hi = hz;
            rec[k] = o[T - 1];
            { int j;for (j = 0; j < (int)T; j++) { TU_CHECK(isfinite(o[j]) && fabs(o[j]) <= 1.0f, "loop out %g", o[j]); if (fabs(o[j]) > mx_abs) mx_abs = fabs(o[j]); } }
        }
    }
    TU_CHECK(!memcmp(run1, run2, sizeof run1), "the loop is deterministic");
    printf("matrix loop MODOSC -> its own frequency and PM (one tick of delay): frequency within %.3f..%.3f Hz "
           "(bounds %.3f..%.0f), output peak %.3f, two runs identical\n", lo, hi, 3.0 / 16, 3.0 * 16, mx_abs);
    TU_CHECK(lo >= 3.0f / 16.0f - 1e-3f && hi <= 48.0f + 1e-2f, "loop frequency out of bounds");
    /* the pulser's ramp sets its own period (applied block by block: the next block): it keeps firing, within the
     * period's bounds */
    {
        easel_pulser_t pu; easel_events_t ev; static float cv[256]; uint32_t fires = 0; int b, j; float per_lo = 1e9f, per_hi = 0;
        easel_pulser_init(&pu, FS);
        easel_mx_init(&m, FS);
        easel_mx_connect(&m, EASEL_MX_SRC_PULSER, EASEL_MX_DST_PERIOD, 1.0f);
        for (b = 0; b < 44100 * 10 / 256; b++) {
            float per = 0.1f * easel_exp2f(easel_mx_value(&m, EASEL_MX_DST_PERIOD));   /* from the last tick: the block before */
            if (per < per_lo) per_lo = per;
            if (per > per_hi) per_hi = per;
            easel_pulser_set(&pu, EASEL_PULSER_CYCLE, per);
            ev.n = 0; ev.dropped = 0;
            easel_pulser_run(&pu, cv, 256, &ev);
            fires += ev.n;
            for (j = 0; j < 256; j += (int)T) { easel_mx_set_source(&m, EASEL_MX_SRC_PULSER, cv[j]); easel_mx_tick(&m); easel_mx_advance(&m, T); }
        }
        printf("matrix loop PULSER -> its own period: %u firings in 10 s, period %.3f..%.3f s\n", (unsigned)fires, per_lo, per_hi);
        TU_CHECK(fires > 5 && fires < 101 && per_lo >= 0.1f - 1e-6f && per_hi <= 1.6f + 1e-4f, "pulser loop");
    }
}

/* ------------------------------------------------------------------------------------------------ cost */
static void t_cost(void)
{
    clock_t t0; int i; double t; volatile float sink = 0;
    easel_mx_init(&m, FS);
    for (i = 0; i < 16; i++) easel_mx_connect(&m, (easel_mx_src_t)(i % EASEL_MX_SRC_COUNT), (easel_mx_dst_t)(i / 2), 0.3f);
    t0 = clock();
    for (i = 0; i < 2000000; i++) {
        easel_mx_set_source(&m, EASEL_MX_SRC_RND1, (float)(i & 255) * (1.0f / 256.0f));
        easel_mx_tick(&m);
        sink += easel_mx_value(&m, EASEL_MX_DST_TIMBRE);
    }
    t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    printf("matrix cost on this host, 16 cords: %.1f ns per tick = %.2f ns per sample (tick %u samples)\n",
           t * 1e9 / 2e6, t * 1e9 / 2e6 / T, (unsigned)T);
    printf("sizeof: matrix %u bytes\n", (unsigned)sizeof(easel_mx_t));
    (void)sink;
    /* what the app pays while the matrix is busy: the oscillator (PM + fold) set and rendered in pieces of a tick
     * instead of whole 256-sample blocks */
    {
        static easel_cx_t c; easel_cx_params_t p; static float o[256], mo[256]; int b, j; double t256, t32;
        easel_cx_init(&c, FS); easel_cx_params_default(&p); p.pitch_hz = 220.0f; p.fm_index = 0.5f; p.fold = 0.3f;
        t0 = clock();
        for (b = 0; b < 40000; b++) { p.fold = 0.3f + 0.1f * (float)(b & 1); easel_cx_set(&c, &p); easel_cx_render_mod(&c, o, mo, 256); }
        t256 = (double)(clock() - t0) / CLOCKS_PER_SEC;
        t0 = clock();
        for (b = 0; b < 40000; b++)
            for (j = 0; j < 256; j += (int)T) { p.fold = 0.3f + 0.1f * (float)((j >> 5) & 1); easel_cx_set(&c, &p); easel_cx_render_mod(&c, o + j, mo + j, T); }
        t32 = (double)(clock() - t0) / CLOCKS_PER_SEC;
        printf("matrix busy, the oscillator in pieces of %u: %.1f ns/sample vs %.1f in blocks of 256 (+%.0f %%)\n",
               (unsigned)T, t32 * 1e9 / (40000.0 * 256), t256 * 1e9 / (40000.0 * 256), 100.0 * (t32 - t256) / t256);
    }
}

int main(void)
{
    t_empty();
    t_polarity_units();
    t_sum_saturation();
    t_continuity();
    t_pairs_capacity();
    t_blocks();
    t_loops();
    t_cost();
    if (tu_fail) { printf("matrix test FAILED\n"); return 1; }
    printf("matrix test ok\n");
    return 0;
}
