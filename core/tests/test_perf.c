/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of the performance cores: core/easel_glide (portamento), core/easel_arp (arpeggiator), core/easel_clock
 * (MIDI clock follower), and the matrix's PRESSURE source. libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_perf.c core/easel_glide.c core/easel_arp.c \
 *    core/easel_clock.c core/easel_matrix.c -lm */
#include <string.h>
#include "test_util.h"
#include "../easel_glide.h"
#include "../easel_arp.h"
#include "../easel_clock.h"
#include "../easel_matrix.h"

#define FS 44100.0f

/* ------------------------------------------------------------------------------------------------- glide */
static void t_glide(void)
{
    easel_glide_t g, h; int i, n95 = -1, n95b = -1; float x, prev; double worst = 0;
    easel_glide_init(&g, FS, 57.0f);
    TU_CHECK(easel_glide_run(&g, 256, 0.2f) == 57.0f, "at rest");
    easel_glide_set(&g, 69.0f, 1);                       /* A3 -> A4, 200 ms */
    prev = 57.0f;
    for (i = 1; i <= 44100; i++) {
        x = easel_glide_run(&g, 1, 0.2f);
        TU_CHECK(x >= prev && x <= 69.0f, "monotone toward the target (%d: %g)", i, x);
        if (n95 < 0 && x >= 57.0 + (1.0 - exp(-3.0)) * 12.0) n95 = i;   /* 1 - e^-3 (95 %) at `time` */
        prev = x;
    }
    TU_CHECK(abs(n95 - 8820) <= 3, "95 %% of the way at 200 ms: %d samples (8820)", n95);
    TU_CHECK(g.cur == 69.0f, "lands exactly on the target");
    easel_glide_set(&g, 45.0f, 1);                       /* down two octaves: the same time to 95 % */
    for (i = 1; i <= 44100; i++) { x = easel_glide_run(&g, 1, 0.2f); if (n95b < 0 && x <= 69.0 - (1.0 - exp(-3.0)) * 24.0) { n95b = i; } }
    TU_CHECK(g.cur == 45.0f, "two octaves down: lands exactly (per-sample steps do not stall)");
    TU_CHECK(abs(n95b - 8820) <= 3, "any interval, either way: 95 %% at %d", n95b);
    /* split-independent: one step of 4410 against steps of 1..300 */
    easel_glide_init(&g, FS, 40.0f); easel_glide_init(&h, FS, 40.0f);
    easel_glide_set(&g, 52.0f, 1); easel_glide_set(&h, 52.0f, 1);
    easel_glide_run(&g, 4410, 0.5f);
    for (i = 0; i < 4410;) { uint32_t k = 1u + tu_rand() % 300u; if (k > (uint32_t)(4410 - i)) k = (uint32_t)(4410 - i); easel_glide_run(&h, k, 0.5f); i += (int)k; }
    worst = fabs(g.cur - h.cur);
    printf("glide: 95 %% of an octave up and of two down at 200 ms (8820 samples): %d, %d; one step vs pieces of 1..300: "
           "%.2e st apart\n", n95, n95b, worst);
    TU_CHECK(worst < 1e-3, "split dependence %g st", worst);
    /* a jump (glide 0), time 0, NaN: no glide; a NaN target: clamped */
    easel_glide_set(&g, 60.0f, 0); TU_CHECK(g.cur == 60.0f, "jump");
    easel_glide_set(&g, 72.0f, 1); TU_CHECK(easel_glide_run(&g, 1, 0.0f) == 72.0f, "time 0: a jump");
    easel_glide_set(&g, 60.0f, 1); TU_CHECK(easel_glide_run(&g, 1, NAN) == 60.0f, "NaN time: a jump");
    easel_glide_set(&g, NAN, 0); TU_CHECK(easel_glide_run(&g, 64, 0.1f) == 0.0f, "NaN target -> 0");
    easel_glide_set(&g, 60.0f, 1);       /* glides from 0 toward 60: a retarget halfway starts from where it is */
    easel_glide_run(&g, 2205, 0.1f); x = g.cur;
    easel_glide_set(&g, 30.0f, 1);
    TU_CHECK(g.cur == x && x > 30.0f && x < 60.0f, "a new target mid-glide: no jump (%g)", g.cur);
    easel_glide_set(&g, 500.0f, 0); TU_CHECK(g.cur == 127.0f, "target clamped");
}

/* --------------------------------------------------------------------------------------------- arpeggiator */
static void seq_of(easel_arp_t *a, easel_arp_mode_t m, int n, char *out)
{
    int i; out[0] = 0;
    for (i = 0; i < n; i++) { int v = easel_arp_step(a, m); char t[8]; sprintf(t, "%d ", v); strcat(out, t); }
}
static void t_arp(void)
{
    static const uint8_t CEG[] = {67, 60, 64, 60};       /* G C E and C again (keys and MIDI): C E G */
    easel_arp_t a; char s[200]; int i, cnt[3] = {0, 0, 0};
    easel_arp_init(&a, 1u);
    easel_arp_set_notes(&a, CEG, 4);
    TU_CHECK(a.n == 3 && a.held[0] == 60 && a.held[2] == 67, "sorted, each note once");
    seq_of(&a, EASEL_ARP_UP, 7, s);      TU_CHECK(!strcmp(s, "60 64 67 60 64 67 60 "), "UP: %s", s);
    easel_arp_reset(&a); seq_of(&a, EASEL_ARP_DOWN, 7, s);   TU_CHECK(!strcmp(s, "67 64 60 67 64 60 67 "), "DOWN: %s", s);
    easel_arp_reset(&a); seq_of(&a, EASEL_ARP_UPDOWN, 9, s); TU_CHECK(!strcmp(s, "60 64 67 64 60 64 67 64 60 "), "UPDOWN: %s", s);
    printf("arp C E G: UP 60 64 67 60..., DOWN 67 64 60 67..., UPDOWN %s\n", s);
    /* a note added between steps: the pattern goes on from the last note, the new one in its place */
    easel_arp_reset(&a);
    seq_of(&a, EASEL_ARP_UP, 2, s);                       /* 60 64 */
    { static const uint8_t add[] = {60, 64, 67, 62}; easel_arp_set_notes(&a, add, 4); }
    seq_of(&a, EASEL_ARP_UP, 5, s); TU_CHECK(!strcmp(s, "67 60 62 64 67 "), "a note added: %s", s);
    /* the note played last let go: the next one above it */
    { static const uint8_t rel[] = {60, 62, 64}; easel_arp_set_notes(&a, rel, 3); }   /* 67 (the last) let go */
    seq_of(&a, EASEL_ARP_UP, 3, s); TU_CHECK(!strcmp(s, "60 62 64 "), "the last note let go: %s", s);
    /* UPDOWN with one note; one note let go at the top while going up: it turns round */
    { static const uint8_t one[] = {50}; easel_arp_set_notes(&a, one, 1); }
    seq_of(&a, EASEL_ARP_UPDOWN, 3, s); TU_CHECK(!strcmp(s, "50 50 50 "), "one note: %s", s);
    /* nothing held: -1, and a new run when notes come back */
    easel_arp_set_notes(&a, CEG, 0);
    TU_CHECK(easel_arp_step(&a, EASEL_ARP_UP) == -1 && a.last == -1, "nothing held: no step");
    easel_arp_set_notes(&a, CEG, 4);
    TU_CHECK(easel_arp_step(&a, EASEL_ARP_DOWN) == 67, "a new run starts at the top (DOWN)");
    TU_CHECK(easel_arp_step(&a, EASEL_ARP_OFF) == -1 && easel_arp_step(&a, (easel_arp_mode_t)9) == -1, "OFF, bad mode");
    /* RANDOM: only held notes, all of them, repeatable from the seed */
    {
        easel_arp_t b; char s2[200];
        easel_arp_init(&a, 77u); easel_arp_init(&b, 77u);
        easel_arp_set_notes(&a, CEG, 4); easel_arp_set_notes(&b, CEG, 4);
        for (i = 0; i < 3000; i++) { int v = easel_arp_step(&a, EASEL_ARP_RANDOM); cnt[v == 60 ? 0 : v == 64 ? 1 : v == 67 ? 2 : 0] += (v == 60 || v == 64 || v == 67); TU_CHECK(v == 60 || v == 64 || v == 67, "random %d", v); }
        seq_of(&b, EASEL_ARP_RANDOM, 3000 / 100, s2);
        easel_arp_init(&a, 77u); easel_arp_set_notes(&a, CEG, 4); seq_of(&a, EASEL_ARP_RANDOM, 30, s);
        TU_CHECK(!strcmp(s, s2), "RANDOM repeats from its seed");
        printf("arp RANDOM over C E G, 3000 steps: %d %d %d\n", cnt[0], cnt[1], cnt[2]);
        TU_CHECK(cnt[0] > 850 && cnt[1] > 850 && cnt[2] > 850, "random spreads over the notes");
    }
    /* 40 notes: 32 kept, no overflow */
    { uint8_t many[40]; for (i = 0; i < 40; i++) many[i] = (uint8_t)(20 + i); easel_arp_set_notes(&a, many, 40); TU_CHECK(a.n == 32, "capacity %d", a.n); }
}

/* ------------------------------------------------------------------------------------------- MIDI clock */
static void t_clock(void)
{
    easel_clock_t c; int i, fires = 0; uint32_t t = 0, fire_at[64]; int nf = 0;
    const float tick = 44100.0f * 60.0f / (120.0f * 24.0f);   /* 120 BPM: 918.75 samples a tick */
    easel_clock_init(&c, FS);
    /* stopped: ticks measure the tempo, nothing fires */
    for (i = 0; i < 48; i++) fires += easel_clock_tick(&c, (uint32_t)(i * tick));
    TU_CHECK(fires == 0 && !c.running, "stopped: no firing");
    TU_CHECK(fabs(c.per - tick) < 0.05f, "tempo measured while stopped: %g (%g)", c.per, tick);
    /* Start: the next tick fires, then every 6 (sixteenths) */
    easel_clock_start(&c);
    for (i = 48; i < 48 + 96; i++) if (easel_clock_tick(&c, (uint32_t)(i * tick)) && nf < 64) fire_at[nf++] = (uint32_t)i;
    TU_CHECK(nf == 16 && fire_at[0] == 48 && fire_at[1] == 54 && fire_at[15] == 48 + 90, "sixteenths from Start (%d)", nf);
    TU_CHECK(fabs(easel_clock_period(&c) - 6 * tick) < 0.5f, "firing period %g", easel_clock_period(&c));
    /* Stop at 4 ticks into a sixteenth, Continue: the count goes on (the next firing 2 ticks later) */
    for (i = 0; i < 4; i++) easel_clock_tick(&c, (uint32_t)((144 + i) * tick));
    easel_clock_stop(&c);
    for (i = 0; i < 30; i++) TU_CHECK(!easel_clock_tick(&c, (uint32_t)((148 + i) * tick)), "stopped");
    easel_clock_continue(&c);
    TU_CHECK(!easel_clock_tick(&c, (uint32_t)(178 * tick)) && easel_clock_tick(&c, (uint32_t)(179 * tick)) == 0 &&
             easel_clock_tick(&c, (uint32_t)(180 * tick)) == 1, "Continue resumes the count");
    /* Start again: back to the top */
    easel_clock_start(&c); TU_CHECK(easel_clock_tick(&c, (uint32_t)(181 * tick)) == 1, "Start: fires at once");
    /* divisions */
    { static const uint32_t D[] = {24, 12, 8, 4, 3, 1}; int d;
      for (d = 0; d < 6; d++) { int f = 0; easel_clock_set_div(&c, D[d]); easel_clock_start(&c);
        for (i = 0; i < 96; i++) f += easel_clock_tick(&c, (uint32_t)((200 + i) * tick));
        TU_CHECK(f == (int)(96 / D[d]), "div %u: %d firings in 96 ticks", (unsigned)D[d], f); } }
    easel_clock_set_div(&c, 0); TU_CHECK(c.div == 1, "div 0 -> 1");
    easel_clock_set_div(&c, 500); TU_CHECK(c.div == 96, "div 500 -> 96");
    /* ticks placed at block starts (256 samples, as the app takes them), 133 BPM: the measured period within 0.5 % */
    {
        double tk = 44100.0 * 60.0 / (133.0 * 24.0); easel_clock_t q; int k;
        easel_clock_init(&q, FS);
        for (k = 0; k < 24 * 16; k++) { double tt = k * tk; easel_clock_tick(&q, (uint32_t)(tt / 256.0) * 256u); }
        printf("clock: 120 BPM measured %.2f samples a tick (%.2f); 133 BPM in 256-sample blocks: %.1f (%.1f, %.2f %%)\n",
               c.per, tick, q.per, tk, 100.0 * fabs(q.per - tk) / tk);
        TU_CHECK(fabs(q.per - tk) / tk < 0.005, "block-placed ticks: %g vs %g", q.per, tk);
        /* a pause of 3 s, then a new tempo: measured afresh, not averaged with the gap */
        t = (uint32_t)(24 * 16 * tk) + 3u * 44100u;
        tk = 44100.0 * 60.0 / (90.0 * 24.0);
        for (k = 0; k < 30; k++) easel_clock_tick(&q, t + (uint32_t)(k * tk));
        TU_CHECK(fabs(q.per - tk) / tk < 0.01, "after a gap: %g vs %g", q.per, tk);
    }
    /* a clock that never came: period unknown */
    easel_clock_init(&c, FS); TU_CHECK(easel_clock_period(&c) == 0.0f, "unknown tempo: 0");
}

/* ------------------------------------------------------------------------------- the PRESSURE source */
static void t_pressure_source(void)
{
    static easel_mx_t m; int k;
    easel_mx_init(&m, FS);
    easel_mx_set_source(&m, EASEL_MX_SRC_PRESSURE, -1.0f); TU_CHECK(m.src[EASEL_MX_SRC_PRESSURE] == -1.0f, "bipolar -1 kept");
    easel_mx_set_source(&m, EASEL_MX_SRC_PRESSURE, 3.0f);  TU_CHECK(m.src[EASEL_MX_SRC_PRESSURE] == 1.0f, "clamped to 1");
    easel_mx_connect(&m, EASEL_MX_SRC_PRESSURE, EASEL_MX_DST_TIMBRE, 0.5f);
    easel_mx_set_source(&m, EASEL_MX_SRC_PRESSURE, 0.8f);
    for (k = 0; k < 200; k++) { easel_mx_tick(&m); easel_mx_advance(&m, EASEL_MX_TICK); }
    TU_CHECK(fabs(easel_mx_value(&m, EASEL_MX_DST_TIMBRE) - 0.4) < 1e-5, "PRESSURE 0.8 x 0.5 -> 0.4");
    TU_CHECK(!strcmp(easel_mx_src_info(EASEL_MX_SRC_PRESSURE)->name, "PRESSURE"), "named");
}

int main(void)
{
    t_glide();
    t_arp();
    t_clock();
    t_pressure_source();
    if (tu_fail) { printf("perf test FAILED\n"); return 1; }
    printf("perf test ok\n");
    return 0;
}
