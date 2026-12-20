/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_env, core/easel_vactrol, core/easel_lpg. libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_lpg.c core/easel_env.c core/easel_vactrol.c \
 *    core/easel_lpg.c core/easel_cx.c core/easel_wave.c -lm */
#include <string.h>
#include <time.h>
#include "test_util.h"
#include "../easel_env.h"
#include "../easel_vactrol.h"
#include "../easel_lpg.h"
#include "../easel_cx.h"

#define FS 44100.0f
#define BLK 256u
static float buf[BLK], ctl[BLK];

/* ------------------------------------------------------------------------------------------------ envelope */
static int first_at_or_above(const float *a, int n, float v) { int i; for (i = 0; i < n; i++) if (a[i] >= v) return i; return -1; }

static void t_env_times(void)
{
    static float o[44100 * 2];
    easel_env_t e; int i, ia, iz, id; double maxstep = 0;
    easel_env_init(&e, FS);
    easel_env_set(&e, 0.010f, 0.020f, 0.100f);       /* 441, 882, 4410 samples */
    easel_env_gate(&e, 1, 1);
    easel_env_run(&e, o, 256);
    easel_env_gate(&e, 0, 0);                          /* a 5.8 ms tap: the attack still completes */
    for (i = 256; i < 44100 * 2; i += 256)               /* the last block: only what is left of o */
        easel_env_run(&e, o + i, (uint32_t)(44100 * 2 - i < 256 ? 44100 * 2 - i : 256));
    ia = first_at_or_above(o, 44100, 1.0f);
    for (id = ia; id < 88200 && o[id] >= 1.0f; id++) {}
    for (iz = id; iz < 88200 && o[iz] > 0.0f; iz++) {}
    printf("env: attack reaches 1 at sample %d (441), decay starts %d after (882), reaches 0 %d after that (4410)\n",
           ia + 1, id - ia - 1, iz - id + 1);
    TU_CHECK(ia + 1 >= 440 && ia + 1 <= 442, "attack %d samples", ia + 1);
    TU_CHECK(id - ia - 1 >= 881 && id - ia - 1 <= 883, "sustain %d samples", id - ia - 1);
    TU_CHECK(iz - id + 1 >= 4409 && iz - id + 1 <= 4412, "decay %d samples", iz - id + 1);
    for (i = 1; i < 88200; i++) { double s = fabs(o[i] - o[i - 1]); if (s > maxstep) maxstep = s; }
    TU_CHECK(maxstep <= 1.0 / 441 + 1e-6, "step %g", maxstep);
    TU_CHECK(o[88199] == 0.0f && e.stage == EASEL_ENV_IDLE, "idle at the end");
}

static void t_env_gate_retrig(void)
{
    static float o[44100];
    easel_env_t e; int i; double maxstep = 0, rmax = 1.0 / (0.005 * 44100); float before;
    easel_env_init(&e, FS);
    easel_env_set(&e, 0.005f, 0.0f, 0.050f);
    easel_env_gate(&e, 1, 1);                          /* held: stays at 1 */
    for (i = 0; i < 44100; i += 256) easel_env_run(&e, o + i, 256 < 44100 - i ? 256 : 44100 - i);
    TU_CHECK(o[44099] == 1.0f && o[20000] == 1.0f, "held gate holds the sustain");
    easel_env_gate(&e, 0, 0);
    easel_env_run(&e, o, 1102);                        /* half the decay */
    before = o[1101];
    TU_CHECK(before > 0.45f && before < 0.55f, "half way %g", before);
    easel_env_gate(&e, 1, 1);                          /* retrigger: from the level now, no jump */
    easel_env_run(&e, o, 4096);
    TU_CHECK(fabs(o[0] - (before + rmax)) < 1e-4, "retrigger continues from %g, got %g", before, o[0]);
    TU_CHECK(o[300] == 1.0f, "back at the top");
    /* a trigger with the gate already high (legato note) starts the attack again */
    easel_env_gate(&e, 0, 0); easel_env_run(&e, o, 1000);
    before = o[999];
    easel_env_gate(&e, 1, 1); easel_env_run(&e, o + 1000, 10);
    easel_env_gate(&e, 1, 1); easel_env_run(&e, o + 1010, 10);
    TU_CHECK(o[1000] > before && o[1019] > o[1000], "legato trigger rises");
    /* a time changed in the middle of a segment changes the slope only */
    easel_env_gate(&e, 0, 0); easel_env_run(&e, o, 4000);
    easel_env_set(&e, 0.001f, 0.0f, 2.0f); easel_env_run(&e, o + 4000, 2000);
    for (i = 1; i < 6000; i++) { double s = fabs(o[i] - o[i - 1]); if (s > maxstep) maxstep = s; }
    TU_CHECK(maxstep <= rmax + 1e-6, "no jump on a time change (%g)", maxstep);
    /* nonsense times: clamped, finite, 0..1 */
    easel_env_set(&e, NAN, -1.0f, INFINITY); easel_env_gate(&e, 1, 1); easel_env_run(&e, o, 256);
    for (i = 0; i < 256; i++) TU_CHECK(o[i] >= 0.0f && o[i] <= 1.0f, "env out of range %g", o[i]);
}

/* ------------------------------------------------------------------------------------------------ vactrol */
static void t_vactrol(void)
{
    static float o[44100 * 8];
    easel_vactrol_t v; int i, n = 44100 * 8, r10, r90, f90, f10, h1, h2, h3, h4, z = -1;
    double a_on, ex10, ex90, rise, fall;
    easel_vactrol_init(&v, FS);
    for (i = 0; i < 4410; i++) o[i] = 1.0f;            /* 100 ms on, then off */
    for (; i < n; i++) o[i] = 0.0f;
    for (i = 0; i < n; i += 256) easel_vactrol_run(&v, o + i, (uint32_t)(n - i < 256 ? n - i : 256));
    r10 = first_at_or_above(o, 4410, 0.1f); r90 = first_at_or_above(o, 4410, 0.9f);
    a_on = 1.0 / (1.0 + 0.003 * 44100.0);
    ex10 = log(0.9) / log(1.0 - a_on); ex90 = log(0.1) / log(1.0 - a_on);
    TU_CHECK(fabs((r90 - r10) - (ex90 - ex10)) <= 2.0, "rise %d samples, expected %.1f", r90 - r10, ex90 - ex10);
    for (i = 4410; i < n && o[i] > 0.9f; i++) {} f90 = i;
    for (; i < n && o[i] > 0.1f; i++) {} f10 = i;
    for (i = 4410; i < n && o[i] > 0.5f; i++) {} h1 = i;           /* local time constants: 0.5 -> 0.5/e, 0.05 -> 0.05/e */
    for (; i < n && o[i] > 0.5f / 2.718282f; i++) {} h2 = i;
    for (; i < n && o[i] > 0.05f; i++) {} h3 = i;
    for (; i < n && o[i] > 0.05f / 2.718282f; i++) {} h4 = i;
    for (i = 4410; i < n; i++) if (o[i] == 0.0f) { z = i; break; }
    rise = (r90 - r10) / 44.1; fall = (f90 < n && f10 < n) ? (f10 - f90) / 44.1 : 1e9;
    printf("vactrol: rise 10-90 %.2f ms, fall 90-10 %.1f ms, tau near 0.5 %.1f ms, near 0.05 %.1f ms, dark (0) after %.2f s\n",
           rise, fall, (h2 - h1) / 44.1, (h4 - h3) / 44.1, (z - 4410) / 44100.0);
    TU_CHECK(rise < 10.0, "rise %.2f ms", rise);
    TU_CHECK(fall > 5.0 * rise && fall < 600.0, "fall %.1f ms vs rise %.2f ms", fall, rise);
    TU_CHECK((h4 - h3) > 2.5 * (h2 - h1), "the tail must slow down as the cell darkens");
    TU_CHECK(z > 0 && z - 4410 < 6 * 44100, "goes to exact 0 (dark) within 6 s");
    for (i = 4411; i < n; i++) TU_CHECK(o[i] <= o[i - 1] && o[i] >= 0.0f, "monotone fall at %d", i);
    for (i = 0; i < 4410; i++) TU_CHECK(o[i] >= 0.0f && o[i] <= 1.0f, "range");
    /* nonsense drive: NaN, negative, > 1: stays in [0,1] */
    for (i = 0; i < 256; i++) buf[i] = (i % 3 == 0) ? NAN : (i % 3 == 1 ? -5.0f : 7.0f);
    easel_vactrol_run(&v, buf, 256);
    for (i = 0; i < 256; i++) TU_CHECK(buf[i] >= 0.0f && buf[i] <= 1.0f, "nan drive");
}

/* -------------------------------------------------------------------------------------------- LPG response */
static double h_mag(double k, double f)        /* |H| of the two-pole TPT low-pass at f */
{
    double w = 2.0 * TU_PI * f / 44100.0, p = 1.0 - 2.0 * k;
    double nr = 1.0 + cos(w), ni = -sin(w), dr = 1.0 - p * cos(w), di = p * sin(w);
    double h1 = k * sqrt(nr * nr + ni * ni) / sqrt(dr * dr + di * di);
    return h1 * h1;
}

/* amplitude of the steady output: projection on exactly n samples after settle (n = 1 s: whole cycles of any integer f) */
static double run_sine(easel_lpg_t *g, float f, float l, int settle, int n)
{
    int i, j; double sc = 0, ss = 0, ph = 0, inc = (double)f / 44100.0;
    for (i = 0; i < (int)BLK; i++) ctl[i] = l;
    for (i = 0; i < settle + n; i += BLK) {
        for (j = 0; j < (int)BLK; j++) { buf[j] = (float)sin(2.0 * TU_PI * ph); ph += inc; if (ph >= 1.0) ph -= 1.0; }
        easel_lpg_run(g, buf, ctl, BLK);
        for (j = 0; j < (int)BLK; j++)
            if (i + j >= settle && i + j < settle + n) {
                double t = 2.0 * TU_PI * (double)f * (double)(i + j) / 44100.0;
                sc += buf[j] * cos(t); ss += buf[j] * sin(t);
            }
    }
    return 2.0 * sqrt(sc * sc + ss * ss) / n;
}

static void t_lpg_response(void)
{
    static const float L[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}, F[] = {50.0f, 200.0f, 1000.0f, 4000.0f, 10000.0f};
    static easel_lpg_t g; int il, jf, m; double worst = 0;
    easel_lpg_init(&g, FS);
    {   double k0 = easel_lpg_k(&g, 0.0f), k1 = easel_lpg_k(&g, 1.0f);
        double fc0 = 44100.0 / TU_PI * atan(k0 / (1 - k0)), fc1 = 44100.0 / TU_PI * atan(k1 / (1 - k1));
        double fch = 44100.0 / TU_PI * atan(easel_lpg_k(&g, 0.5f) / (1 - easel_lpg_k(&g, 0.5f)));
        printf("lpg: pole cutoff %.2f Hz closed, %.0f Hz at 0.5, %.0f Hz open (k %.6f .. %.6f, %.3f octaves of k)\n",
               fc0, fch, fc1, k0, k1, g.oct);
        TU_CHECK(fabs(fc0 - 20.0) < 0.05 && fabs(fc1 - 11025.0) < 2.0, "cutoff range");
    }
    for (m = 0; m < 3; m++) {
        easel_lpg_init(&g, FS);
        g.mode = g.prev = (uint8_t)m;                  /* direct: no crossfade in this measurement */
        for (il = 0; il < 5; il++) for (jf = 0; jf < 5; jf++) {
            double k = easel_lpg_k(&g, L[il]), got = run_sine(&g, F[jf], L[il], 44032, 44100), want;
            double leak = L[il] * 20.0 > 1.0 ? 1.0 : L[il] * 20.0;
            want = m == EASEL_LPG_VCA ? L[il] : (m == EASEL_LPG_LPF ? leak : L[il]) * h_mag(k, F[jf]);
            if (want > 1e-3) {                         /* above -60 dB: within 0.05 dB */
                double e = fabs(tu_db(got / want)); if (e > worst) worst = e;
                TU_CHECK(e < 0.05, "mode %d l %.2f f %.0f: got %g want %g", m, L[il], F[jf], got, want);
            } else {
                TU_CHECK(got < 1.2e-3, "mode %d l %.2f f %.0f: got %g want %g (closed)", m, L[il], F[jf], got, want);
            }
        }
    }
    printf("lpg: VCA / LPF / BOTH steady response vs the exact transfer function: worst %.4f dB (75 points)\n", worst);
}

static void t_lpg_bounds_silence(void)
{
    static easel_lpg_t g; static easel_env_t e; static easel_vactrol_t v;
    int i, j, m; double mx = 0, mstep = 0; float last = 0;
    /* white noise, random cell, random mode changes: |y| <= 1 */
    easel_lpg_init(&g, FS);
    for (i = 0; i < 2000; i++) {
        float l = (float)tu_rand01();
        if (tu_rand() % 7 == 0) easel_lpg_set_mode(&g, (easel_lpg_mode_t)(tu_rand() % 4));
        for (j = 0; j < (int)BLK; j++) { buf[j] = (tu_rand() & 1) ? 1.0f : -1.0f; ctl[j] = (tu_rand() % 5 == 0) ? (float)tu_rand01() : l; }
        easel_lpg_run(&g, buf, ctl, BLK);
        for (j = 0; j < (int)BLK; j++) { TU_CHECK(buf[j] == buf[j], "nan"); if (fabs(buf[j]) > mx) mx = fabs(buf[j]); }
    }
    printf("lpg: worst |y| for a +-1 square-noise input, random cell and modes: %.6f (bound 1)\n", mx);
    TU_CHECK(mx <= 1.0 + 1e-6, "bound");
    /* a mode change crossfades: a 1 kHz sine through VCA -> LPF -> BOTH -> VCA, no step beyond the sine's own slope */
    easel_lpg_init(&g, FS); easel_lpg_set_mode(&g, EASEL_LPG_VCA); g.xf = 0;
    for (i = 0; i < 400; i++) {
        if (i == 100) TU_CHECK(easel_lpg_set_mode(&g, EASEL_LPG_LPF) == 1, "taken");
        if (i == 100) TU_CHECK(easel_lpg_set_mode(&g, EASEL_LPG_BOTH) == 0, "waits for the crossfade");
        if (i == 200) easel_lpg_set_mode(&g, EASEL_LPG_BOTH);
        if (i == 300) easel_lpg_set_mode(&g, EASEL_LPG_VCA);
        for (j = 0; j < (int)BLK; j++) { buf[j] = (float)sin(2.0 * TU_PI * 1000.0 * (i * BLK + j) / 44100.0); ctl[j] = 0.6f; }
        easel_lpg_run(&g, buf, ctl, BLK);
        for (j = 0; j < (int)BLK; j++) { if (i > 50 && fabs(buf[j] - last) > mstep) mstep = fabs(buf[j] - last); last = buf[j]; }
    }
    printf("lpg: mode changes on a 1 kHz sine: largest step %.4f (the sine's own: %.4f)\n", mstep, 2 * TU_PI * 1000 / 44100.0);
    TU_CHECK(mstep < 2 * TU_PI * 1000 / 44100.0 + 0.01, "a mode change clicks (%g)", mstep);
    /* closed: exact silence in every mode; after a note, exact silence once the cell is dark */
    for (m = 0; m < 3; m++) {
        easel_lpg_init(&g, FS); g.mode = g.prev = (uint8_t)m;
        for (j = 0; j < (int)BLK; j++) { buf[j] = (float)sin(j * 0.1); ctl[j] = 0.0f; }
        easel_lpg_run(&g, buf, ctl, BLK);
        for (j = 0; j < (int)BLK; j++) TU_CHECK(buf[j] == 0.0f, "mode %d closed is not silent", m);
    }
    for (m = 0; m < 3; m++) {
        int silent_at = -1; double tail_peak = 0;
        easel_env_init(&e, FS); easel_vactrol_init(&v, FS); easel_lpg_init(&g, FS); g.mode = g.prev = (uint8_t)m;
        easel_env_set(&e, 0.001f, 0.0f, 0.020f);
        for (i = 0; i < 44100 * 8 / (int)BLK; i++) {
            easel_env_gate(&e, i < 4, i == 0);
            easel_env_run(&e, ctl, BLK); easel_vactrol_run(&v, ctl, BLK);
            for (j = 0; j < (int)BLK; j++) buf[j] = (float)sin(2.0 * TU_PI * 220.0 * (i * BLK + j) / 44100.0);
            easel_lpg_run(&g, buf, ctl, BLK);
            for (j = 0; j < (int)BLK; j++) {
                if (buf[j] != 0.0f) silent_at = -1; else if (silent_at < 0) silent_at = i * BLK + j;
                if (i * BLK + j > 22050 && fabs(buf[j]) > tail_peak) tail_peak = fabs(buf[j]);
            }
        }
        printf("lpg mode %d: a 23 ms note: level 0.5 s on %.1f dB, digital silence from %.2f s\n", m, tu_db(tail_peak),
               silent_at / 44100.0);
        TU_CHECK(silent_at > 0 && silent_at < 44100 * 6, "mode %d: no digital silence", m);
    }
    /* a non-finite input: the next block is finite again */
    easel_lpg_init(&g, FS);
    for (j = 0; j < (int)BLK; j++) { buf[j] = j == 10 ? NAN : 0.5f; ctl[j] = 0.7f; }
    easel_lpg_run(&g, buf, ctl, BLK);
    for (j = 0; j < (int)BLK; j++) buf[j] = 0.5f;
    easel_lpg_run(&g, buf, ctl, BLK);
    for (j = 0; j < (int)BLK; j++) TU_CHECK(isfinite(buf[j]), "not finite after a NaN block");
}

/* ------------------------------------------------------------------------------- fuzz and cost of the chain */
static void t_chain_fuzz_cost(void)
{
    static easel_lpg_t g; static easel_env_t e; static easel_vactrol_t v; static easel_cx_t c; easel_cx_params_t p;
    int i, j; clock_t t0; double t_lpg, t_cx;
    easel_env_init(&e, FS); easel_vactrol_init(&v, FS); easel_lpg_init(&g, FS);
    for (i = 0; i < 20000; i++) {
        if (tu_rand() % 11 == 0)
            easel_env_set(&e, (float)(tu_rand01() * 2), (float)(tu_rand01() * 0.5), (float)(tu_rand01() * 3));
        if (tu_rand() % 13 == 0) easel_lpg_set_mode(&g, (easel_lpg_mode_t)(tu_rand() % 3));
        easel_env_gate(&e, (tu_rand() % 3) != 0, tu_rand() % 9 == 0);
        easel_env_run(&e, ctl, BLK);
        for (j = 0; j < (int)BLK; j++) TU_CHECK(ctl[j] >= 0.0f && ctl[j] <= 1.0f, "env range");
        easel_vactrol_run(&v, ctl, BLK);
        for (j = 0; j < (int)BLK; j++) buf[j] = (float)(tu_rand01() * 2 - 1);
        easel_lpg_run(&g, buf, ctl, BLK);
        for (j = 0; j < (int)BLK; j++) TU_CHECK(isfinite(buf[j]) && fabs(buf[j]) <= 1.0f, "chain out %g", buf[j]);
    }
    /* cost on this host, for scale: the env + vactrol + LPG against the complex oscillator (fresh input each block) */
    {
        static float noise[BLK];
        for (j = 0; j < (int)BLK; j++) noise[j] = (float)(tu_rand01() * 2 - 1);
        easel_env_set(&e, 0.01f, 0.0f, 0.3f);
        t0 = clock();
        for (i = 0; i < 20000; i++) {
            memcpy(buf, noise, sizeof buf);
            easel_env_gate(&e, i & 64, 0); easel_env_run(&e, ctl, BLK); easel_vactrol_run(&v, ctl, BLK); easel_lpg_run(&g, buf, ctl, BLK);
        }
    }
    t_lpg = (double)(clock() - t0) / CLOCKS_PER_SEC;
    easel_cx_params_default(&p); p.fm_index = 0.5f; p.fold = 0.3f; easel_cx_init(&c, FS); easel_cx_set(&c, &p);
    t0 = clock();
    for (i = 0; i < 20000; i++) easel_cx_render(&c, buf, BLK);
    t_cx = (double)(clock() - t0) / CLOCKS_PER_SEC;
    printf("cost on this host: env + vactrol + lpg %.1f ns/sample, complex oscillator (PM + fold) %.1f ns/sample\n",
           t_lpg * 1e9 / (20000.0 * BLK), t_cx * 1e9 / (20000.0 * BLK));
    printf("sizeof: env %u, vactrol %u, lpg %u bytes\n", (unsigned)sizeof(easel_env_t), (unsigned)sizeof(easel_vactrol_t),
           (unsigned)sizeof(easel_lpg_t));
}

int main(void)
{
    t_env_times();
    t_env_gate_retrig();
    t_vactrol();
    t_lpg_response();
    t_lpg_bounds_silence();
    t_chain_fuzz_cost();
    if (tu_fail) { printf("lpg test FAILED\n"); return 1; }
    printf("lpg test ok\n");
    return 0;
}
