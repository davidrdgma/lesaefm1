/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_pulser, core/easel_random and core/easel_events.h. libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_pulser.c core/easel_pulser.c \
 *    core/easel_random.c -lm */
#include <string.h>
#include "test_util.h"
#include "../easel_pulser.h"
#include "../easel_random.h"

#define FS 44100.0f
#define LONG (44100 * 60)
static float cv_a[LONG], cv_b[LONG];
static uint32_t ev_a[20000], ev_b[20000];

/* runs the pulser over len samples in blocks (fixed or random sizes); events -> evs (absolute positions) */
static uint32_t run(easel_pulser_t *p, float *cv, uint32_t len, uint32_t *evs, uint32_t max, int random_blocks)
{
    uint32_t i = 0, k = 0, j;
    easel_events_t e;
    e.dropped = 0u;
    while (i < len) {
        uint32_t n = random_blocks ? 1u + tu_rand() % 300u : 256u;
        if (n > len - i) n = len - i;
        easel_ev_clear(&e);
        easel_pulser_run(p, cv ? cv + i : 0, n, &e);
        for (j = 0; j < e.n && k < max; j++) evs[k++] = i + e.pos[j];
        i += n;
    }
    return k;
}

static void t_timing(void)
{
    static const float P[] = {0.001f, 0.0137f, 0.1f, 0.25f, 1.0f, 7.3f};
    easel_pulser_t p; uint32_t m, i, k; double worst = 0, drift = 0;
    for (m = 0; m < 6; m++) {
        double per = (double)P[m] * 44100.0;
        uint32_t len = (uint32_t)(per * 40 + 10) < (uint32_t)LONG ? (uint32_t)(per * 40 + 10) : (uint32_t)LONG;
        easel_pulser_init(&p, FS);
        easel_pulser_set(&p, EASEL_PULSER_CYCLE, P[m]);
        k = run(&p, cv_a, len, ev_a, 20000, 0);
        TU_CHECK(ev_a[0] == 0u, "CYCLE fires at once");
        for (i = 0; i < k; i++) {               /* event i within 1 sample of i * period (exact phase: no drift) */
            double e = fabs((double)ev_a[i] - i * per);
            if (e > worst) worst = e;
        }
        drift = fabs((ev_a[k - 1] - ev_a[0]) / (double)(k - 1) - per) / per;
        TU_CHECK(k >= 9 && worst <= 1.0 + k / 512.0, "period %.4f s: %u events, worst %.2f samples", P[m], k, worst);   /* + the period's 1/256-sample rounding */
        TU_CHECK(drift <= 1.0 / ((k - 1) * per) + 1e-6, "period %.4f s: mean period off by %.2e", P[m], drift);   /* the last event's sample */
        printf("pulser CYCLE %7.4f s: %3u events, each within %.2f samples of k * period, mean period error %.1e\n",
               P[m], k, worst, drift);
        worst = 0;
    }
    /* the cv: 1 at each firing, a linear fall to 0 over the period */
    easel_pulser_init(&p, FS); easel_pulser_set(&p, EASEL_PULSER_CYCLE, 0.1f);
    k = run(&p, cv_a, 44100, ev_a, 20000, 0);
    TU_CHECK(cv_a[0] == 1.0f && fabs(cv_a[2205] - 0.5) < 1e-3 && cv_a[4409] < 1e-3, "ramp %g %g %g", cv_a[0], cv_a[2205], cv_a[4409]);
    for (i = 1; i < 44100; i++)
        if (cv_a[i] > cv_a[i - 1]) TU_CHECK(cv_a[i] > 0.999f, "the cv rises only at a firing (%u: %g)", i, cv_a[i]);
}

static void t_modes(void)
{
    easel_pulser_t p; uint32_t k, i; easel_events_t e; float cv[256];
    /* OFF: nothing, triggers ignored */
    easel_pulser_init(&p, FS);
    easel_pulser_trigger(&p);
    k = run(&p, cv_a, 44100, ev_a, 100, 0);
    TU_CHECK(k == 0 && cv_a[100] == 0.0f && cv_a[44099] == 0.0f, "OFF must be quiet");
    /* TRIG: one cycle per trigger, at the first sample of the next run */
    easel_pulser_set(&p, EASEL_PULSER_TRIG, 0.05f);           /* 2205 samples */
    k = run(&p, cv_a, 4410, ev_a, 100, 0);
    TU_CHECK(k == 0, "TRIG without a trigger fires (%u)", k);
    easel_pulser_trigger(&p);
    k = run(&p, cv_a, 8820, ev_a, 100, 0);
    TU_CHECK(k == 1 && ev_a[0] == 0u, "one trigger, one event (%u)", k);
    for (i = 0; i < 8820 && cv_a[i] > 0.0f; i++) {}
    TU_CHECK(i >= 2204 && i <= 2206, "the ramp lasts the period: %u samples", i);
    TU_CHECK(cv_a[8819] == 0.0f && !p.active, "then stops at 0");
    /* a trigger during the ramp fires again from the top */
    easel_pulser_trigger(&p); run(&p, cv_a, 1000, ev_a, 100, 0);
    easel_pulser_trigger(&p); k = run(&p, cv_b, 3000, ev_b, 100, 0);
    TU_CHECK(k == 1 && cv_b[0] == 1.0f && cv_a[999] < 0.6f, "retrigger");
    /* CYCLE: a trigger restarts the period (sync) */
    easel_pulser_init(&p, FS); easel_pulser_set(&p, EASEL_PULSER_CYCLE, 0.1f);
    run(&p, 0, 1000, ev_a, 100, 0);
    easel_pulser_trigger(&p);
    k = run(&p, 0, 9000, ev_a, 100, 0);
    TU_CHECK(k == 3 && ev_a[0] == 0u && abs((int)ev_a[1] - 4410) <= 1 && abs((int)ev_a[2] - 8820) <= 1, "sync %u: %u %u %u",
             k, ev_a[0], ev_a[1], ev_a[2]);
    /* CYCLE -> OFF -> CYCLE: stops at once, starts again at once */
    easel_pulser_set(&p, EASEL_PULSER_OFF, 0.1f);
    easel_ev_clear(&e); easel_pulser_run(&p, cv, 256, &e);
    TU_CHECK(e.n == 0 && cv[0] == 0.0f, "OFF stops");
    easel_pulser_set(&p, EASEL_PULSER_CYCLE, 0.1f);
    easel_ev_clear(&e); easel_pulser_run(&p, cv, 256, &e);
    TU_CHECK(e.n == 1 && e.pos[0] == 0 && cv[0] == 1.0f, "CYCLE again fires at once");
    printf("pulser modes: OFF quiet, TRIG one cycle per trigger (ramp %u samples for 2205), retrigger, CYCLE sync ok\n", i);
}

static void t_independence(void)
{
    easel_pulser_t p, q; uint32_t ka, kb, i, worst_jump = 0; double maxstep = 0;
    /* events and cv do not depend on how the run is split, nor on whether the cv is asked for */
    tu_rng_state = 4242u;
    easel_pulser_init(&p, FS); easel_pulser_set(&p, EASEL_PULSER_CYCLE, 0.0731f);
    easel_pulser_init(&q, FS); easel_pulser_set(&q, EASEL_PULSER_CYCLE, 0.0731f);
    ka = run(&p, cv_a, 441000, ev_a, 20000, 0);
    kb = run(&q, 0, 441000, ev_b, 20000, 1);
    TU_CHECK(ka == kb && !memcmp(ev_a, ev_b, ka * sizeof ev_a[0]), "events depend on the split or on the cv");
    easel_pulser_init(&q, FS); easel_pulser_set(&q, EASEL_PULSER_CYCLE, 0.0731f);
    run(&q, cv_b, 441000, ev_b, 20000, 1);
    TU_CHECK(!memcmp(cv_a, cv_b, 441000 * sizeof cv_a[0]), "cv depends on the split");
    printf("pulser: %u events over 10 s, identical for 256-sample and random blocks, with and without the cv\n", ka);
    /* a period change keeps the phase: between firings the ramp never jumps */
    easel_pulser_init(&p, FS); easel_pulser_set(&p, EASEL_PULSER_CYCLE, 0.2f);
    for (i = 0; i < 200; i++) {
        easel_events_t e; e.dropped = 0; easel_ev_clear(&e);
        easel_pulser_set(&p, EASEL_PULSER_CYCLE, (i / 20) % 2 ? 0.05f : 0.3f);
        easel_pulser_run(&p, cv_a + i * 256, 256, &e);
    }
    for (i = 1; i < 200 * 256; i++) {
        double s = cv_a[i - 1] - cv_a[i];
        if (cv_a[i] > 0.999f) continue;           /* a firing (CYCLE keeps the remainder: just under 1) */
        if (s > maxstep) maxstep = s;
        if (s < -1e-6) worst_jump++;
    }
    TU_CHECK(maxstep <= 1.0 / (0.05 * 44100) + 1e-6 && worst_jump == 0, "ramp jumps on a period change (%g, %u)", maxstep, worst_jump);
    /* nonsense: NaN and huge periods, a bad mode: finite, in range */
    easel_pulser_set(&p, (easel_pulser_mode_t)9, NAN); TU_CHECK(p.mode == EASEL_PULSER_OFF, "bad mode -> OFF");
    easel_pulser_set(&p, EASEL_PULSER_CYCLE, NAN);
    { easel_events_t e; e.dropped = 0; easel_ev_clear(&e); easel_pulser_run(&p, cv_a, 256, &e);
      TU_CHECK(e.n >= 5 && e.n <= 6, "NaN period -> 1 ms: %u events in 256 samples", e.n); }
    easel_pulser_set(&p, EASEL_PULSER_CYCLE, 1e9f);
    run(&p, cv_a, 44100, ev_a, 100, 0);
    for (i = 0; i < 44100; i++) TU_CHECK(cv_a[i] >= 0.0f && cv_a[i] <= 1.0f, "cv range");
    /* a full event list drops and counts */
    { easel_events_t e; uint32_t j; e.dropped = 0; easel_ev_clear(&e);
      for (j = 0; j < EASEL_EV_MAX + 3; j++) easel_ev_add(&e, j);
      TU_CHECK(e.n == EASEL_EV_MAX && e.dropped == 3 && easel_ev_next(&e, 2, 100) == 3 && easel_ev_at(&e, 5), "event list"); }
}

static void t_random(void)
{
    static easel_random_t r, s; uint32_t i, k, hist[4][10]; double mean[4] = {0}, c01 = 0, c23 = 0, chi = 0;
    const uint32_t T = 100000;
    /* the same seed: the same values; another seed: others */
    easel_random_init(&r, 1234u); easel_random_init(&s, 1234u);
    for (i = 0; i < 1000; i++) { easel_random_trigger(&r); easel_random_trigger(&s); }
    TU_CHECK(!memcmp(r.v, s.v, sizeof r.v) && r.count == 1000u, "same seed, same values");
    easel_random_init(&s, 1235u); easel_random_trigger(&s);
    easel_random_init(&r, 1234u); easel_random_trigger(&r);
    TU_CHECK(memcmp(r.v, s.v, sizeof r.v), "another seed, other values");
    /* the values: a known xorshift32 sequence (reproducible anywhere), 24 bits */
    easel_random_init(&r, 1u); easel_random_trigger(&r);
    TU_CHECK(r.v[0] == (float)(270369u >> 8) / 16777216.0f, "first value of seed 1: %.9f", r.v[0]);
    /* uniform, independent outputs; held between triggers */
    memset(hist, 0, sizeof hist);
    easel_random_init(&r, 99u);
    for (i = 0; i < T; i++) {
        easel_random_trigger(&r);
        for (k = 0; k < 4; k++) {
            TU_CHECK(r.v[k] >= 0.0f && r.v[k] < 1.0f, "range");
            mean[k] += r.v[k]; hist[k][(int)(r.v[k] * 10)]++;
        }
        c01 += (r.v[0] - 0.5) * (r.v[1] - 0.5); c23 += (r.v[2] - 0.5) * (r.v[3] - 0.5);
    }
    for (k = 0; k < 4; k++) {
        mean[k] /= T;
        for (i = 0; i < 10; i++) chi += (hist[k][i] - T / 10.0) * (hist[k][i] - T / 10.0) / (T / 10.0);
        TU_CHECK(fabs(mean[k] - 0.5) < 0.005, "output %u mean %g", k, mean[k]);
    }
    c01 /= T / 12.0; c23 /= T / 12.0;                    /* correlation coefficients (variance 1/12) */
    printf("random: 4 x %u values: means %.4f %.4f %.4f %.4f, chi2 (36 dof) %.1f, correlation 0-1 %.4f, 2-3 %.4f\n",
           T, mean[0], mean[1], mean[2], mean[3], chi, c01, c23);
    TU_CHECK(chi < 70.0, "not uniform: chi2 %g", chi);    /* 36 dof: p ~ 0.0006 */
    TU_CHECK(fabs(c01) < 0.02 && fabs(c23) < 0.02, "outputs correlated");
    { float h[4]; memcpy(h, r.v, sizeof h); easel_random_smooth(&r, 256, FS, 0.04f);
      TU_CHECK(!memcmp(h, r.v, sizeof h), "values hold without a trigger"); }
    /* smoothing: no step, and settled after 5 tau */
    easel_random_init(&r, 7u); easel_random_trigger(&r);
    {
        float prev = r.sm[0], target = r.v[0]; double big = 0;
        for (i = 0; i < (uint32_t)(0.2f * FS / 256) + 1; i++) {     /* 200 ms in blocks: tau 40 ms */
            easel_random_smooth(&r, 256, FS, 0.04f);
            if (fabs(r.sm[0] - prev) > big) big = fabs(r.sm[0] - prev);
            prev = r.sm[0];
        }
        TU_CHECK(fabs(r.sm[0] - target) < 0.01 * fabs(target - 0.5) + 1e-6, "not settled after 5 tau: %g vs %g", r.sm[0], target);
        TU_CHECK(big <= fabs(target - 0.5) * 256.0 / (0.04 * 44100 + 256) + 1e-6, "smoothing steps too big");
        printf("random smoothing: tau 40 ms, from 0.5 to %.3f: within 1 %% after 200 ms, largest step per block %.4f\n", target, big);
    }
    /* seed 0 is usable */
    easel_random_init(&r, 0u); easel_random_trigger(&r); TU_CHECK(r.s != 0u && r.v[0] > 0.0f, "seed 0");
}

int main(void)
{
    t_timing();
    t_modes();
    t_independence();
    t_random();
    if (tu_fail) { printf("pulser test FAILED\n"); return 1; }
    printf("pulser test ok\n");
    return 0;
}
