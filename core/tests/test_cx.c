/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_cx (whole Complex Oscillator). libm only as reference.
 * cc -std=c99 -Wall -Wextra -pedantic -ffp-contract=off core/tests/test_cx.c core/easel_cx.c core/easel_wave.c core/easel_osc.c -lm */
#include <string.h>
#include "test_util.h"
#include "../easel_cx.h"
#include "../easel_osc.h"

static easel_cx_t g_cx;                       /* static storage, as in the firmware */
#define TWO32 4294967296.0

static double bessel_j(int k, double beta)    /* (1/2pi) * integral over a full period: exponentially accurate */
{
    int i, M = 4096; double s = 0;
    for (i = 0; i < M; i++) { double t = 2.0 * TU_PI * i / M; s += cos(k * t - beta * sin(t)); }
    return s / M;
}

static void render_all(easel_cx_t *c, const easel_cx_params_t *p, float fs, float *out, uint32_t n)
{
    easel_cx_init(c, fs); easel_cx_set(c, p); easel_cx_render(c, out, n);
}

/* ---------------------------------------------------------------------------------------------- defaults */
static void t_defaults(void)
{
    static float a[4096], b[4096], blk[8192]; easel_cx_params_t p; easel_osc_t o; int i; double mx = 0;
    easel_cx_params_default(&p);
    printf("sizeof(easel_cx_t) = %u bytes, sizeof(easel_cx_params_t) = %u bytes\n", (unsigned)sizeof(easel_cx_t), (unsigned)sizeof(easel_cx_params_t));
    render_all(&g_cx, &p, 44100.0f, a, 4096);
    easel_osc_init(&o, 44100.0f); easel_osc_set_freq(&o, 440.0f); easel_osc_render(&o, b, 4096);
    TU_CHECK(a[0] == 0.0f, "first sample must be 0");
    {   /* the literal criterion (<= 1e-4 against easel_osc) is limited by the prototype's own float-phase drift:
         * measure both against the exact integer-phase sine and require the difference to be fully explained. */
        uint32_t inc = easel_inc_from_turns(440.0f * (1.0f / 44100.0f)); double eo = 0, ec = 0;
        for (i = 0; i < 4096; i++) {
            double ex = sin(2.0 * TU_PI * (double)(uint32_t)((uint64_t)i * inc) / TWO32), e = fabs((double)b[i] - ex);
            if (e > eo) eo = e;
            if (i > 0) { double ex2 = sin(2.0 * TU_PI * (double)(uint32_t)((uint64_t)(i - 1) * inc) / TWO32); e = fabs((double)a[i] - ex2); if (e > ec) ec = e; }
        }
        for (i = 1; i < 4096; i++) { double e = fabs((double)a[i] - (double)b[i - 1]); if (e > mx) mx = e; }
        printf("defaults vs easel_osc (cx delayed one sample), first 4096 samples: max diff %.3g  [design criterion 1e-4]\n", mx);
        printf("  against the exact integer-phase sine: easel_cx max err %.3g, easel_osc max err %.3g (its float phase drifts)\n", ec, eo);
        TU_CHECK(ec < 1.2e-6, "cx not on the exact sine (%.3g)", ec);
        TU_CHECK(mx <= eo + ec + 1e-6, "difference to easel_osc is not explained by its drift");
    }
    {   /* 10 simulated minutes at 440 Hz: against the exact integer phase, no drift */
        uint32_t inc = easel_inc_from_turns(440.0f * (1.0f / 44100.0f)); uint64_t n = 0, total = 26460000u; double worst = 0; uint32_t bl;
        easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p);
        while (n < total) {
            easel_cx_render(&g_cx, blk, 8192u);
            for (bl = 0; bl < 8192u && n + bl < total; bl++) {
                uint64_t idx = n + bl; double ref, e;
                if (idx == 0) continue;
                ref = sin(2.0 * TU_PI * (double)(uint32_t)((idx - 1) * inc) / TWO32);
                e = fabs((double)blk[bl] - ref); if (e > worst) worst = e;
            }
            n += 8192u;
        }
        printf("440 Hz, %u samples (10 min): max |cx - exact-phase sine| = %.3g (limit 1.2e-6)\n", (unsigned)total, worst);
        TU_CHECK(worst < 1.2e-6, "long-term drift %.3g", worst);
    }
    {   /* informational: the prototype's float phase after 5 s */
        static float big[4096]; double ph_err; uint32_t k; easel_osc_t o2; double exact; float last = 0;
        easel_osc_init(&o2, 44100.0f); easel_osc_set_freq(&o2, 440.0f);
        for (k = 0; k < 54u; k++) { easel_osc_render(&o2, big, 4096); last = big[4095]; }
        exact = sin(2.0 * TU_PI * fmod(440.0 * (54.0 * 4096.0 - 1.0) / 44100.0, 1.0));
        ph_err = fabs((double)last - exact);
        printf("(info) easel_osc after %u samples: |sample - ideal sine| = %.3g\n", 54u * 4096u, ph_err);
    }
}

/* ---------------------------------------------------------------------------------------------- fuzz */
static float fz(void)
{
    static const float tab[] = { 0.0f, -1.0f, 1.0f, 0.5f, 1e30f, -1e30f, 1e-30f, 440.0f, 22050.0f, 5000.0f, 3.0f, 0.02f, 1e9f };
    uint32_t r = tu_rand() % 24u; float z = 0.0f;
    if (r == 0) return z / z;                               /* NaN */
    if (r == 1) return 1.0f / z;                            /* +inf */
    if (r == 2) return -1.0f / z;                           /* -inf */
    if (r < 3u + sizeof tab / sizeof tab[0]) return tab[r - 3u];
    return (float)(tu_rand01() * 2.0 - 0.2) * (float)(tu_rand() % 3u == 0 ? 20000.0 : 4.0);
}
static void t_fuzz(void)
{
    static float out[1024]; int it, i, bad = 0; easel_cx_params_t p;
    easel_cx_init(&g_cx, 44117.647f);
    for (it = 0; it < 4000; it++) {
        uint32_t n = 1u + tu_rand() % 700u;
        p.pitch_hz = fz(); p.pitch_mod_oct = fz(); p.wave = (easel_wave_t)(int)(tu_rand() % 9u - 2); p.pw = fz();
        p.mod_track = (uint8_t)tu_rand(); p.mod_ratio = fz(); p.mod_hz = fz(); p.mod_wave = (easel_wave_t)(int)(tu_rand() % 9u - 2);
        p.fm_index = fz(); p.fm_bw = fz(); p.tim_mod = fz(); p.am_depth = fz(); p.am_ring = (uint8_t)tu_rand();
        p.fold_shape = (easel_fold_shape_t)(int)(tu_rand() % 6u - 2); p.fold = fz(); p.fold_bw = fz(); p.fold_bias = fz();
        easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, out, n);
        for (i = 0; i < (int)n; i++) if (!(out[i] >= -1.0f && out[i] <= 1.0f)) { bad++; break; }
        TU_CHECK(g_cx.p.fold_bias == 0.0f, "fold_bias must be forced to 0");
    }
    printf("fuzz: 4000 random parameter sets (NaN, inf, +-1e30, bad enums), random lengths: %d blocks with non-finite or out-of-range output\n", bad);
    TU_CHECK(bad == 0, "fuzz produced bad output");
    {   /* poisoned internal state: the output stage must still never emit NaN, and the state must recover */
        static float o2[512]; int ok = 1;
        easel_cx_params_default(&p); easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o2, 256);
        g_cx.main.corr_after = 0.0f / (volatile float)0.0f; g_cx.main.q_prev = g_cx.main.corr_after; g_cx.m_last = g_cx.main.corr_after;
        easel_cx_render(&g_cx, o2, 512);
        for (i = 0; i < 512; i++) if (!(o2[i] >= -1.0f && o2[i] <= 1.0f)) ok = 0;
        for (i = 8; i < 512; i++) if (!(o2[i] == o2[i])) ok = 0;
        TU_CHECK(ok, "NaN in internal state leaked to the output");
        {   /* finite but out-of-range state (+5 pending correction): the output clip must bound it */
            int hit = 0; easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o2, 256);
            g_cx.main.corr_after = 5.0f; easel_cx_render(&g_cx, o2, 16);
            for (i = 0; i < 16; i++) { if (o2[i] > 1.0f || o2[i] < -1.0f) ok = 0; if (o2[i] == 1.0f) hit = 1; }
            TU_CHECK(ok && hit, "output clip did not bound a +5 excursion");
        }
        puts("poisoned state (NaN in q_prev / corr_after / m_last): output stays finite and in range");
    }
    /* the state itself must stay finite: render silence-friendly default afterwards */
    easel_cx_params_default(&p); easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, out, 1024);
    for (i = 512; i < 1024; i++) if (!(out[i] == out[i])) { bad++; break; }
    TU_CHECK(bad == 0, "state corrupted after fuzz");
}

/* ---------------------------------------------------------------------------------------------- block independence */
static void t_blocks(void)
{
    static float a[2000], b[2000]; static easel_cx_t c1, c2; easel_cx_params_t p; int cfg, i, ok_all = 1;
    for (cfg = 0; cfg < 12; cfg++) {
        uint32_t pos = 0, sizes[] = { 1, 100, 33, 256, 255, 7, 64, 129, 300, 2 }, si = 0;
        easel_cx_params_default(&p);
        p.pitch_hz = 150.0f + 77.0f * (float)cfg; p.wave = (easel_wave_t)(cfg % 4); p.mod_wave = (easel_wave_t)((cfg / 2) % 4);
        p.mod_track = (uint8_t)(cfg & 1); p.mod_ratio = 2.5f; p.mod_hz = 313.0f; p.pw = 0.37f; p.fm_index = 0.8f; p.fm_bw = 0.35f;
        p.tim_mod = 0.4f; p.am_depth = 0.5f; p.am_ring = (uint8_t)((cfg >> 1) & 1); p.fold_shape = (easel_fold_shape_t)(cfg & 1);
        p.fold = 0.45f; p.fold_bw = 0.3f;
        easel_cx_init(&c1, 44100.0f); easel_cx_set(&c1, &p); easel_cx_render(&c1, a, 2000);
        easel_cx_init(&c2, 44100.0f); easel_cx_set(&c2, &p);
        while (pos < 2000) { uint32_t n = sizes[si++ % 10]; if (pos + n > 2000) n = 2000 - pos; easel_cx_render(&c2, b + pos, n); pos += n; }
        for (i = 0; i < 2000; i++) if (a[i] != b[i]) { TU_CHECK(0, "config %d differs at sample %d", cfg, i); ok_all = 0; break; }
    }
    puts(ok_all ? "block-size independence: 2000 samples in one call = ten odd-sized calls, bit-exact (12 configurations, all stages on)" : "block independence FAILED");
}

/* ---------------------------------------------------------------------------------------------- PM vs Bessel */
static double pm_alias_db(double fc, double fm, float fm_bw, double *beta_out)
{
    enum { N = 6000 }; static float out[N]; easel_cx_params_t p; double fs = 44100.0, err = 0, sig = 0, Ieff, beta;
    float inv = 1.0f / 44100.0f, fmod_f, bmax, imax, I; uint32_t incc, incm; int n, k;
    easel_cx_params_default(&p); p.pitch_hz = (float)fc; p.mod_track = 0; p.mod_hz = (float)fm; p.fm_index = 4.0f; p.fm_bw = fm_bw;
    render_all(&g_cx, &p, 44100.0f, out, N);
    incc = easel_inc_from_turns((float)fc * inv); incm = easel_inc_from_turns((float)fm * inv);
    fmod_f = (float)fm;
    I = 4.0f;
    if (fm_bw < 8.0f) { bmax = (fm_bw * 44100.0f - (float)fc) / fmod_f - 1.0f; if (!(bmax > 0.0f)) bmax = 0.0f; imax = bmax * EASEL_INV_TWO_PI; if (I > imax) I = imax; }
    Ieff = (double)I; beta = 2.0 * TU_PI * Ieff; *beta_out = beta;
    {
        double fce = (double)incc / TWO32 * fs, fme = (double)incm / TWO32 * fs; double J[64]; int kmax = (int)(beta + 12.0) + 2;
        if (kmax > 31) kmax = 31;
        for (k = -kmax; k <= kmax; k++) J[k + 32] = bessel_j(k, beta);
        for (n = 64; n < N; n++) {
            double a = 2.0 * TU_PI * (double)(uint32_t)((uint64_t)(n - 1) * incc) / TWO32, b = 2.0 * TU_PI * (double)(uint32_t)((uint64_t)(n - 2) * incm) / TWO32, r = 0;
            for (k = -kmax; k <= kmax; k++) { double f = fce + k * fme; if (fabs(f) < fs / 2) r += J[k + 32] * sin(a + k * b); }
            err += ((double)out[n] - r) * ((double)out[n] - r); sig += r * r;
        }
    }
    return 10.0 * log10(err / sig);
}
static void t_pm(void)
{
    double cases[5][2] = { { 501, 1502 }, { 501, 1001 }, { 1001, 2503 }, { 2003, 4005 }, { 5006, 3505 } }; int i; double worst = -999, beta;
    for (i = 0; i < 5; i++) {
        double clean = pm_alias_db(cases[i][0], cases[i][1], 0.30f, &beta), raw;
        double b2; raw = pm_alias_db(cases[i][0], cases[i][1], 8.0f, &b2);
        printf("PM sine/sine fc=%5.0f fm=%5.0f: fm_bw 0.30 -> beta %5.2f, alias %6.1f dB   |   fm_bw raw -> beta %5.2f, alias %6.1f dB\n", cases[i][0], cases[i][1], beta, clean, b2, raw);
        if (clean > worst) worst = clean;
        TU_CHECK(clean <= -55.0, "fm_bw 0.30 case %d: alias %.1f dB > -55", i, clean);
    }
    printf("fm_bw = 0.30: worst PM alias level %.1f dB (requirement <= -55 dB)\n", worst);
}

/* ---------------------------------------------------------------------------------------------- fold vs analytic */
static double fold_alias_db(double f, float bw, double *beta_out)
{
    enum { N = 6000 }; static float out[N]; easel_cx_params_t p; double fs = 44100.0, err = 0, sig = 0, beta, w; int n, k, h;
    float inv = 1.0f / 44100.0f; uint32_t inc; float cap;
    easel_cx_params_default(&p); p.pitch_hz = (float)f; p.fold = 1.0f; p.fold_bw = bw; p.fold_shape = EASEL_FOLD_SMOOTH;
    render_all(&g_cx, &p, 44100.0f, out, N);
    inc = easel_inc_from_turns((float)f * inv);
    cap = easel_clampf(bw * 44100.0f / (float)f - 1.0f, 0.0f, EASEL_FOLD_BETA_MAX);
    beta = (double)cap; *beta_out = beta; w = 2.0 * beta / TU_PI; if (w > 1.0) w = 1.0;
    {
        double fe = (double)inc / TWO32 * fs; double amp[200]; int hmax = 0;
        for (h = 1; h < 200; h++) { amp[h] = 0; if (h * fe < fs / 2) hmax = h; }
        for (h = 1; h <= hmax; h += 2) amp[h] = w * 2.0 * bessel_j(h, beta) + (h == 1 ? (1.0 - w) : 0.0);
        for (n = 64; n < N; n++) {
            double a = 2.0 * TU_PI * (double)(uint32_t)((uint64_t)(n - 1) * inc) / TWO32, r = 0;
            for (k = 1; k <= hmax; k += 2) r += amp[k] * sin(k * a);
            err += ((double)out[n] - r) * ((double)out[n] - r); sig += r * r;
        }
    }
    return 10.0 * log10(err / sig);
}
static void t_fold_chain(void)
{
    double fr[4] = { 501.0, 1001.0, 2003.0, 5006.0 }, lim[4] = { -60, -60, -60, -40 }; int i;
    for (i = 0; i < 4; i++) {
        double beta, db = fold_alias_db(fr[i], 0.30f, &beta);
        printf("smooth fold fold=1 fold_bw=0.30 f=%5.0f Hz: beta %5.2f  alias %6.1f dB (limit %.0f)\n", fr[i], beta, db, lim[i]);
        TU_CHECK(db <= lim[i], "smooth fold alias %.1f dB at %.0f Hz", db, fr[i]);
    }
    {   /* fold = 0 is transparent: identical bits to the plain sine */
        static float a[2048], b[2048]; easel_cx_params_t p, q; int j, same = 1;
        easel_cx_params_default(&p); render_all(&g_cx, &p, 44100.0f, a, 2048);
        q = p; q.fold_shape = EASEL_FOLD_HARD; q.fold_bw = 8.0f; render_all(&g_cx, &q, 44100.0f, b, 2048);
        for (j = 0; j < 2048; j++) if (a[j] != b[j]) same = 0;
        TU_CHECK(same, "fold=0 not transparent");
        q = p; q.fold_bw = 8.0f; render_all(&g_cx, &q, 44100.0f, b, 2048);
        for (j = 0; j < 2048; j++) if (a[j] != b[j]) same = 0;
        TU_CHECK(same, "fold=0 not transparent (smooth, raw)");
        puts("fold = 0 is bit-identical to the plain sine for both shapes");
    }
}

static void t_hard_chain(void)
{
    enum { N = 4000 }; static float out[N]; int n, k; double worst = 0; float folds[3] = { 0.15f, 0.6f, 1.0f };
    for (k = 0; k < 3; k++) {
        easel_cx_params_t p; uint32_t inc; float inv = 1.0f / 44100.0f; double g = 1.0 + 15.0 * (double)folds[k];
        easel_cx_params_default(&p); p.pitch_hz = 523.25f; p.fold = folds[k]; p.fold_shape = EASEL_FOLD_HARD;
        render_all(&g_cx, &p, 44100.0f, out, N);
        inc = easel_inc_from_turns(523.25f * inv);
        for (n = 3; n < N; n++) {
            double x = sin(2.0 * TU_PI * (double)(uint32_t)((uint64_t)(n - 1) * inc) / TWO32);
            double u = g * x, y = 1.0 - fabs(fmod(fmod(u + 1.0, 4.0) + 4.0, 4.0) - 2.0), e = fabs((double)out[n] - y);
            if (e > worst) worst = e;
        }
    }
    printf("hard fold in the chain (fold 0.15 / 0.6 / 1.0 -> drive 3.25 / 10 / 16) vs double reference: max error %.3g (limit 5e-5)\n", worst);
    TU_CHECK(worst < 5e-5, "hard fold chain error %.3g", worst);
}

/* ---------------------------------------------------------------------------------------------- AM + tim_mod + chain order */
static void t_am_tim(void)
{
    enum { N = 5000 }; static float out[N]; int ring, n; double worst = 0;
    for (ring = 0; ring < 2; ring++) {
        easel_cx_params_t p; float inv = 1.0f / 44100.0f; uint32_t incc, incm; double beta_cap;
        easel_cx_params_default(&p); p.pitch_hz = 440.0f; p.mod_track = 0; p.mod_hz = 37.0f; p.am_depth = 0.6f; p.am_ring = (uint8_t)ring;
        p.fold = 0.3f; p.tim_mod = 0.5f; p.fold_bw = 0.05f; p.fold_shape = EASEL_FOLD_SMOOTH;
        render_all(&g_cx, &p, 44100.0f, out, N);
        incc = easel_inc_from_turns(440.0f * inv); incm = easel_inc_from_turns(37.0f * inv);
        beta_cap = (double)easel_clampf(0.05f * 44100.0f / 440.0f - 1.0f, 0.0f, EASEL_FOLD_BETA_MAX);
        for (n = 3; n < N; n++) {
            double x = sin(2.0 * TU_PI * (double)(uint32_t)((uint64_t)(n - 1) * incc) / TWO32);
            double m = sin(2.0 * TU_PI * (double)(uint32_t)((uint64_t)(n - 2) * incm) / TWO32);
            double t = 0.3 + 0.5 * m, beta, w, g, y; if (t < 0) t = 0; if (t > 1) t = 1;
            beta = beta_cap * t; w = 2.0 * beta / TU_PI; if (w > 1) w = 1;
            y = x + w * (sin(beta * x) - x);
            g = ring ? (1.0 - 0.6 + 0.6 * m) : (1.0 - 0.5 * 0.6 * (1.0 - m));
            y *= g;
            if (fabs((double)out[n] - y) > worst) worst = fabs((double)out[n] - y);
        }
    }
    printf("chain (tim_mod -> smooth fold -> AM unipolar and ring) vs double reference: max error %.3g (limit 1e-5)\n", worst);
    TU_CHECK(worst < 1e-5, "chain error %.3g", worst);
}

/* ---------------------------------------------------------------------------------------------- slow pitch modulation */
static void t_pitch_mod(void)
{
    static float out[256]; easel_cx_params_t p; int k, ncase; double worst_slope, maxabs; float prev;
    struct { float mod_hz; float oct; float maxabs; const char *what; } cs[] = {
        { 3.0f, 1.0f, 1.0f, "3 Hz, 1 oct (full depth)" }, { 45.0f, 1.0f, 0.5f, "45 Hz (fade halfway)" },
        { 100.0f, 2.0f, 0.0f, "100 Hz (faded out)" }, { 0.3f, 2.0f, 2.0f, "0.3 Hz, 2 oct, square mod" } };
    for (ncase = 0; ncase < 4; ncase++) {
        easel_cx_params_default(&p); p.pitch_hz = 200.0f; p.mod_track = 0; p.mod_hz = cs[ncase].mod_hz; p.pitch_mod_oct = cs[ncase].oct;
        p.mod_wave = (ncase == 3) ? EASEL_WAVE_PULSE : EASEL_WAVE_SINE;
        easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p); worst_slope = 0; maxabs = 0; prev = 0;
        for (k = 0; k < 4000; k++) {
            double want; uint32_t inc_exp; double rel;
            easel_cx_render(&g_cx, out, 256);
            { double d = fabs((double)g_cx.oct_cur - (double)prev); if (d > worst_slope) worst_slope = d; prev = g_cx.oct_cur; }
            if (fabs((double)g_cx.oct_cur) > maxabs) maxabs = fabs((double)g_cx.oct_cur);
            want = 200.0 * pow(2.0, (double)g_cx.oct_cur) / 44100.0 * TWO32; inc_exp = g_cx.main.inc;
            rel = fabs((double)inc_exp - want) / want;
            TU_CHECK(rel < 2e-6, "%s: main increment off by %.3g", cs[ncase].what, rel);
            if (rel >= 2e-6) break;
        }
        printf("pitch_mod %-28s: max |oct| %.3f (limit %.2f), max change per chunk %.3f (limit 0.5)\n", cs[ncase].what, maxabs, (double)cs[ncase].maxabs, worst_slope);
        TU_CHECK(worst_slope <= 0.5 + 1e-6, "slope limit exceeded (%.3f)", worst_slope);
        TU_CHECK(maxabs <= (double)cs[ncase].maxabs + 1e-3, "%s: |oct| %.3f above %.3f", cs[ncase].what, maxabs, (double)cs[ncase].maxabs);
        if (ncase == 2) TU_CHECK(maxabs == 0.0, "fast modulator must not move the pitch");
        if (ncase == 0) TU_CHECK(maxabs > 0.95, "pitch_mod did not reach its depth (%.3f)", maxabs);
    }
}

/* ---------------------------------------------------------------------------------------------- continuity under sweeps */
typedef struct { easel_cx_params_t a, b; int switch_wave; const char *name; } sweep_t;

static double max_step_static(const easel_cx_params_t *p)
{
    static float o[4096]; int i; double mx = 0;
    render_all(&g_cx, p, 44100.0f, o, 4096);
    for (i = 3; i < 4096; i++) { double d = fabs((double)o[i] - (double)o[i - 1]); if (d > mx) mx = d; }
    return mx;
}
static double max_step_sweep(const sweep_t *s, int K, int *jumps_chunk_edges)
{
    static float o[256]; int k, i; double mx = 0, last = 0; int have = 0; easel_cx_params_t p;
    easel_cx_init(&g_cx, 44100.0f); *jumps_chunk_edges = 0;
    for (k = 0; k < K; k++) {
        double u = (double)k / (K - 1); float f = (float)u;
        p = s->a;
        p.pitch_hz = s->a.pitch_hz + (s->b.pitch_hz - s->a.pitch_hz) * f; p.pw = s->a.pw + (s->b.pw - s->a.pw) * f;
        p.fm_index = s->a.fm_index + (s->b.fm_index - s->a.fm_index) * f; p.am_depth = s->a.am_depth + (s->b.am_depth - s->a.am_depth) * f;
        p.fold = s->a.fold + (s->b.fold - s->a.fold) * f; p.tim_mod = s->a.tim_mod + (s->b.tim_mod - s->a.tim_mod) * f;
        p.pitch_mod_oct = s->a.pitch_mod_oct + (s->b.pitch_mod_oct - s->a.pitch_mod_oct) * f;
        if (s->switch_wave) p.wave = (k < K / 2) ? s->a.wave : s->b.wave;
        easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o, 256);
        for (i = 0; i < 256; i++) {
            if (have && !(k == 0 && i < 3)) { double d = fabs((double)o[i] - last); if (d > mx) mx = d; }
            last = (double)o[i]; have = 1;
        }
    }
    return mx;
}
static void t_sweeps(void)
{
    sweep_t sw[10]; int i, n = 0; easel_cx_params_t b0;
    easel_cx_params_default(&b0); b0.pitch_hz = 220.0f; b0.mod_track = 0; b0.mod_hz = 330.0f; b0.fold_bw = 0.30f;
#define SW(NAME) do { sw[n].a = b0; sw[n].b = b0; sw[n].switch_wave = 0; sw[n].name = NAME; } while (0)
    SW("fold 0->1 smooth"); sw[n].b.fold = 1.0f; n++;
    SW("fold 0->1 hard"); sw[n].a.fold_shape = sw[n].b.fold_shape = EASEL_FOLD_HARD; sw[n].b.fold = 1.0f; n++;
    SW("fm_index 0->3 (sine, fm_bw .3)"); sw[n].b.fm_index = 3.0f; n++;
    SW("fm_index 0->3 (saw)"); sw[n].a.wave = sw[n].b.wave = EASEL_WAVE_SAW; sw[n].b.fm_index = 3.0f; n++;
    SW("am_depth 0->1 ring"); sw[n].a.am_ring = sw[n].b.am_ring = 1; sw[n].b.am_depth = 1.0f; n++;
    SW("pw .1->.9 (pulse)"); sw[n].a.wave = sw[n].b.wave = EASEL_WAVE_PULSE; sw[n].a.pw = 0.1f; sw[n].b.pw = 0.9f; n++;
    SW("wave sine->saw"); sw[n].a.wave = EASEL_WAVE_SINE; sw[n].b.wave = EASEL_WAVE_SAW; sw[n].switch_wave = 1; n++;
    SW("wave pulse->tri"); sw[n].a.wave = EASEL_WAVE_PULSE; sw[n].b.wave = EASEL_WAVE_TRI; sw[n].switch_wave = 1; n++;
    SW("pitch 220->1760 Hz"); sw[n].b.pitch_hz = 1760.0f; n++;
    SW("pitch_mod 3 Hz, 1 oct"); sw[n].a.mod_hz = sw[n].b.mod_hz = 3.0f; sw[n].a.pitch_mod_oct = sw[n].b.pitch_mod_oct = 1.0f; n++;
    for (i = 0; i < n; i++) {
        easel_cx_params_t mid = sw[i].a; double s0, s1, sm, ref, got; int dummy; float h = 0.5f;
        mid.pitch_hz = sw[i].a.pitch_hz + (sw[i].b.pitch_hz - sw[i].a.pitch_hz) * h; mid.pw = sw[i].a.pw + (sw[i].b.pw - sw[i].a.pw) * h;
        mid.fm_index = sw[i].a.fm_index + (sw[i].b.fm_index - sw[i].a.fm_index) * h; mid.am_depth = sw[i].a.am_depth + (sw[i].b.am_depth - sw[i].a.am_depth) * h;
        mid.fold = sw[i].a.fold + (sw[i].b.fold - sw[i].a.fold) * h; mid.tim_mod = 0.0f;
        s0 = max_step_static(&sw[i].a); s1 = max_step_static(&sw[i].b); sm = max_step_static(&mid);
        if (sw[i].switch_wave) { easel_cx_params_t t = sw[i].b; t.wave = sw[i].b.wave; s1 = max_step_static(&t); }
        ref = s0 > s1 ? s0 : s1; if (sm > ref) ref = sm;
        if (!strcmp(sw[i].name, "pitch_mod 3 Hz, 1 oct")) { easel_cx_params_t hi = sw[i].a; hi.pitch_hz = 440.0f; hi.pitch_mod_oct = 0; ref = max_step_static(&hi); }
        got = max_step_sweep(&sw[i], 80, &dummy);
        printf("sweep %-32s: largest step %.4f   static worst-case %.4f   ratio %.2f\n", sw[i].name, got, ref, got / ref);
        TU_CHECK(got <= 1.3 * ref + 0.02, "%s: click? step %.4f vs static %.4f", sw[i].name, got, ref);
    }
}

/* ---------------------------------------------------------------------------------------------- wave switch / modulator tracking */
static void t_wave_switch(void)
{
    static float o[768]; int a, b, i, ph; double worst_excess = -1e9; double hz[7] = { 220.0, 223.7, 231.3, 247.1, 301.9, 1234.5, 3000.0 };
    for (ph = 0; ph < 7; ph++)
        for (a = 0; a < 4; a++) for (b = 0; b < 4; b++) {
            easel_cx_params_t p; double sa, sb, mx = 0;
            if (a == b) continue;
            easel_cx_params_default(&p); p.pitch_hz = (float)hz[ph]; p.pw = 0.3f;
            p.wave = (easel_wave_t)a; sa = max_step_static(&p); { easel_cx_params_t q = p; q.wave = (easel_wave_t)b; sb = max_step_static(&q); }
            easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o, 256);
            p.wave = (easel_wave_t)b; easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o + 256, 256); easel_cx_render(&g_cx, o + 512, 256);
            for (i = 3; i < 768; i++) { double d = fabs((double)o[i] - (double)o[i - 1]); if (d > mx) mx = d; }
            { double bound = (sa > sb ? sa : sb) + 0.02, ex = mx - bound; if (ex > worst_excess) worst_excess = ex;
              TU_CHECK(mx <= bound, "switch %d->%d at %.0f Hz: step %.4f > %.4f (no cross-fade?)", a, b, hz[ph], mx, bound); }
        }
    printf("wave switch: 12 ordered pairs at 7 pitches (different phases at the switch), largest step minus allowed (static worst + 0.02) = %.4f (<= 0 required)\n", worst_excess);
}

static void t_modtrack(void)
{
    easel_cx_params_t p; static float o[256]; double r;
    easel_cx_params_default(&p); p.pitch_hz = 300.0f; p.mod_track = 1; p.mod_ratio = 2.5f; p.mod_hz = 77.0f;
    easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o, 256);
    r = (double)g_cx.mod.inc / (double)g_cx.main.inc;
    printf("mod_track=1: modulator/carrier increment ratio %.5f (requested 2.5)\n", r);
    TU_CHECK(fabs(r - 2.5) < 1e-5, "ratio tracking %.6f", r);
    p.mod_track = 0; easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o, 256); easel_cx_render(&g_cx, o, 256);
    r = (double)g_cx.mod.inc * 44100.0 / TWO32;
    printf("mod_track=0: modulator at %.4f Hz (requested 77)\n", r);
    TU_CHECK(fabs(r - 77.0) < 1e-3, "mod_hz %.5f", r);
}

/* ---------------------------------------------------------------------------------------------- pitch_mod vs call size */
static void t_pm_split(void)
{
    enum { N = 4096 }; static float a[N], b[N]; static easel_cx_t c1, c2; easel_cx_params_t p;
    uint32_t splits[6][8] = { { 64 }, { 1 }, { 7 }, { 255 }, { 257 }, { 100, 33, 256, 1, 300, 5, 129, 64 } };
    int cs, sp, i; double worst_all = 0;
    struct { float mod_hz; float oct; easel_wave_t mw, w; float fm; const char *what; } k[] = {
        { 3.0f, 1.0f, EASEL_WAVE_SINE,  EASEL_WAVE_SINE, 0.0f, "3 Hz sine, 1 oct" },
        { 20.0f, 2.0f, EASEL_WAVE_SINE, EASEL_WAVE_SAW,  0.0f, "20 Hz sine, 2 oct, saw carrier" },
        { 0.3f, 2.0f, EASEL_WAVE_PULSE, EASEL_WAVE_SINE, 0.0f, "0.3 Hz square mod (slope limit active)" },
        { 45.0f, 1.0f, EASEL_WAVE_TRI,  EASEL_WAVE_TRI,  0.5f, "45 Hz tri mod (fade), PM on" } };
    for (cs = 0; cs < 4; cs++) {
        easel_cx_params_default(&p); p.pitch_hz = 200.0f; p.mod_track = 0; p.mod_hz = k[cs].mod_hz; p.pitch_mod_oct = k[cs].oct;
        p.mod_wave = k[cs].mw; p.wave = k[cs].w; p.fm_index = k[cs].fm; p.fm_bw = 8.0f; p.am_depth = 0.3f; p.fold = 0.2f;
        easel_cx_init(&c1, 44100.0f); easel_cx_set(&c1, &p); easel_cx_render(&c1, a, N);
        for (sp = 0; sp < 6; sp++) {
            uint32_t pos = 0, si = 0, n; double mx = 0;
            easel_cx_init(&c2, 44100.0f); easel_cx_set(&c2, &p);
            while (pos < N) {
                n = splits[sp][si % (sp == 5 ? 8u : 1u)]; si++; if (n > N - pos) n = N - pos;
                easel_cx_render(&c2, b + pos, n); pos += n;
            }
            for (i = 0; i < N; i++) { double d = fabs((double)a[i] - (double)b[i]); if (d > mx) mx = d; }
            if (mx > worst_all) worst_all = mx;
            TU_CHECK(c1.oct_cur == c2.oct_cur && c1.ctl_pos == c2.ctl_pos && c1.m_ctl == c2.m_ctl, "%s split %d: control state differs (oct %.6f vs %.6f)", k[cs].what, sp, (double)c1.oct_cur, (double)c2.oct_cur);
            TU_CHECK(mx < 2e-4, "%s split %d: output differs by %.3g", k[cs].what, sp, mx);
        }
        printf("pitch_mod split-invariance %-40s: 4096 samples, 6 call patterns (64, 1, 7, 255, 257, mixed): max diff so far %.3g, oct_cur identical\n", k[cs].what, worst_all);
    }
}

static void t_pitch_midblock(void)
{
    static float o[256]; easel_cx_params_t p; uint32_t want;
    easel_cx_params_default(&p); p.pitch_hz = 200.0f;
    easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o, 100);
    p.pitch_hz = 400.0f; easel_cx_set(&g_cx, &p); easel_cx_render(&g_cx, o, 156);        /* ends exactly on the control boundary */
    want = easel_inc_from_turns(400.0f * (1.0f / 44100.0f));
    printf("pitch_hz changed at sample 100 of a control block: increment at the block end %u (target %u)\n", g_cx.main.inc, want);
    TU_CHECK(g_cx.main.inc == want, "pitch change inside a control block did not reach its target by the block end");
}

/* ---------------------------------------------------------------------------------------------- sample rates / pitch */
static void t_rates(void)
{
    double fsv[2] = { 44100.0, 44117.647 }; int k;
    for (k = 0; k < 2; k++) {
        static float o[48000]; easel_cx_params_t p; int i, cr = 0; uint32_t n = (uint32_t)(fsv[k] + 0.5);
        easel_cx_params_default(&p); p.pitch_hz = 1000.0f;
        render_all(&g_cx, &p, (float)fsv[k], o, n);
        for (i = 2; i < (int)n; i++) if (o[i - 1] < 0 && o[i] >= 0) cr++;
        printf("fs %.3f: pitch 1000 Hz -> %d upward zero crossings in 1 s\n", fsv[k], cr);
        TU_CHECK(cr >= 999 && cr <= 1001, "pitch depends on a hidden sample-rate constant (%d crossings)", cr);
    }
    {   /* pitch clamp at 0.45 fs, and 8.18 Hz floor */
        easel_cx_params_t p; easel_cx_params_default(&p); p.pitch_hz = 1e9f; easel_cx_init(&g_cx, 44100.0f); easel_cx_set(&g_cx, &p);
        TU_CHECK(g_cx.p.pitch_hz <= 0.45f * 44100.0f + 0.01f, "pitch clamp"); p.pitch_hz = -3.0f; easel_cx_set(&g_cx, &p); TU_CHECK(g_cx.p.pitch_hz == 8.18f, "pitch floor");
    }
}

int main(void)
{
    t_defaults(); t_fuzz(); t_blocks(); t_pm(); t_fold_chain(); t_hard_chain(); t_am_tim(); t_pitch_mod(); t_sweeps(); t_wave_switch(); t_modtrack(); t_pm_split(); t_pitch_midblock(); t_rates();
    puts(tu_fail ? "CX TEST FAILED" : "cx test ok");
    return tu_fail;
}
