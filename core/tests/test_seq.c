/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_seq (and easel_ev_merge), driven by core/easel_pulser as in the app. libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_seq.c core/easel_seq.c core/easel_pulser.c -lm */
#include <string.h>
#include "test_util.h"
#include "../easel_seq.h"
#include "../easel_pulser.h"

#define FS 44100.0f
#define LEN (44100 * 10)
static float cv_a[LEN], cv_b[LEN];
static uint32_t ev_a[4096], ev_b[4096];

static void ev_set(easel_events_t *e, const uint16_t *p, uint32_t n) { uint32_t i; e->n = 0; e->dropped = 0; for (i = 0; i < n; i++) easel_ev_add(e, p[i]); }

static void setup(easel_seq_t *s, int len)
{
    uint32_t k;
    easel_seq_init(s);
    for (k = 0; k < 5; k++) easel_seq_set_stage(s, k, 0.1f * (float)(k + 1), 1);
    easel_seq_set_length(s, (uint32_t)len);
}

static int stage_of(float v) { return (int)(v * 10.0f + 0.5f) - 1; }   /* the value 0.1 (k + 1) -> k */

static void t_advance_length(void)
{
    static const int L[] = {3, 4, 5};
    easel_seq_t s; easel_events_t adv, out; float cv[64]; int i, l; uint16_t p[1] = {10};
    for (l = 0; l < 3; l++) {
        char got[40] = "", want[40] = "";
        setup(&s, L[l]);
        for (i = 0; i < 12; i++) {
            ev_set(&adv, p, 1); out.n = 0; out.dropped = 0;
            easel_seq_run(&s, &adv, cv, 64, &out);
            TU_CHECK(out.n == 1 && out.pos[0] == 10, "a pulse at the advance's sample");
            TU_CHECK(cv[9] == cv[0] && cv[10] == cv[63], "held between advances");
            got[i] = (char)('1' + stage_of(cv[10]));
            want[i] = (char)('1' + i % L[l]);
        }
        TU_CHECK(!strcmp(got, want), "length %d: %s, wanted %s", L[l], got, want);
        printf("sequencer length %d: stages %s\n", L[l], got);
    }
    /* before any advance: stage 1, not played; the first advance plays stage 1 */
    setup(&s, 5);
    easel_seq_run(&s, 0, cv, 64, 0);
    TU_CHECK(stage_of(cv[0]) == 0 && s.steps == 0, "starts on stage 1");
    ev_set(&adv, p, 1); easel_seq_run(&s, &adv, cv, 64, 0);
    TU_CHECK(stage_of(cv[10]) == 0 && s.steps == 1, "the first advance plays stage 1");
    /* a shorter length while past it: back to stage 1 at the next advance */
    for (i = 0; i < 3; i++) { ev_set(&adv, p, 1); easel_seq_run(&s, &adv, cv, 64, 0); }
    TU_CHECK(stage_of(cv[63]) == 3, "on stage 4");
    easel_seq_set_length(&s, 3);
    ev_set(&adv, p, 1); easel_seq_run(&s, &adv, cv, 64, 0);
    TU_CHECK(stage_of(cv[63]) == 0, "past the length: back to stage 1 (got %d)", stage_of(cv[63]) + 1);
    easel_seq_set_length(&s, 9); TU_CHECK(s.len == 5, "length 9 -> 5");
    easel_seq_set_length(&s, 1); TU_CHECK(s.len == 3, "length 1 -> 3");
    /* several advances in one block, each at its sample */
    setup(&s, 5);
    { uint16_t q[3] = {0, 5, 40}; ev_set(&adv, q, 3); out.n = 0; easel_seq_run(&s, &adv, cv, 64, &out);
      TU_CHECK(out.n == 3 && out.pos[1] == 5 && stage_of(cv[4]) == 0 && stage_of(cv[5]) == 1 && stage_of(cv[39]) == 1
               && stage_of(cv[40]) == 2, "three advances in a block"); }
}

static void t_reset_manual_pulses(void)
{
    easel_seq_t s; easel_events_t adv, out; float cv[64]; int i; uint16_t p[1] = {3};
    /* reset: back to stage 1 at once, no pulse; the next advance plays stage 1 again */
    setup(&s, 5);
    for (i = 0; i < 3; i++) { ev_set(&adv, p, 1); easel_seq_run(&s, &adv, cv, 64, 0); }
    TU_CHECK(stage_of(cv[63]) == 2, "on stage 3");
    easel_seq_reset(&s); out.n = 0; out.dropped = 0;
    easel_seq_run(&s, 0, cv, 64, &out);
    TU_CHECK(stage_of(cv[0]) == 0 && out.n == 0, "reset: stage 1 at once, no pulse");
    ev_set(&adv, p, 1); out.n = 0; easel_seq_run(&s, &adv, cv, 64, &out);
    TU_CHECK(stage_of(cv[63]) == 0 && out.n == 1, "after a reset the next advance plays stage 1");
    ev_set(&adv, p, 1); easel_seq_run(&s, &adv, cv, 64, 0);
    TU_CHECK(stage_of(cv[63]) == 1, "then stage 2");
    /* manual step: at the first sample; with an advance event on sample 0 too: one advance */
    setup(&s, 5);
    easel_seq_step(&s); out.n = 0; easel_seq_run(&s, 0, cv, 64, &out);
    TU_CHECK(stage_of(cv[0]) == 0 && out.n == 1 && out.pos[0] == 0, "manual step");
    { uint16_t z[1] = {0}; easel_seq_step(&s); ev_set(&adv, z, 1); out.n = 0; easel_seq_run(&s, &adv, cv, 64, &out);
      TU_CHECK(stage_of(cv[0]) == 1 && out.n == 1 && s.steps == 2, "manual + event on one sample: one advance"); }
    /* pulses: only the stages switched on give events; the cv moves at every advance */
    setup(&s, 5);
    easel_seq_set_stage(&s, 1, 0.2f, 0); easel_seq_set_stage(&s, 4, 0.5f, 0);
    {
        char pat[16] = "";
        for (i = 0; i < 10; i++) {
            ev_set(&adv, p, 1); out.n = 0; easel_seq_run(&s, &adv, cv, 64, &out);
            pat[i] = out.n ? 'X' : '.';
        }
        TU_CHECK(!strcmp(pat, "X.XX.X.XX."), "pulse pattern %s", pat);
        TU_CHECK(s.steps == 10 && s.pulses == 6, "steps %u pulses %u", s.steps, s.pulses);
        printf("sequencer pulses (stages 2 and 5 off): %s over 10 advances; reset and manual step ok\n", pat);
    }
    /* no recursion: the output list may not be the advance list */
    setup(&s, 5); ev_set(&adv, p, 1);
    easel_seq_run(&s, &adv, cv, 64, &adv);
    TU_CHECK(adv.n == 1 && s.steps == 1, "out == adv must write nothing (%u events)", adv.n);
    /* merge: time order, one per sample */
    { easel_events_t a, b; uint16_t x[3] = {2, 9, 30}, y[4] = {0, 9, 12, 40};
      ev_set(&a, x, 3); ev_set(&b, y, 4); easel_ev_merge(&a, &b);
      TU_CHECK(a.n == 6 && a.pos[0] == 0 && a.pos[1] == 2 && a.pos[2] == 9 && a.pos[3] == 12 && a.pos[4] == 30 && a.pos[5] == 40,
               "merge"); easel_ev_merge(&a, &a); TU_CHECK(a.n == 6, "self merge"); }
}

/* the pulser drives the sequencer, as in the app: firings at k * period, the stages in turn; any block split */
static uint32_t drive(float period, uint32_t len, float *cv, uint32_t *evs, int random_blocks)
{
    easel_pulser_t p; easel_seq_t s; uint32_t i = 0, k = 0, j;
    easel_pulser_init(&p, FS); easel_pulser_set(&p, EASEL_PULSER_CYCLE, period);
    setup(&s, 5); easel_seq_set_stage(&s, 2, 0.3f, 0);
    while (i < len) {
        easel_events_t pe, out; uint32_t n = random_blocks ? 1u + tu_rand() % 300u : 256u;
        if (n > len - i) n = len - i;
        pe.n = 0; pe.dropped = 0; out.n = 0; out.dropped = 0;
        easel_pulser_run(&p, 0, n, &pe);
        easel_seq_run(&s, &pe, cv ? cv + i : 0, n, &out);
        for (j = 0; j < out.n; j++) evs[k++] = i + out.pos[j];
        i += n;
    }
    return k;
}

static void t_timing_blocks(void)
{
    uint32_t ka, kb, i; int ok = 1;
    tu_rng_state = 31u;
    ka = drive(0.1f, LEN, cv_a, ev_a, 0);
    for (i = 0; i < LEN; i++) {                        /* the cv: stage (i / 4410) mod 5, exactly at the sample */
        int st = (int)((i / 4410u) % 5u);
        float want = st == 2 ? 0.3f : 0.1f * (float)(st + 1);
        if (cv_a[i] != want) { ok = 0; break; }
    }
    TU_CHECK(ok, "cv steps not at k * period (sample %u)", i);
    for (i = 0; i < ka; i++) TU_CHECK(ev_a[i] % 4410u == 0u && (ev_a[i] / 4410u) % 5u != 2u, "pulse at %u", ev_a[i]);
    TU_CHECK(ka == 80u, "pulses in 10 s at 100 ms, stage 3 off: %u (80)", ka);
    kb = drive(0.1f, LEN, cv_b, ev_b, 1);
    TU_CHECK(ka == kb && !memcmp(ev_a, ev_b, ka * sizeof ev_a[0]) && !memcmp(cv_a, cv_b, sizeof cv_a), "block split changes the result");
    kb = drive(0.1f, LEN, 0, ev_b, 1);
    TU_CHECK(ka == kb && !memcmp(ev_a, ev_b, ka * sizeof ev_a[0]), "events depend on whether the cv is asked for");
    printf("sequencer on the pulser (100 ms): cv steps exactly at k * 4410 samples for 10 s, %u pulses; identical over "
           "random blocks and without the cv\n", ka);
}

static void t_stability(void)
{
    easel_seq_t s; easel_events_t adv, out; float cv[256]; uint32_t i, j;
    easel_seq_init(&s);
    easel_seq_set_stage(&s, 0, NAN, 1); easel_seq_set_stage(&s, 1, -3.0f, 1); easel_seq_set_stage(&s, 2, 9.0f, 1);
    easel_seq_set_stage(&s, 77, 0.5f, 1);
    TU_CHECK(s.val[0] == 0.0f && s.val[1] == 0.0f && s.val[2] == 1.0f, "values clamped");
    tu_rng_state = 5u;
    for (i = 0; i < 20000; i++) {                       /* random lengths, resets, steps, event lists (also unsorted) */
        uint32_t before = s.steps; uint8_t len_before = s.len;
        adv.n = 0; adv.dropped = 0; out.n = 0; out.dropped = 0;
        for (j = 0; j < tu_rand() % 20u; j++) easel_ev_add(&adv, tu_rand() % 300u);
        if (tu_rand() % 7 == 0) easel_seq_set_length(&s, tu_rand() % 8u);
        if (tu_rand() % 11 == 0) easel_seq_reset(&s);
        if (tu_rand() % 5 == 0) easel_seq_step(&s);
        if (tu_rand() % 3 == 0) easel_seq_set_stage(&s, tu_rand() % 6u, (float)tu_rand01() * 2.0f - 0.5f, (int)(tu_rand() & 1u));
        easel_seq_run(&s, &adv, cv, 256, &out);
        /* a stage past a shortened length holds until the next advance, which goes back to stage 1 */
        TU_CHECK(s.stage < EASEL_SEQ_STAGES && s.len >= 3 && s.len <= 5, "stage %u, length %u", s.stage, s.len);
        TU_CHECK(s.steps == before || s.len != len_before || s.stage < s.len, "after an advance: stage %u of %u", s.stage, s.len);
        for (j = 0; j < 256; j++) TU_CHECK(cv[j] >= 0.0f && cv[j] <= 1.0f, "cv %g", cv[j]);
        for (j = 1; j < out.n; j++) TU_CHECK(out.pos[j] > out.pos[j - 1] && out.pos[j] < 256, "pulses in order");
    }
    printf("sequencer fuzz: 20000 blocks of random advances (unsorted too), lengths, resets, steps, values: in range\n");
}

int main(void)
{
    t_advance_length();
    t_reset_manual_pulses();
    t_timing_blocks();
    t_stability();
    if (tu_fail) { printf("seq test FAILED\n"); return 1; }
    printf("seq test ok\n");
    return 0;
}
