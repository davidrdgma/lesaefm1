/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_env: the 208's modes, retrigger, short and held gates, strikes from the pulser and the
 * sequencer, continuous changes, slow and fast times, block-size independence, the time curve, and the envelope into
 * both low pass gates. libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_env.c core/easel_env.c core/easel_vactrol.c \
 *    core/easel_lpg.c core/easel_pulser.c core/easel_seq.c -lm */
#include <string.h>
#include "test_util.h"
#include "../easel_env.h"
#include "../easel_vactrol.h"
#include "../easel_lpg.h"
#include "../easel_pulser.h"
#include "../easel_seq.h"

#define FS 44100.0f
#define BLK 256u
#define LEN (44100 * 8)
static float o[LEN], o2[LEN];

/* n samples in blocks of BLK (the last one short), the gate and the trigger as given for the first block only */
static void run(easel_env_t *e, float *out, int n, int gate, int trig)
{
    int i;
    easel_env_gate(e, gate, trig);
    for (i = 0; i < n; i += (int)BLK)
        easel_env_run(e, out + i, (uint32_t)(n - i < (int)BLK ? n - i : (int)BLK));
}
static int first_ge(const float *a, int from, int n, float v) { int i; for (i = from; i < n; i++) if (a[i] >= v) return i; return -1; }
static int first_lt(const float *a, int from, int n, float v) { int i; for (i = from; i < n; i++) if (a[i] < v) return i; return -1; }
static int first_le(const float *a, int from, int n, float v) { int i; for (i = from; i < n; i++) if (a[i] <= v) return i; return -1; }
static double max_step(const float *a, int from, int n) { int i; double m = 0; for (i = from + 1; i < n; i++) { double s = fabs(a[i] - a[i - 1]); if (s > m) m = s; } return m; }

/* ------------------------------------------------------------------------------------------------ the modes */
static void t_modes(void)
{
    easel_env_t e; int a1, d0, z;
    /* SUSTAINED (the default): a held gate holds the top after the sustain time, the release starts the decay */
    easel_env_init(&e, FS);
    TU_CHECK(e.mode == EASEL_ENV_SUSTAINED, "SUSTAINED by default");
    easel_env_set(&e, 0.010f, 0.050f, 0.100f);
    run(&e, o, 44100, 1, 1);
    TU_CHECK(o[44099] == 1.0f && e.stage == EASEL_ENV_SUSTAIN, "SUSTAINED: held at 1 while the gate is high");
    run(&e, o, 8820, 0, 0);
    d0 = first_lt(o, 0, 8820, 1.0f); z = first_le(o, 0, 8820, 0.0f);
    TU_CHECK(d0 == 0 && z >= 4408 && z <= 4410, "SUSTAINED: the release decays at once (%d) in 100 ms (%d)", d0, z);
    /* TRANSIENT: the same held gate gives attack, sustain time, decay, and silence */
    easel_env_init(&e, FS);
    easel_env_set_mode(&e, EASEL_ENV_TRANSIENT);
    easel_env_set(&e, 0.010f, 0.050f, 0.100f);
    run(&e, o, 44100, 1, 1);
    a1 = first_ge(o, 0, 44100, 1.0f); d0 = first_lt(o, a1, 44100, 1.0f); z = first_le(o, d0, 44100, 0.0f);
    printf("env TRANSIENT, gate held 1 s: top at %d (441), held %d (2205), silent %d later (4410)\n", a1 + 1, d0 - a1 - 1, z - d0 + 1);
    TU_CHECK(a1 + 1 == 441 && d0 - a1 - 1 == 2205 && z - d0 + 1 >= 4409 && z - d0 + 1 <= 4411, "TRANSIENT A S D");
    TU_CHECK(o[44099] == 0.0f && e.stage == EASEL_ENV_IDLE, "TRANSIENT ends with the gate still high");
    /* the gate going low in TRANSIENT changes nothing; a rising gate is a strike */
    run(&e, o, 1000, 0, 0); TU_CHECK(o[999] == 0.0f, "idle");
    run(&e, o, 1000, 1, 0); TU_CHECK(o[999] == 1.0f, "a rising gate strikes TRANSIENT too");
    /* the two modes give the same envelope for a tap shorter than the attack (an attack always completes) */
    {
        int m;
        for (m = 0; m < 2; m++) {
            easel_env_init(&e, FS); easel_env_set_mode(&e, (easel_env_mode_t)m); easel_env_set(&e, 0.020f, 0.0f, 0.200f);
            run(&e, m ? o2 : o, 256, 1, 1);
            run(&e, (m ? o2 : o) + 256, 44100 - 256, 0, 0);
        }
        TU_CHECK(!memcmp(o, o2, 44100 * sizeof o[0]), "a 6 ms tap: SUSTAINED = TRANSIENT");
        a1 = first_ge(o, 0, 44100, 1.0f); z = first_le(o, a1, 44100, 0.0f);
        TU_CHECK(a1 + 1 == 882 && z - a1 >= 8819 && z - a1 <= 8821, "the tap's whole A + D (%d, %d)", a1 + 1, z - a1);
    }
    easel_env_set_mode(&e, (easel_env_mode_t)7); TU_CHECK(e.mode == EASEL_ENV_SUSTAINED, "bad mode -> SUSTAINED");
    easel_env_set_mode(&e, (easel_env_mode_t)-1); TU_CHECK(e.mode == EASEL_ENV_SUSTAINED, "bad mode -> SUSTAINED");
}

/* --------------------------------------------------------------------------------------- retrigger and gates */
static void t_retrigger(void)
{
    easel_env_t e; int i; float before; double ra = 1.0 / 441.0;
    easel_env_init(&e, FS); easel_env_set(&e, 0.010f, 0.020f, 0.100f);
    /* during the attack: it goes on at the same slope (no restart from 0, no step) */
    run(&e, o, 200, 1, 1);
    run(&e, o + 200, 400, 1, 1);
    TU_CHECK(fabs(o[200] - o[199] - ra) < 1e-6 && first_ge(o, 0, 600, 1.0f) == 440, "a strike in the attack: same course");
    /* during the sustain: the sustain time starts again (882 samples from the strike) */
    run(&e, o, 500, 0, 0);                                     /* at the top since 440: held 500 of 882 */
    run(&e, o, 2000, 0, 1);                                    /* struck again, gate low */
    i = first_lt(o, 0, 2000, 1.0f);
    TU_CHECK(i == 883, "a strike in the sustain restarts its time: decays at %d (883)", i);
    /* during the decay: from the level now, up again at the attack's slope */
    easel_env_init(&e, FS); easel_env_set(&e, 0.010f, 0.0f, 0.100f);
    run(&e, o, 441 + 2205, 1, 1); run(&e, o, 2205, 0, 0);     /* half way down */
    before = o[2204];
    run(&e, o, 1000, 0, 1);
    TU_CHECK(fabs(before - 0.5f) < 1e-3 && fabs(o[0] - (before + ra)) < 1e-6, "from %g, got %g", before, o[0]);
    TU_CHECK(first_ge(o, 0, 1000, 1.0f) == (int)ceil((1.0 - before) / ra) - 1, "back at the top in the remaining time");
    /* several strikes in one block (the pulser at 1 ms), each at its sample: never a step beyond the attack's */
    easel_env_init(&e, FS); easel_env_set(&e, 0.0005f, 0.0f, 0.005f);
    for (i = 0; i < 2048; i += 44) { easel_env_gate(&e, 0, 1); easel_env_run(&e, o + i, 44); }
    TU_CHECK(max_step(o, 0, 2024) <= 1.0 / 22.05 + 1e-6, "fast strikes: step %g", max_step(o, 0, 2024));
    TU_CHECK(o[22] == 1.0f && o[43] < 1.0f && o[44] > o[43], "each strike rises from the decay's level");
    /* a gate shorter than one sample of the block (a note on and off between two blocks) still strikes */
    easel_env_init(&e, FS); easel_env_set(&e, 0.001f, 0.0f, 0.050f);
    run(&e, o, 4410, 0, 1);
    TU_CHECK(first_ge(o, 0, 4410, 1.0f) == 44 && o[4409] == 0.0f, "trigger with the gate already low: whole A + D");
    /* a legato note (trigger, gate stays high) in SUSTAINED from the top: stays at 1, no dip */
    easel_env_init(&e, FS); easel_env_set(&e, 0.005f, 0.0f, 0.050f);
    run(&e, o, 1000, 1, 1); run(&e, o, 1000, 1, 1);
    for (i = 0; i < 1000; i++) TU_CHECK(o[i] == 1.0f, "legato from the top dips at %d", i);
}

/* --------------------------------------------------------------- strikes from the pulser and the sequencer */
/* the app's way: the block cut at each event, the envelope struck there */
static void run_events(easel_env_t *e, const easel_events_t *ev, int gate, float *out, uint32_t n)
{
    uint32_t a, b;
    for (a = 0; a < n; a = b) {
        b = easel_ev_next(ev, a, n);
        easel_env_gate(e, gate, easel_ev_at(ev, a));
        easel_env_run(e, out + a, b - a);
    }
}

static void t_pulser_seq(void)
{
    easel_env_t e; easel_pulser_t p; easel_seq_t s; easel_events_t ev, sev; int i, k, m, peaks, at_top_late = 0;
    static uint32_t fire[512], top[512]; int nf = 0, nt = 0;
    /* the pulser in CYCLE every 100 ms strikes a TRANSIENT envelope (1 ms, 20 ms, 30 ms) while the drone holds the gate:
     * one whole envelope per firing, its top 44 samples after the firing; in SUSTAINED the gate keeps it at 1 */
    for (m = 0; m < 2; m++) {
        easel_env_init(&e, FS); easel_env_set_mode(&e, m ? EASEL_ENV_SUSTAINED : EASEL_ENV_TRANSIENT);
        easel_env_set(&e, 0.001f, 0.020f, 0.030f);
        easel_pulser_init(&p, FS); easel_pulser_set(&p, EASEL_PULSER_CYCLE, 0.100f);
        nf = nt = 0;
        for (i = 0; i < 44100 * 2; i += (int)BLK) {
            ev.n = 0; ev.dropped = 0;
            easel_pulser_run(&p, 0, BLK, &ev);
            for (k = 0; k < ev.n; k++) if (i + ev.pos[k] < 44100 * 2 - 100) fire[nf++] = (uint32_t)i + ev.pos[k];
            run_events(&e, &ev, 1, o + i, BLK);
        }
        for (i = 1; i < 44100 * 2; i++) if (o[i] == 1.0f && o[i - 1] < 1.0f) top[nt++] = (uint32_t)i;
        if (m == 0) {
            peaks = 0;
            for (k = 0; k < nf && k < nt; k++) peaks += top[k] == fire[k] + 44u;   /* 44.1 samples: the 45th sample */
            for (k = 1; k < nf; k++) TU_CHECK(o[fire[k] - 1] == 0.0f, "TRANSIENT: back to 0 before firing %d", k);
            printf("env TRANSIENT struck by the pulser (100 ms): %d firings, %d tops 44 samples after them\n", nf, peaks);
            TU_CHECK(nf == 20 && nt == 20 && peaks == 20, "one envelope per firing (%d %d %d)", nf, nt, peaks);
        } else {
            for (i = 44; i < 44100 * 2; i++) at_top_late += o[i] == 1.0f;
            TU_CHECK(at_top_late == 44100 * 2 - 44, "SUSTAINED with the gate held stays at the top");
        }
    }
    /* the sequencer's pulses (stages 1 and 3 on, length 4) advanced by the pulser every 50 ms strike the envelope
     * (gate low): envelopes at the stages with a pulse only */
    easel_env_init(&e, FS); easel_env_set_mode(&e, EASEL_ENV_TRANSIENT); easel_env_set(&e, 0.001f, 0.0f, 0.010f);
    easel_pulser_init(&p, FS); easel_pulser_set(&p, EASEL_PULSER_CYCLE, 0.050f);
    easel_seq_init(&s); easel_seq_set_length(&s, 4);
    for (k = 0; k < 5; k++) easel_seq_set_stage(&s, (uint32_t)k, 0.0f, k == 0 || k == 2);
    nt = 0;
    for (i = 0; i < 44100; i += (int)BLK) {
        uint32_t n = (uint32_t)(44100 - i < (int)BLK ? 44100 - i : (int)BLK);
        ev.n = 0; ev.dropped = 0; sev.n = 0; sev.dropped = 0;
        easel_pulser_run(&p, 0, n, &ev);
        easel_seq_run(&s, &ev, 0, n, &sev);
        run_events(&e, &sev, 0, o + i, n);
    }
    for (i = 1; i < 44100; i++) if (o[i] == 1.0f && o[i - 1] < 1.0f) nt++;
    printf("env struck by the sequencer's pulses (2 of 4 stages, 50 ms): %d envelopes in 1 s (10)\n", nt);
    TU_CHECK(nt == 10 && s.pulses == 10, "sequencer pulses: %d envelopes, %u pulses", nt, (unsigned)s.pulses);
}

/* ------------------------------------------------------------------------- continuous changes while running */
static void t_changes(void)
{
    easel_env_t e; int i, j, d0; double worst = 0;
    /* a shorter sustain than already held: the decay starts at once; a longer one: it goes on */
    easel_env_init(&e, FS); easel_env_set_mode(&e, EASEL_ENV_TRANSIENT); easel_env_set(&e, 0.001f, 1.0f, 0.100f);
    run(&e, o, 44 + 4410, 1, 1);                               /* 100 ms of the 1 s sustain */
    easel_env_set(&e, 0.001f, 0.050f, 0.100f);
    run(&e, o, 100, 1, 0);
    TU_CHECK(o[0] < 1.0f && o[0] > 0.99f, "sustain shortened below the time held: decays now (%g)", o[0]);
    easel_env_init(&e, FS); easel_env_set_mode(&e, EASEL_ENV_TRANSIENT); easel_env_set(&e, 0.001f, 0.100f, 0.100f);
    run(&e, o, 44 + 2205, 0, 1);                               /* half the 100 ms sustain */
    easel_env_set(&e, 0.001f, 0.200f, 0.100f);
    run(&e, o, 10000, 0, 0);
    d0 = first_lt(o, 0, 10000, 1.0f);
    TU_CHECK(d0 == 8820 - (44 + 2205 - 45), "sustain lengthened: held to 200 ms in all (%d)", d0);
    /* SUSTAINED -> TRANSIENT with the gate held, past the sustain time: the decay starts; and back: the top holds */
    easel_env_init(&e, FS); easel_env_set(&e, 0.001f, 0.0f, 0.100f);
    run(&e, o, 1000, 1, 1);
    easel_env_set_mode(&e, EASEL_ENV_TRANSIENT); run(&e, o, 1000, 1, 0);
    TU_CHECK(o[0] < 1.0f && fabs(o[999] - (1.0 - 1000.0 / 4410.0)) < 1e-4, "-> TRANSIENT: decays (%g)", o[999]);
    easel_env_set_mode(&e, EASEL_ENV_SUSTAINED); run(&e, o, 1000, 1, 1);
    TU_CHECK(o[999] == 1.0f, "a strike, SUSTAINED again: holds");
    /* fuzz: times, modes, gates and triggers changed at random every 1..300 samples. Never out of 0..1, never a step
     * larger than the steepest rate in force on either side of the change; attack rises, decay falls */
    easel_env_init(&e, FS);
    {
        uint32_t pos = 0; float prev = 0.0f; double ra_old = 1, rd_old = 1;
        for (i = 0; i < 40000; i++) {
            uint32_t n = 1u + tu_rand() % 300u;
            double lim;
            if (tu_rand() % 4 == 0)
                easel_env_set(&e, (float)(0.0005 * pow(120000.0, tu_rand01())), (float)(tu_rand01() * 0.3),
                              (float)(0.001 * pow(60000.0, tu_rand01())));
            if (tu_rand() % 9 == 0) easel_env_set_mode(&e, (easel_env_mode_t)(tu_rand() % 2));
            easel_env_gate(&e, tu_rand() % 3 != 0, tu_rand() % 7 == 0);
            lim = (ra_old > rd_old ? ra_old : rd_old);
            ra_old = (double)e.ra / 2147483648.0; rd_old = (double)e.rd / 2147483648.0;
            if (ra_old > lim) lim = ra_old;
            if (rd_old > lim) lim = rd_old;
            easel_env_run(&e, o, n);
            for (j = 0; j < (int)n; j++) {
                double s = fabs(o[j] - prev);
                TU_CHECK(o[j] >= 0.0f && o[j] <= 1.0f, "out of range %g", o[j]);
                if (s > lim * (1 + 1e-6) + 1e-7) { TU_CHECK(0, "step %g > %g at %u", s, lim, (unsigned)(pos + j)); }
                if (s / lim > worst) worst = s / lim;
                prev = o[j];
                lim = (ra_old > rd_old ? ra_old : rd_old);     /* inside the block: the rates now */
            }
            pos += n;
        }
        printf("env fuzz: 40000 random changes, worst step / steepest rate in force %.4f (1 + the float output's rounding)\n", worst);
    }
    /* nonsense times: clamped, finite */
    easel_env_init(&e, FS); easel_env_set(&e, NAN, -1.0f, INFINITY); run(&e, o, 1024, 1, 1);
    for (i = 0; i < 1024; i++) TU_CHECK(o[i] >= 0.0f && o[i] <= 1.0f, "nonsense times: %g", o[i]);
    TU_CHECK(first_ge(o, 0, 1024, 1.0f) == 22, "NaN attack -> 0.5 ms (%d)", first_ge(o, 0, 1024, 1.0f));
    easel_env_set(&e, INFINITY, NAN, NAN); TU_CHECK(e.sus_n == 0u, "NaN sustain -> 0");
}

/* --------------------------------------------------------------------------- times: fast, slow, exact */
static void t_times(void)
{
    static const float FSS[] = {44100.0f, 48000.0f, 192000.0f}, T[] = {0.0005f, 0.001f, 0.1f, 10.0f, 30.0f, 60.0f};
    easel_env_t e; int f, t; double worst = 0;
    for (f = 0; f < 3; f++)
        for (t = 0; t < 6; t++) {
            /* count the samples of the attack and of the decay without storing them */
            uint32_t na = 0, nd = 0, i; float x[64]; double want = (double)T[t] * FSS[f], err;
            easel_env_init(&e, FSS[f]); easel_env_set(&e, T[t], 0.0f, T[t] < 0.001f ? 0.001f : T[t]);
            easel_env_gate(&e, 0, 1);
            while (e.stage == EASEL_ENV_ATTACK) { easel_env_run(&e, x, 1); na++; }
            while (e.stage != EASEL_ENV_IDLE) { easel_env_run(&e, x, 64); for (i = 0; i < 64; i++) nd += x[i] < 1.0f && x[i] > 0.0f; }
            nd++;                                              /* the sample that reaches 0 */
            err = fabs(na - want) / want;
            if (want >= 1000 && err > worst) worst = err;
            TU_CHECK(fabs(na - want) <= 1.0 || err < 0.003, "attack %g s at %g Hz: %u samples (%g)", T[t], FSS[f], na, want);
            want = (double)(T[t] < 0.001f ? 0.001f : T[t]) * FSS[f];
            TU_CHECK(fabs(nd - want) <= 1.0 || fabs(nd - want) / want < 0.003, "decay %g s at %g Hz: %u (%g)", T[t], FSS[f], nd, want);
        }
    printf("env times 0.5 ms..60 s at 44.1/48/192 kHz: attack and decay lengths within 1 sample or 0.3 %%; "
           "worst relative error (>= 1000 samples) %.4f %%\n", worst * 100.0);
    TU_CHECK(worst < 0.003, "relative error %g", worst);
    /* a 60 s attack's slope stays even: its midpoint at 30 s within 0.1 % */
    {
        uint32_t i = 0; float x[1];
        easel_env_init(&e, FS); easel_env_set(&e, 60.0f, 0.0f, 1.0f); easel_env_gate(&e, 1, 1);
        do { easel_env_run(&e, x, 1); i++; } while (x[0] < 0.5f);
        TU_CHECK(fabs(i - 30.0 * 44100.0) < 0.001 * 30.0 * 44100.0, "60 s attack: half way at %u", (unsigned)i);
    }
}

/* ------------------------------------------------------------------- block size independence, the time curve */
static void t_blocks_curve(void)
{
    static const uint32_t B[] = {1, 7, 64, 256, 255};
    easel_env_t e; uint32_t b, i, n; int k; double rt = 0; float lo, hi, prev = -1.0f;
    for (b = 0; b < 5; b++) {
        float *out = b ? o2 : o;
        easel_env_init(&e, FS); easel_env_set(&e, 0.003f, 0.010f, 0.020f);
        for (i = 0; i < 8192; i += n) {
            n = B[b] < 8192 - i ? B[b] : 8192 - i;
            /* the same controls at the same sample positions, whatever the blocks: a strike at 0 and 3000, gate off at 100 */
            if (i <= 3000 && i + n > 3000 && i != 3000) n = 3000 - i;
            if (i <= 100 && i + n > 100 && i != 100) n = 100 - i;
            easel_env_gate(&e, i < 100, i == 0 || i == 3000);
            easel_env_run(&e, out + i, n);
        }
        if (b) TU_CHECK(!memcmp(o, o2, 8192 * sizeof o[0]), "blocks of %u differ", (unsigned)B[b]);
    }
    lo = easel_env_time_from_norm(0.0f); hi = easel_env_time_from_norm(1.0f);
    TU_CHECK(fabs(lo - 0.0005) < 1e-9 && fabs(hi - 60.0) < 1e-4, "curve ends %g %g", lo, hi);
    TU_CHECK(fabs(easel_env_time_from_norm(0.5f) - sqrt(0.0005 * 60.0)) < 1e-5 * 0.17, "curve middle: geometric mean");
    TU_CHECK(easel_env_time_from_norm(NAN) == lo && easel_env_time_from_norm(-3.0f) == lo && easel_env_time_from_norm(9.0f) == hi, "clamped");
    for (k = 0; k <= 1000; k++) {
        float x = (float)k / 1000.0f, t = easel_env_time_from_norm(x), y = easel_env_norm_from_time(t);
        double d = fabs(y - x);
        TU_CHECK(t > prev, "the curve rises");
        prev = t;
        if (d > rt) rt = d;
    }
    printf("env time curve 0.5 ms..60 s: worst round trip norm -> time -> norm %.2e\n", rt);
    TU_CHECK(rt < 2e-6, "round trip %g", rt);
    TU_CHECK(easel_env_norm_from_time(0.0f) == 0.0f && easel_env_norm_from_time(1e9f) == 1.0f && easel_env_norm_from_time(NAN) == 0.0f, "inverse clamped");
}

/* ------------------------------------------------------------- the envelope into both low pass gates */
static void t_both_lpgs(void)
{
    /* one envelope drives the two vactrols (channel 1 BOTH, channel 2 VCA), as SRC_ENV does in the app: a TRANSIENT
     * pluck with the drone's gate held ends in digital silence on both; SUSTAINED keeps both open */
    static easel_env_t e; static easel_vactrol_t v1, v2; static easel_lpg_t g1, g2;
    static float c1[BLK], c2[BLK], x1[BLK], x2[BLK];
    int m, i, j; double pk1, pk2, end1, end2;
    for (m = 0; m < 2; m++) {
        easel_env_init(&e, FS); easel_env_set_mode(&e, m ? EASEL_ENV_SUSTAINED : EASEL_ENV_TRANSIENT);
        easel_env_set(&e, 0.001f, 0.0f, 0.040f);
        easel_vactrol_init(&v1, FS); easel_vactrol_init(&v2, FS); easel_lpg_init(&g1, FS); easel_lpg_init(&g2, FS);
        g2.mode = g2.prev = EASEL_LPG_VCA;
        pk1 = pk2 = end1 = end2 = 0;
        for (i = 0; i < 44100 * 6 / (int)BLK; i++) {
            easel_env_gate(&e, 1, i == 0);
            easel_env_run(&e, c1, BLK);
            memcpy(c2, c1, sizeof c1);
            easel_vactrol_run(&v1, c1, BLK); easel_vactrol_run(&v2, c2, BLK);
            for (j = 0; j < (int)BLK; j++) x1[j] = x2[j] = (float)sin(2.0 * TU_PI * 220.0 * (i * (int)BLK + j) / 44100.0);
            easel_lpg_run(&g1, x1, c1, BLK); easel_lpg_run(&g2, x2, c2, BLK);
            for (j = 0; j < (int)BLK; j++) {
                if (fabs(x1[j]) > pk1) pk1 = fabs(x1[j]);
                if (fabs(x2[j]) > pk2) pk2 = fabs(x2[j]);
                if (i >= 44100 * 6 / (int)BLK - 4) { if (fabs(x1[j]) > end1) end1 = fabs(x1[j]); if (fabs(x2[j]) > end2) end2 = fabs(x2[j]); }
            }
        }
        printf("env %s into both LPGs, gate held 6 s: peaks %.3f / %.3f, last 23 ms %.3g / %.3g\n",
               m ? "SUSTAINED" : "TRANSIENT", pk1, pk2, end1, end2);
        if (m == 0) TU_CHECK(pk1 > 0.3 && pk2 > 0.7 && end1 == 0.0 && end2 == 0.0, "TRANSIENT: a pluck, then silence");
        else TU_CHECK(end1 > 0.9 && end2 > 0.99, "SUSTAINED: both open while held");
    }
    printf("sizeof: env %u bytes\n", (unsigned)sizeof(easel_env_t));
}

int main(void)
{
    t_modes();
    t_retrigger();
    t_pulser_seq();
    t_changes();
    t_times();
    t_blocks_curve();
    t_both_lpgs();
    if (tu_fail) { printf("env test FAILED\n"); return 1; }
    printf("env test ok\n");
    return 0;
}
