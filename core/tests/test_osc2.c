/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_cx's oscillator controls as the app now uses them: the four main waves and pulse width, the
 * modulation oscillator's wave (cross-faded), its free frequency (sub-audio to audio) and its ratio mode, pitch and
 * timbre modulation from it. libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_osc2.c core/easel_cx.c core/easel_wave.c -lm */
#include <string.h>
#include "test_util.h"
#include "../easel_cx.h"

#define FS 44100.0f
#define LONG (44100 * 160)
static easel_cx_t c, d;
static float out[LONG], mod[LONG], out2[LONG];

static void base(easel_cx_params_t *p, float hz)
{
    easel_cx_params_default(p);
    p->pitch_hz = hz;
}

static void render(easel_cx_t *x, easel_cx_params_t *p, float *o, float *m, uint32_t n, int init)
{
    uint32_t i;
    if (init) easel_cx_init(x, FS);
    for (i = 0; i < n; i += 256) {
        uint32_t k = n - i < 256 ? n - i : 256;
        easel_cx_set(x, p);
        easel_cx_render_mod(x, o + i, m ? m + i : 0, k);
    }
}

static double zc_freq(const float *x, uint32_t a, uint32_t n)   /* upward zero crossings, interpolated */
{
    double first = -1, last = -1; uint32_t i, k = 0;
    for (i = a + 1; i < a + n; i++)
        if (x[i - 1] < 0 && x[i] >= 0) {
            double t = i - 1 + (-x[i - 1]) / (x[i] - x[i - 1]);
            if (first < 0) first = t;
            last = t; k++;
        }
    return k >= 2 ? (k - 1) * FS / (last - first) : 0;
}

static void t_free_frequency(void)
{
    static const float F[] = {0.02f, 0.5f, 7.3f, 220.0f, 1234.5f, 4999.0f};
    easel_cx_params_t p; uint32_t k; double worst = 0;
    for (k = 0; k < 6; k++) {
        uint32_t n = F[k] < 0.1f ? LONG : (F[k] < 2.0f ? 44100 * 16 : 44100 * 4);   /* several periods */
        double f;
        base(&p, 220.0f); p.mod_track = 0u; p.mod_hz = F[k];
        render(&c, &p, out, mod, n, 1);
        f = zc_freq(mod, 0, n);
        if (fabs(f / F[k] - 1) > worst) worst = fabs(f / F[k] - 1);
        TU_CHECK(fabs(f / F[k] - 1) < 2e-4, "free %g Hz: measured %g", F[k], f);
    }
    printf("modulator, free: 0.02 / 0.5 / 7.3 / 220 / 1234.5 / 4999 Hz, worst frequency error %.1e (0.02 Hz over 160 s)\n", worst);
    /* the clamps: below 0.02 Hz and above 5000 Hz */
    base(&p, 220.0f); p.mod_track = 0u; p.mod_hz = 0.0f; easel_cx_set(&c, &p);
    TU_CHECK(c.p.mod_hz == 0.02f, "mod_hz 0 -> 0.02");
    p.mod_hz = 1e6f; easel_cx_set(&c, &p); TU_CHECK(c.p.mod_hz == 5000.0f, "mod_hz 1e6 -> 5000");
}

static void t_mod_wave_xfade_and_mode(void)
{
    easel_cx_params_t p; uint32_t i, j; double worst = 0, slope = 2 * TU_PI * 220.0 / FS;
    static const easel_wave_t W[] = {EASEL_WAVE_SINE, EASEL_WAVE_TRI, EASEL_WAVE_SINE, EASEL_WAVE_TRI};
    /* sine <-> triangle, changed at 50 points: the modulator never steps beyond the sine's own slope */
    base(&p, 220.0f); p.mod_track = 0u; p.mod_hz = 220.0f;
    easel_cx_init(&c, FS);
    for (i = 0; i < 200; i++) {
        if (i % 4 == 2) p.mod_wave = W[(i / 4) % 4];
        easel_cx_set(&c, &p);
        easel_cx_render_mod(&c, out + i * 256, mod + i * 256, 256);
    }
    for (j = 1; j < 200 * 256; j++) if (fabs(mod[j] - mod[j - 1]) > worst) worst = fabs(mod[j] - mod[j - 1]);
    printf("modulator wave changed sine <-> triangle 50 times: largest step %.4f (a 220 Hz sine's slope %.4f)\n", worst, slope);
    TU_CHECK(worst <= 1.05 * slope, "a step on a modulator wave change: %g", worst);
    /* the same changes with the cross-fade switched off (the test reaches into the state): this test sees the steps */
    {
        double raw = 0;
        base(&p, 220.0f); p.mod_track = 0u; p.mod_hz = 220.0f;
        easel_cx_init(&c, FS);
        for (i = 0; i < 200; i++) {
            if (i % 4 == 2) p.mod_wave = W[(i / 4) % 4];
            easel_cx_set(&c, &p);
            if (c.cur_valid) c.mod_wave_cur = c.p.mod_wave;   /* the new wave at once: no fade */
            easel_cx_render_mod(&c, out + i * 256, mod + i * 256, 256);
        }
        for (j = 1; j < 200 * 256; j++) if (fabs(mod[j] - mod[j - 1]) > raw) raw = fabs(mod[j] - mod[j - 1]);
        printf("  (the same without the cross-fade: largest step %.4f)\n", raw);
        TU_CHECK(raw > 3 * slope, "the test must see a hard switch (%g)", raw);
    }
    /* ratio mode <-> free mode, back and forth: the modulator's phase goes on (no step) */
    worst = 0;
    base(&p, 220.0f);
    easel_cx_init(&c, FS);
    for (i = 0; i < 200; i++) {
        p.mod_track = (uint8_t)((i / 10) % 2); p.mod_ratio = 1.5f; p.mod_hz = 97.0f;
        easel_cx_set(&c, &p);
        easel_cx_render_mod(&c, out + i * 256, mod + i * 256, 256);
    }
    for (j = 1; j < 200 * 256; j++) if (fabs(mod[j] - mod[j - 1]) > worst) worst = fabs(mod[j] - mod[j - 1]);
    printf("modulator ratio 1.5 (330 Hz) <-> free 97 Hz, 20 switches: largest step %.4f (330 Hz slope %.4f)\n", worst, 2 * TU_PI * 330 / FS);
    TU_CHECK(worst <= 1.05 * 2 * TU_PI * 330 / FS, "a step on a mode change: %g", worst);
    /* without a wave change the cross-fade never runs: two instances, one told its (same) wave every block */
    base(&p, 330.0f); p.mod_wave = EASEL_WAVE_TRI; p.fm_index = 0.4f;
    render(&c, &p, out, mod, 44100, 1);
    easel_cx_init(&d, FS); easel_cx_set(&d, &p); easel_cx_render_mod(&d, out2, mod + 44100, 44100);
    TU_CHECK(!memcmp(out, out2, 44100 * sizeof out[0]), "no wave change: the output must not depend on the calls");
}

static void t_pitch_mod(void)
{
    easel_cx_params_t p; uint32_t i; double fmin = 1e9, fmax = 0, want_lo = 440.0 * pow(2, -1 / 12.0), want_hi = 440.0 * pow(2, 1 / 12.0);
    /* a 2 Hz sine modulator, pitch depth 1/12 octave: the pitch swings 440 Hz +- 1 semitone, smoothly */
    base(&p, 440.0f); p.mod_track = 0u; p.mod_hz = 2.0f; p.pitch_mod_oct = 1.0f / 12.0f;
    render(&c, &p, out, 0, 44100 * 3, 1);
    for (i = 44100; i + 882 <= 44100 * 3; i += 441) {   /* 20 ms windows, inside what was rendered */
        double f = zc_freq(out, i, 441 * 2);
        if (f > 0 && f < fmin) fmin = f;
        if (f > fmax) fmax = f;
    }
    printf("pitch modulation (2 Hz, 1 semitone): %.2f .. %.2f Hz (expected %.2f .. %.2f)\n", fmin, fmax, want_lo, want_hi);
    TU_CHECK(fabs(1200 * log2(fmin / want_lo)) < 6 && fabs(1200 * log2(fmax / want_hi)) < 6, "vibrato extent off");
    /* a fast modulator (ratio 1: 440 Hz) has no pitch modulation (the core fades it above 30..60 Hz): steady pitch */
    base(&p, 440.0f); p.pitch_mod_oct = 1.0f;
    render(&c, &p, out, 0, 44100, 1);
    { double f = zc_freq(out, 4410, 44100 - 4410);
      TU_CHECK(fabs(f - 440.0) < 0.05, "fast modulator: pitch steady, got %g", f); }
    /* depth 2 octaves (the most), slow modulator: bounded, finite */
    base(&p, 220.0f); p.mod_track = 0u; p.mod_hz = 0.3f; p.pitch_mod_oct = 2.0f; p.mod_wave = EASEL_WAVE_PULSE;
    render(&c, &p, out, 0, 44100 * 4, 1);
    for (i = 0; i < 44100 * 4; i++) TU_CHECK(isfinite(out[i]) && fabs(out[i]) <= 1.0f, "pitch mod 2 oct: %g", out[i]);
}

static void t_timbre_mod(void)
{
    easel_cx_params_t p; uint32_t i, k; double bmin = 1e9, bmax = 0;
    /* timbre: the modulator (1 Hz) drives the fold; the brightness swings at 1 Hz. Without it: steady */
    for (k = 0; k < 2; k++) {
        bmin = 1e9; bmax = 0;
        base(&p, 220.0f); p.mod_track = 0u; p.mod_hz = 1.0f; p.tim_mod = k ? 0.8f : 0.0f; p.fold = 0.1f;
        render(&c, &p, out, 0, 44100 * 2, 1);
        for (i = 4410; i + 2005 < 44100 * 2; i += 441) {   /* 2005 samples: 10 periods of 220 Hz (no window ripple) */
            double s2 = 0, d2 = 0, b; uint32_t j;
            for (j = i; j < i + 2005; j++) { s2 += out[j] * out[j]; d2 += (out[j] - out[j - 1]) * (out[j] - out[j - 1]); }
            b = FS / (2 * TU_PI) * sqrt(d2 / s2);
            if (b < bmin) bmin = b;
            if (b > bmax) bmax = b;
        }
        printf("timbre modulation %s: brightness %.0f .. %.0f Hz\n", k ? "0.8 (1 Hz)" : "0 (fold 0.1 held)", bmin, bmax);
        if (k) TU_CHECK(bmax / bmin > 3, "timbre modulation too weak: %g", bmax / bmin);
        else TU_CHECK(bmax / bmin < 1.05, "no timbre modulation: the brightness must hold (%g)", bmax / bmin);
    }
}

static void t_waves_pw_fuzz(void)
{
    static const char *const N[] = {"sine", "triangle", "saw", "pulse"};
    easel_cx_params_t p; uint32_t w, i, j; double pk, mean;
    for (w = 0; w < 4; w++) {                           /* each main wave: bounded, no DC; pulse with moving PW */
        base(&p, 220.0f); p.wave = (easel_wave_t)w;
        easel_cx_init(&c, FS);
        for (i = 0; i < 172; i++) {
            p.pw = w == 3 ? 0.5f + 0.45f * (float)sin(i * 0.05) : 0.5f;
            easel_cx_set(&c, &p); easel_cx_render(&c, out + i * 256, 256);
        }
        pk = 0; mean = 0;
        for (j = 0; j < 172 * 256; j++) { if (fabs(out[j]) > pk) pk = fabs(out[j]); mean += out[j]; }
        mean /= 172 * 256;
        printf("main %-8s %s: peak %.3f, mean %+.4f\n", N[w], w == 3 ? "(pw 0.05..0.95 moving)" : "", pk, mean);
        TU_CHECK(pk <= 1.0 && fabs(mean) < 0.02, "%s: peak %g mean %g", N[w], pk, mean);
    }
    /* fuzz: every new control at random every block, NaN included */
    tu_rng_state = 808u;
    easel_cx_init(&c, FS);
    for (i = 0; i < 4000; i++) {
        base(&p, (float)(20 + tu_rand01() * 4000));
        p.wave = (easel_wave_t)(tu_rand() % 5); p.mod_wave = (easel_wave_t)(tu_rand() % 5);
        p.mod_track = (uint8_t)(tu_rand() & 1); p.mod_ratio = (float)(tu_rand01() * 20); p.mod_hz = (float)(tu_rand01() * 6000);
        p.pitch_mod_oct = (float)(tu_rand01() * 3); p.tim_mod = (float)(tu_rand01() * 1.5); p.pw = (float)tu_rand01();
        p.fm_index = (float)(tu_rand01() * 2); p.fold = (float)tu_rand01(); p.am_depth = (float)tu_rand01();
        if (i % 97 == 5) { p.mod_hz = NAN; p.pitch_mod_oct = NAN; p.tim_mod = INFINITY; p.pw = NAN; }
        {
            uint32_t n = 1 + tu_rand() % 256;
            easel_cx_set(&c, &p);
            easel_cx_render_mod(&c, out, mod, n);
            for (j = 0; j < n; j++)
                if (!(isfinite(out[j]) && fabs(out[j]) <= 1.0f && isfinite(mod[j]))) { TU_CHECK(0, "fuzz out %g", out[j]); break; }
        }
    }
    printf("fuzz: 4000 blocks of random waves, modes, frequencies, pitch / timbre depths, PW (NaN too): finite, |y| <= 1\n");
}

/* ------------------------------------------------ wave cross-fades: fixed length, independent of the render's split */
typedef struct { uint32_t at; easel_wave_t w, mw; } wchange_t;
static int g_plain;                       /* 1: no PM / fold / AM (the waves' own slopes) */
static const wchange_t CH[] = {   /* main and modulator changes; several inside a running fade (256 samples) */
    {3000, EASEL_WAVE_TRI, EASEL_WAVE_SINE}, {3100, EASEL_WAVE_SAW, EASEL_WAVE_SINE}, {3150, EASEL_WAVE_PULSE, EASEL_WAVE_TRI},
    {3170, EASEL_WAVE_PULSE, EASEL_WAVE_SAW}, {9000, EASEL_WAVE_SINE, EASEL_WAVE_SAW}, {9007, EASEL_WAVE_TRI, EASEL_WAVE_PULSE},
    {9013, EASEL_WAVE_SINE, EASEL_WAVE_SINE}, {20000, EASEL_WAVE_SAW, EASEL_WAVE_TRI}, {20255, EASEL_WAVE_TRI, EASEL_WAVE_TRI},
    {20256, EASEL_WAVE_SINE, EASEL_WAVE_SINE}};
#define NCH (sizeof CH / sizeof CH[0])

/* render n samples: pieces of 256 (aligned) or of 1..300 at random, set() before every piece, the changes on their
 * exact samples. hard: no fade (the test's reference for the fade's end) */
static void render_sched(easel_cx_t *x, float *o, float *m, uint32_t n, int random_pieces, int hard, const wchange_t *ch,
                         uint32_t nch)
{
    easel_cx_params_t p; uint32_t i = 0, k = 0;
    base(&p, 220.0f); p.mod_track = 0u; p.mod_hz = 97.0f;
    if (!g_plain) { p.fm_index = 0.3f; p.fold = 0.2f; p.am_depth = 0.3f; }
    easel_cx_init(x, FS);
    while (i < n) {
        uint32_t len = random_pieces ? 1u + tu_rand() % 300u : 256u - i % 256u, next = k < nch ? ch[k].at : n;
        if (k < nch && i == ch[k].at) { p.wave = ch[k].w; p.mod_wave = ch[k].mw; k++; next = k < nch ? ch[k].at : n; }
        if (i + len > next) len = next - i;
        if (i + len > n) len = n - i;
        easel_cx_set(x, &p);
        if (hard && x->cur_valid) { x->wave_cur = x->p.wave; x->mod_wave_cur = x->p.mod_wave; }
        easel_cx_render_mod(x, o + i, m + i, len);
        i += len;
    }
}

static void t_xfade_blocks(void)
{
    static float o2[44100], m2[44100];
    uint32_t i, r, first_eq; double step = 0, slope = 2 * TU_PI * 220.0 / FS;
    /* 1. the same changes, rendered in 256-sample pieces and in random pieces (5 seeds): bit for bit the same */
    render_sched(&c, out, mod, 30000, 0, 0, CH, NCH);
    for (r = 0; r < 5; r++) {
        tu_rng_state = 1000u + r;
        render_sched(&d, o2, m2, 30000, 1, 0, CH, NCH);
        TU_CHECK(!memcmp(out, o2, 30000 * sizeof out[0]) && !memcmp(mod, m2, 30000 * sizeof mod[0]),
                 "seed %u: the fades depend on the pieces", r);
    }
    printf("wave fades: 10 changes (main and modulator, 7 inside a running fade), 256-sample pieces vs 5 random splits "
           "(1..300): main and modulator outputs bit for bit the same\n");
    /* 2. the length: one change at 5000, against a hard switch. Main wave: the output is the hard switch's from
     * 5000 + 255 on (weights 255/256 .. 1/256, then 0), not before. Modulator's wave: its output from 5000 + 255, the
     * main output one sample later (AM and fold read the modulator one sample late) */
    {
        static const wchange_t mainc[1] = {{5000, EASEL_WAVE_TRI, EASEL_WAVE_SINE}}, modc[1] = {{5000, EASEL_WAVE_SINE, EASEL_WAVE_TRI}};
        uint32_t q, fm = 0;
        for (q = 0; q < 2; q++)
            for (r = 0; r < 3; r++) {
                tu_rng_state = 77u + r;
                render_sched(&c, out, mod, 8000, r > 0, 0, q ? modc : mainc, 1);
                tu_rng_state = 77u + r;
                render_sched(&d, o2, m2, 8000, r > 0, 1, q ? modc : mainc, 1);
                for (first_eq = 8000; first_eq > 0 && out[first_eq - 1] == o2[first_eq - 1]; first_eq--) {}
                for (fm = 8000; fm > 0 && mod[fm - 1] == m2[fm - 1]; fm--) {}
                if (!q) TU_CHECK(first_eq == 5000 + EASEL_CX_XFADE - 1 && fm == 0, "main, %s pieces: ends at %u", r ? "random" : "256", first_eq);
                else TU_CHECK(fm == 5000 + EASEL_CX_XFADE - 1 && first_eq == fm + 1, "modulator, %s pieces: ends at %u / %u",
                              r ? "random" : "256", fm, first_eq);
            }
        printf("wave fade length (256-sample and random pieces): main wave: joins the hard switch at change + %u; "
               "modulator: its output at change + %u, the main output at + %u\n", 255u, fm - 5000, first_eq - 5000);
    }
    /* 3. a burst of changes, sine <-> triangle every 10..60 samples (inside fades): no step, then the last wave */
    {
        static wchange_t burst[40]; uint32_t k, t = 4000;
        for (k = 0; k < 40; k++) { burst[k].at = t; burst[k].w = (k & 1) ? EASEL_WAVE_SINE : EASEL_WAVE_TRI; burst[k].mw = burst[k].w; t += 10 + (k * 7) % 51; }
        g_plain = 1;
        tu_rng_state = 5u;
        render_sched(&c, out, mod, 30000, 1, 0, burst, 40);
        for (i = 1; i < 30000; i++) {
            if (fabs(out[i] - out[i - 1]) > step) step = fabs(out[i] - out[i - 1]);
            if (fabs(mod[i] - mod[i - 1]) > step) step = fabs(mod[i] - mod[i - 1]);
        }
        printf("a burst of 40 changes (main and modulator, sine <-> triangle) in %u samples: largest step %.4f (a sine's %.4f)\n",
               t - 4000, step, slope);
        TU_CHECK(c.wave_cur == EASEL_WAVE_SINE && c.mod_wave_cur == EASEL_WAVE_SINE && c.xf_left == 0 && c.mxf_left == 0,
                 "the last wave (sine) must be running at the end");
        {   /* the same render with no changes at all (sine throughout) differs only up to the burst's last fade */
            static const wchange_t none[1] = {{0, EASEL_WAVE_SINE, EASEL_WAVE_SINE}};
            float maxd = 0; double hard = 0;
            tu_rng_state = 5u;
            render_sched(&d, o2, m2, 30000, 1, 0, none, 1);
            for (i = 20000; i < 30000; i++) if (fabs(out[i] - o2[i]) > maxd) maxd = (float)fabs(out[i] - o2[i]);
            printf("  after the burst: %.1e from a render that never changed wave\n", maxd);
            TU_CHECK(maxd < 1e-6, "the burst must settle to the plain sine (%g)", maxd);
            tu_rng_state = 5u;                    /* the same burst switched hard: what the fades avoid */
            render_sched(&d, o2, m2, 30000, 1, 1, burst, 40);
            for (i = 1; i < 30000; i++) if (fabs(o2[i] - o2[i - 1]) > hard) hard = fabs(o2[i] - o2[i - 1]);
            printf("  (the same burst switched hard: largest step %.4f)\n", hard);
            TU_CHECK(hard > 3 * slope, "the hard burst must show steps (%g)", hard);
        }
    }
    {   /* the reference step: the same sound held on sine, and held on triangle (PM / fold / AM on), no change */
        static const wchange_t s1[1] = {{0, EASEL_WAVE_SINE, EASEL_WAVE_SINE}}, t1[1] = {{0, EASEL_WAVE_TRI, EASEL_WAVE_TRI}};
        double ref = 0; uint32_t q;
        for (q = 0; q < 2; q++) {
            render_sched(&d, o2, m2, 30000, 0, 0, q ? t1 : s1, 1);
            for (i = 1; i < 30000; i++) {
                if (fabs(o2[i] - o2[i - 1]) > ref) ref = fabs(o2[i] - o2[i - 1]);
                if (fabs(m2[i] - m2[i - 1]) > ref) ref = fabs(m2[i] - m2[i - 1]);
            }
        }
        TU_CHECK(step <= 1.1 * ref, "steps in the burst: %g, without changes %g", step, ref);
        printf("  (the same sounds held, sine or triangle, no change: largest step %.4f)\n", ref);
        g_plain = 0;
    }
}

int main(void)
{
    t_xfade_blocks();
    t_free_frequency();
    t_mod_wave_xfade_and_mode();
    t_pitch_mod();
    t_timbre_mod();
    t_waves_pw_fuzz();
    if (tu_fail) { printf("osc2 test FAILED\n"); return 1; }
    printf("osc2 test ok\n");
    return 0;
}
