/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of the second channel: the modulation oscillator's own output (easel_cx_render_mod), two independent
 * vactrol + LPG channels, and the mixer (core/easel_mix). libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_mix.c core/easel_mix.c core/easel_cx.c \
 *    core/easel_wave.c core/easel_env.c core/easel_vactrol.c core/easel_lpg.c -lm */
#include <string.h>
#include "test_util.h"
#include "../easel_cx.h"
#include "../easel_mix.h"
#include "../easel_env.h"
#include "../easel_vactrol.h"
#include "../easel_lpg.h"

#define FS 44100.0f
#define N 44100
static easel_cx_t ca, cb;
static float a_out[N], a_mod[N], b_out[N], b_mod[N];

static void params(easel_cx_params_t *p, float hz, float ratio, float idx, float fold, float am, float tim, easel_wave_t w)
{
    easel_cx_params_default(p);
    p->pitch_hz = hz; p->mod_ratio = ratio; p->fm_index = idx; p->fold = fold; p->am_depth = am; p->tim_mod = tim;
    p->wave = w;
}

/* render N samples in random pieces (1..700), setting the parameters once per 256 */
static void render(easel_cx_t *c, const easel_cx_params_t *p, float *out, float *mod, uint32_t seed)
{
    uint32_t i = 0;
    tu_rng_state = seed;
    easel_cx_init(c, FS);
    while (i < N) {
        uint32_t n = 1u + tu_rand() % 700u;
        if (n > N - i) n = N - i;
        if (i % 256u == 0u || n > 200u) easel_cx_set(c, p);
        if (mod) easel_cx_render_mod(c, out + i, mod + i, n); else easel_cx_render(c, out + i, n);
        i += n;
    }
}

static void t_mod_output(void)
{
    static const float IDX[] = {0.0f, 0.3f, 1.2f}, FOLD[] = {0.0f, 0.4f}, AM[] = {0.0f, 0.7f};
    easel_cx_params_t p; int i, a, b, k, same = 1; double emax = 0;
    /* 1. the main output is unchanged, bit for bit, whether the modulator is asked for or not */
    for (k = 0; k < 4; k++) {
        params(&p, 110.0f + 97.0f * k, 0.5f + 0.75f * k, 0.25f * k, 0.15f * k, 0.2f * k, 0.1f * k, (easel_wave_t)k);
        render(&ca, &p, a_out, 0, 777u + k);
        render(&cb, &p, b_out, b_mod, 777u + k);
        if (memcmp(a_out, b_out, sizeof a_out)) same = 0;
    }
    TU_CHECK(same, "easel_cx_render_mod changes the main output");
    /* 2. the modulator heard: a sine at ratio * pitch, one sample late, from phase 0 */
    params(&p, 220.0f, 1.5f, 0.0f, 0.0f, 0.0f, 0.0f, EASEL_WAVE_SINE);
    render(&ca, &p, a_out, a_mod, 1u);
    {
        uint32_t inc = easel_inc_from_turns(220.0f * 1.5f * (1.0f / FS)); int exact = 1;   /* as the core: f_mod * inv_sr */
        TU_CHECK(a_mod[0] == 0.0f, "first modulator sample %g", a_mod[0]);
        for (i = 1; i < N; i++) {
            uint32_t ph = (uint32_t)((uint64_t)(i - 1) * inc);
            double e = fabs(a_mod[i] - sin(2.0 * TU_PI * (double)ph / 4294967296.0));
            if (a_mod[i] != easel_wave_naive(EASEL_WAVE_SINE, easel_phase01(ph), 0.5f, 0.0f, 1.0f)) exact = 0;
            if (e > emax) emax = e;
        }
        printf("modulator output: 330 Hz sine (ratio 1.5 of 220), equal bit for bit to the core's sine at the integer phase: "
               "%s (vs libm %.1e: the core's polynomial)\n", exact ? "yes" : "NO", emax);
        TU_CHECK(exact, "modulator output is not the modulator");
        TU_CHECK(emax < 2e-4, "far from a sine (%g)", emax);
    }
    /* 3. it does not depend on what the modulator does to the main oscillator (PM, fold, AM, timbre, main wave) */
    same = 1;
    for (a = 0; a < 3; a++) for (b = 0; b < 2; b++) for (k = 0; k < 2; k++) {
        params(&p, 220.0f, 1.5f, IDX[a], FOLD[b], AM[k], 0.5f * k, (easel_wave_t)(a + b));
        render(&cb, &p, b_out, b_mod, 1u);
        if (memcmp(a_mod, b_mod, sizeof a_mod)) same = 0;
    }
    TU_CHECK(same, "the modulator's output changes with PM / fold / AM / timbre / wave");
    printf("modulator output identical, bit for bit, over 12 settings of PM, fold, AM, timbre and wave, random splits\n");
}

/* two vactrol + LPG channels: each output is what it would be alone (no shared state) */
static void t_two_channels(void)
{
    static easel_vactrol_t v1, v2, w1; static easel_lpg_t g1, g2, h1; static easel_env_t e;
    static float d1[256], d2[256], x1[256], x2[256], y1[256], dd[256];
    int i, j, same = 1;
    easel_env_init(&e, FS); easel_env_set(&e, 0.002f, 0.01f, 0.2f);
    easel_vactrol_init(&v1, FS); easel_vactrol_init(&v2, FS); easel_vactrol_init(&w1, FS);
    easel_lpg_init(&g1, FS); easel_lpg_init(&g2, FS); easel_lpg_init(&h1, FS);
    easel_lpg_set_mode(&g2, EASEL_LPG_VCA);
    for (i = 0; i < 400; i++) {
        easel_env_gate(&e, (i % 60) < 10, i % 60 == 0);
        easel_env_run(&e, d1, 256);
        for (j = 0; j < 256; j++) { d2[j] = (i / 37) % 2 ? 1.0f : 0.0f; x1[j] = (float)sin(0.031 * (i * 256 + j)); x2[j] = (float)sin(0.047 * (i * 256 + j)); }
        if (i == 150) easel_lpg_set_mode(&g2, EASEL_LPG_LPF);
        memcpy(dd, d1, sizeof dd); memcpy(y1, x1, sizeof y1);
        easel_vactrol_run(&v1, d1, 256); easel_lpg_run(&g1, x1, d1, 256);       /* channel 1, beside channel 2 */
        easel_vactrol_run(&v2, d2, 256); easel_lpg_run(&g2, x2, d2, 256);
        easel_vactrol_run(&w1, dd, 256); easel_lpg_run(&h1, y1, dd, 256);       /* channel 1 alone */
        if (memcmp(x1, y1, sizeof x1)) same = 0;
    }
    TU_CHECK(same, "LPG 1 changes when LPG 2 runs beside it");
    TU_CHECK(v1.l != v2.l || g1.mode != g2.mode, "the two channels must have their own state");
    printf("two LPG channels: channel 1 identical, bit for bit, with and without channel 2 (other drive, other modes)\n");
}

static void t_mixer(void)
{
    static float a[1024], b[1024], o[1024];
    easel_mix_t m; int i, k, land = -1; double mx = 0, step = 0;
    for (i = 0; i < 1024; i++) { a[i] = (float)sin(0.05 * i) * 0.25f; b[i] = (float)sin(0.077 * i + 1.0) * 0.25f; }
    /* unity / mute: channel 1 bit for bit */
    easel_mix_init(&m, 1.0f, 0.0f);
    easel_mix_run(&m, a, b, o, 1024);
    TU_CHECK(!memcmp(a, o, sizeof a), "levels 1 / 0 must give channel 1 exactly");
    /* a ramp: 0 -> 1 in 256 samples, exactly, never jumping more than 1/256 */
    easel_mix_init(&m, 1.0f, 0.0f);
    easel_mix_set(&m, 1.0f, 1.0f);
    for (i = 0; i < 1024; i++) {
        float g0 = m.g[1];
        easel_mix_run(&m, a + i, b + i, o + i, 1);
        if (fabs(m.g[1] - g0) > step) step = fabs(m.g[1] - g0);
        if (land < 0 && m.g[1] == 1.0f) land = i + 1;
    }
    printf("mixer: a level 0 -> 1 lands exactly after %d samples, largest step %.5f (1/256 = %.5f)\n", land, step, 1.0 / 256);
    TU_CHECK(land == 256 && step <= 1.0 / 256 + 1e-7, "ramp");
    /* levels changed every few samples on full-scale noise: |out| <= g1|a| + g2|b| <= 2, finite */
    tu_rng_state = 99u;
    easel_mix_init(&m, 0.0f, 0.0f);
    for (k = 0; k < 4000; k++) {
        for (i = 0; i < 64; i++) { a[i] = (float)(tu_rand01() * 2 - 1); b[i] = (float)(tu_rand01() * 2 - 1); }
        easel_mix_set(&m, (float)tu_rand01(), (float)tu_rand01());
        easel_mix_run(&m, a, b, o, 64);
        for (i = 0; i < 64; i++) { TU_CHECK(isfinite(o[i]), "nan"); if (fabs(o[i]) > mx) mx = fabs(o[i]); }
    }
    TU_CHECK(mx <= 2.0, "bound %g", mx);
    /* the app's headroom: each channel at most 0.25 of full scale -> both at unity at most 0.5 */
    for (i = 0; i < 1024; i++) { a[i] = (i & 1) ? 0.25f : -0.25f; b[i] = a[i]; }
    easel_mix_init(&m, 1.0f, 1.0f); easel_mix_run(&m, a, b, o, 1024);
    mx = 0; for (i = 0; i < 1024; i++) if (fabs(o[i]) > mx) mx = fabs(o[i]);
    printf("mixer: two channels at 0.25 FS in phase, both at unity: peak %.3f FS (%.1f dBFS)\n", mx, tu_db(mx));
    TU_CHECK(mx <= 0.5f, "headroom");
    /* nonsense: NaN levels -> 0, NaN / inf samples -> 0 */
    easel_mix_init(&m, NAN, NAN);
    TU_CHECK(m.g[0] == 0.0f && m.g[1] == 0.0f, "nan levels");
    easel_mix_init(&m, 1.0f, 1.0f);
    a[0] = NAN; b[1] = INFINITY;
    easel_mix_run(&m, a, b, o, 4);
    TU_CHECK(o[0] == 0.0f && o[1] == 0.0f && isfinite(o[2]), "non-finite in");
}

int main(void)
{
    t_mod_output();
    t_two_channels();
    t_mixer();
    if (tu_fail) { printf("mix test FAILED\n"); return 1; }
    printf("mix test ok\n");
    return 0;
}
