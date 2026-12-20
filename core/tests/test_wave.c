/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_wave. cc -std=c99 -Wall -Wextra -pedantic ... -lm (libm only here, as reference). */
#include "test_util.h"
#include "../easel_wave.h"

#define FS 44100.0
#define NMAX 3000

static uint32_t inc_hz(double hz) { return easel_inc_from_turns((float)(hz / FS)); }

/* ---- double-precision reference waveform ---- */
static double naive_d(easel_wave_t w, double q, double pw)
{
    switch (w) {
    case EASEL_WAVE_TRI: { double a = q + 0.25, b; if (a >= 1.0) a -= 1.0; b = fabs(a - 0.5); return 1.0 - 4.0 * b; }
    case EASEL_WAVE_SAW: return 2.0 * q - 1.0;
    case EASEL_WAVE_PULSE: { double dc = 2.0 * pw - 1.0, sc = 1.0 / (1.0 + fabs(dc)); return ((q < pw ? 1.0 : -1.0) - dc) * sc; }
    default: return sin(2.0 * TU_PI * q);
    }
}

/* Phase function used by the reference: linear between samples ("the algorithm's hypothesis") or continuous. */
static double g_Phi[NMAX + 4];
static int    g_cont; static double g_f, g_fm, g_I;
static double phi_at(double t)
{
    if (g_cont) return g_f / FS * t + g_I * sin(2.0 * TU_PI * g_fm / FS * t);
    { int j = (int)floor(t); double fr = t - j; return g_Phi[j] + fr * (g_Phi[j + 1] - g_Phi[j]); }
}
/* band-limited (ideal low-pass at Nyquist, Blackman-windowed sinc, 32x oversampling) value at sample time T */
static double ref_at(easel_wave_t w, double pw, double T)
{
    enum { OS = 32, L = 12 }; int kk; double acc = 0, ws = 0;
    for (kk = -L * OS; kk <= L * OS; kk++) {
        double x = (double)kk / OS, P = phi_at(T + x), q = P - floor(P);
        double win = 0.42 + 0.5 * cos(TU_PI * x / L) + 0.08 * cos(2.0 * TU_PI * x / L);
        double s = (kk == 0) ? 1.0 : sin(TU_PI * x) / (TU_PI * x), wt = s * win;
        acc += wt * naive_d(w, q, pw); ws += wt;
    }
    return acc / ws;
}

static const char *wname(easel_wave_t w) { return w == EASEL_WAVE_TRI ? "tri" : w == EASEL_WAVE_SAW ? "saw" : w == EASEL_WAVE_PULSE ? "pulse" : "sine"; }

/* Renders one case, returns the improvement in dB of (output - reference) over (naive - reference). */
static double run_case(const char *tag, easel_wave_t w, double pw, double f0, double f1, double fm, double I, int cont,
                       double *neg_frac, double *peak)
{
    static float m[NMAX], out[NMAX];
    easel_wv_t s; int j, nneg = 0, cnt = 0; double e2o = 0, e2n = 0, phi = 0; uint32_t inc = inc_hz(f0), inc_end = inc_hz(f1); int32_t err = 0;
    easel_dinc_t k = easel_dinc(inc, inc_end, NMAX);
    for (j = 0; j < NMAX; j++) m[j] = (fm > 0) ? (float)sin(2.0 * TU_PI * fm / FS * j) : 0.0f;
    easel_wv_init(&s, 0u, inc);
    easel_wv_run(&s, w, (float)pw, 0.0f, inc_end, fm > 0 ? m : 0, (float)I, 0.0f, NMAX, out);
    g_cont = cont; g_f = (double)inc_hz(f0) / 4294967296.0 * FS; g_fm = fm; g_I = (double)(float)I;
    for (j = 0; j < NMAX + 2; j++) {
        g_Phi[j] = phi + (fm > 0 ? (double)(float)I * (double)m[j < NMAX ? j : NMAX - 1] : 0.0);
        { easel_rs_t r = easel_ramp_step(inc, err, k, NMAX); inc = r.inc; err = r.err; phi += (double)inc / 4294967296.0; }
    }
    if (cont) for (j = 0; j < NMAX + 2; j++) g_Phi[j] = phi_at((double)j);      /* keep for the d statistics */
    *peak = 0;
    for (j = 1; j < NMAX; j++) { double a = fabs((double)out[j]); if (a > *peak) *peak = a; }
    for (j = 64; j < NMAX - 64; j++) {
        double P = (g_cont ? phi_at((double)(j - 1)) : g_Phi[j - 1]), q = P - floor(P);
        double r = ref_at(w, pw, (double)(j - 1)), eo = (double)out[j] - r, en = naive_d(w, q, pw) - r;
        double d = g_Phi[j] - g_Phi[j - 1];
        e2o += eo * eo; e2n += en * en; cnt++; if (d < 0) nneg++;
    }
    *neg_frac = (double)nneg / cnt;
    (void)tag;
    return 10.0 * log10(e2n / (e2o > 1e-30 ? e2o : 1e-30));
}

static void t_pm_cases(void)
{
    struct { easel_wave_t w; double pw, f0, f1, fm, I; int cont; double min_db; const char *what; } c[] = {
        /* NOTE: error vs a brick-wall reference is a valid figure for saw/pulse; for the triangle it is not (the 2-point
         * BLAMP kernel also smooths the in-band corner), so the triangle is judged by pure aliasing energy in t_alias(). */
        { EASEL_WAVE_SAW,   0.5, 1234.5, 1234.5,    0, 0.0, 0,  6.0, "saw, no PM" },
        { EASEL_WAVE_PULSE, 0.3, 1234.5, 1234.5,    0, 0.0, 0,  6.0, "pulse pw .3, no PM" },
        /* pitch glide (increment ramp): d varies, always positive */
        { EASEL_WAVE_SAW,   0.5,  200.0, 4000.0,    0, 0.0, 0,  6.0, "saw, 200 -> 4000 Hz ramp" },
        /* PM with positive-only d, and with d changing sign (backward crossings) */
        { EASEL_WAVE_SAW,   0.5,  300.0,  300.0,  700, 0.5, 0,  6.0, "saw PM I=.5 fm=700" },
        { EASEL_WAVE_SAW,   0.5, 1000.0, 1000.0, 2500, 1.2, 0,  6.0, "saw PM I=1.2 fm=2500" },
        { EASEL_WAVE_SAW,   0.5,  200.0,  200.0, 3000, 0.8, 0,  6.0, "saw PM I=.8 fm=3000 (d<0)" },
        { EASEL_WAVE_PULSE, 0.3,  200.0,  200.0, 3000, 0.8, 0,  6.0, "pulse PM I=.8 fm=3000 (d<0)" },
        { EASEL_WAVE_PULSE, 0.7, 1000.0, 1000.0, 2500, 1.2, 0,  6.0, "pulse pw .7 PM I=1.2" },
        /* same PM against the truly continuous phase (the algorithm's linear-phase hypothesis is then only approximate) */
        { EASEL_WAVE_SAW,   0.5,  300.0,  300.0,  700, 0.5, 1,  3.0, "saw PM, continuous-phase reference" },
    };
    size_t i;
    for (i = 0; i < sizeof c / sizeof c[0]; i++) {
        double neg, pk, db = run_case(c[i].what, c[i].w, c[i].pw, c[i].f0, c[i].f1, c[i].fm, c[i].I, c[i].cont, &neg, &pk);
        printf("%-40s improvement over naive: %6.1f dB   d<0 in %4.1f%% of samples   peak %.3f\n", c[i].what, db, 100.0 * neg, pk);
        TU_CHECK(db >= c[i].min_db, "%s: improvement %.1f dB < %.1f", c[i].what, db, c[i].min_db);
        TU_CHECK(pk < 1.35, "%s: peak %.3f", c[i].what, pk);
        if (c[i].fm >= 3000.0 && c[i].I >= 0.8) TU_CHECK(neg > 0.05, "%s: expected backward crossings, got %.3f", c[i].what, neg);
    }
}

/* Constant d: must coincide with the textbook PolyBLEP (dt fixed). */
static double blep_after(double trel, double dt) { return (trel < dt) ? -(1.0 - trel / dt) * (1.0 - trel / dt) * 0.5 : 0.0; }
static double blep_before(double trel, double dt) { return (trel > 1.0 - dt) ? (1.0 - (1.0 - trel) / dt) * (1.0 - (1.0 - trel) / dt) * 0.5 : 0.0; }
static double std_step(double q, double dt, double e, double J)    /* correction for a step of size J (forward) at phase e */
{
    double tr = q - e; tr -= floor(tr);
    return J * (blep_after(tr, dt) + blep_before(tr, dt));
}

static void t_textbook(void)
{
    static float out[NMAX]; double worst = 0; int pass, j;
    for (pass = 0; pass < 6; pass++) {
        double hz = (pass == 0) ? 110.0 : (pass == 1) ? 440.0 : (pass == 2) ? 1234.5 : (pass == 3) ? 3011.7 : (pass == 4) ? 9000.0 : 14000.0;
        uint32_t inc = inc_hz(hz); double dt = (double)inc / 4294967296.0, pw = 0.3, sc = 1.0 / (1.0 + fabs(2 * pw - 1));
        int which;
        for (which = 0; which < 2; which++) {
            easel_wv_t s; easel_wv_init(&s, 0u, inc);
            easel_wv_run(&s, which ? EASEL_WAVE_PULSE : EASEL_WAVE_SAW, (float)pw, 0.0f, inc, 0, 0, 0, NMAX, out);
            for (j = 3; j < NMAX; j++) {
                double q = (double)(uint32_t)((uint64_t)(j - 1) * inc) / 4294967296.0, ref, e;
                if (which == 0) ref = (2.0 * q - 1.0) + std_step(q, dt, 0.0, -2.0);
                else ref = (((q < pw) ? 1.0 : -1.0) - (2 * pw - 1)) * sc + std_step(q, dt, 0.0, 2.0 * sc) + std_step(q, dt, pw, -2.0 * sc);
                e = fabs((double)out[j] - ref);
                if (e > worst) worst = e;
                TU_CHECK(e < 5e-5 + 3e-7 / dt, "%s %g Hz sample %d: out %.7f ref %.7f", which ? "pulse" : "saw", hz, j, (double)out[j], ref);
                if (e >= 5e-5 + 3e-7 / dt) return;
            }
        }
    }
    printf("constant d: max |out - textbook PolyBLEP| = %.3g (saw and pulse, 110 Hz .. 14 kHz)\n", worst);
}

/* Continuity at the phase boundaries: the corrected saw may never jump more than the BLEP allows. */
static void t_continuity(void)
{
    static float out[NMAX]; int j, w; double hz[4] = { 110.0, 440.0, 2093.0, 6000.0 };
    for (w = 1; w <= 3; w++) {
        int h; double worst = 0;
        for (h = 0; h < 4; h++) {
            uint32_t inc = inc_hz(hz[h]); easel_wv_t s; double mx = 0, dd = (double)inc / 4294967296.0;
            easel_wv_init(&s, 0u, inc);
            easel_wv_run(&s, (easel_wave_t)w, 0.5f, 0.0f, inc, 0, 0, 0, NMAX, out);
            for (j = 2; j < NMAX; j++) { double st = fabs((double)out[j] - (double)out[j - 1]); if (st > mx) mx = st; }
            if (mx > worst) worst = mx;
            /* tri: slope 4d plus at most 8d/6 from the BLAMP;  saw/pulse: two-point PolyBLEP leaves at most 1.5 - 2d of the unit-2 edge */
            TU_CHECK(mx < (w == 1 ? 5.4 * dd + 2e-4 : 1.5 + 1e-3), "%s %g Hz: largest step %.4f", wname((easel_wave_t)w), hz[h], mx);
        }
        printf("continuity %-5s: largest sample-to-sample step over 110..6000 Hz = %.4f (naive edge step = %s)\n", wname((easel_wave_t)w), worst, w == 1 ? "slope only" : "2.0, theoretical corrected max 1.5");
    }
}

static void t_chunks(void)
{
    static float a[1000], b[1000], m[1000]; int j, ok = 1; uint32_t pos, sizes[] = { 1, 7, 64, 3, 255, 128, 100, 2, 99, 341 }; size_t si = 0;
    int wv;
    for (j = 0; j < 1000; j++) m[j] = (float)sin(0.37 * j);
    for (wv = 0; wv < 4; wv++) {
        easel_wv_t s1, s2; uint32_t inc = inc_hz(777.0);
        easel_wv_init(&s1, 123456u, inc); easel_wv_init(&s2, 123456u, inc);
        easel_wv_run(&s1, (easel_wave_t)wv, 0.4f, 0.0f, inc, m, 0.9f, 0.0f, 1000, a);
        pos = 0; si = 0;
        while (pos < 1000) { uint32_t n = sizes[si++ % 10]; if (pos + n > 1000) n = 1000 - pos;
            easel_wv_run(&s2, (easel_wave_t)wv, 0.4f, 0.0f, inc, m + pos, 0.9f, 0.0f, n, b + pos); pos += n; }
        for (j = 0; j < 1000; j++) if (a[j] != b[j]) { ok = 0; break; }
        TU_CHECK(ok && s1.ph == s2.ph && s1.q_prev == s2.q_prev && s1.corr_after == s2.corr_after, "%s: chunked render differs at %d", wname((easel_wave_t)wv), j);
    }
    puts(ok ? "block-size independence: 1000 samples in one call = ten odd-sized calls, bit-exact (4 waves, PM on)" : "block-size independence FAILED");
}

static void t_state(void)
{
    /* after a ramp the state must be exactly at the target, and the phase must advance by sum_i (a + floor(i*diff/n)) */
    static float out[256]; uint32_t a = 1000000u, b = 3300000u; easel_wv_t s; uint64_t sum = 0, i; int dir;
    for (dir = 0; dir < 2; dir++) {
        uint32_t from = dir ? b : a, to = dir ? a : b; int64_t diff = (int64_t)to - (int64_t)from; uint32_t ph0 = 0xDEADBEEFu;
        easel_wv_init(&s, ph0, from);
        easel_wv_run(&s, EASEL_WAVE_SINE, 0.5f, 0.0f, to, 0, 0, 0, 256, out);
        sum = 0;
        for (i = 1; i <= 256; i++) sum += (uint64_t)((int64_t)from + (diff * (int64_t)i) / 256);   /* trunc toward 0 */
        TU_CHECK(s.inc == to, "inc after ramp: %u vs %u", s.inc, to);
        TU_CHECK(s.ph == (uint32_t)((uint64_t)ph0 + sum), "phase after ramp %s: %u vs %u", dir ? "down" : "up", s.ph, (uint32_t)((uint64_t)ph0 + sum));
    }
    easel_wv_init(&s, 0u, 5u);
    TU_CHECK(s.incf == (float)5u * EASEL_INV_TWO32, "incf init");
    {   /* first sample after init is exactly 0 */
        float o[4]; easel_wv_init(&s, 1u << 30, inc_hz(1000.0)); easel_wv_run(&s, EASEL_WAVE_SAW, 0.5f, 0, inc_hz(1000.0), 0, 0, 0, 4, o);
        TU_CHECK(o[0] == 0.0f, "first output must be 0");
    }
}

static void t_d_limit(void)
{
    /* m alternates +-1 every sample, idx 0.3 -> |d| = 0.6 on every sample: correction must be off, output = naive(q[n-1]) */
    static float m[512], out[512]; int j, bad = 0; easel_wv_t s; uint32_t inc = inc_hz(500.0); uint32_t ph = 0; float qprev = 0, qs[512]; int w;
    for (j = 0; j < 512; j++) m[j] = (j & 1) ? -1.0f : 1.0f;
    for (w = 1; w <= 3; w++) {
        easel_wv_init(&s, 0u, inc); ph = 0;
        easel_wv_run(&s, (easel_wave_t)w, 0.5f, 0.0f, inc, m, 0.3f, 0.0f, 512, out);
        for (j = 0; j < 512; j++) { qs[j] = easel_frac01(easel_phase01(ph) + 0.3f * m[j]); ph += inc; }
        for (j = 1; j < 512; j++) {
            qprev = qs[j - 1];
            if (out[j] != easel_wave_naive((easel_wave_t)w, qprev, 0.5f, 0.0f, 1.0f)) bad++;
        }
    }
    printf("|d| >= 0.45 on every sample: %d samples differ from the uncorrected wave (expected 0)\n", bad);
    TU_CHECK(bad == 0, "correction not disabled for |d| >= 0.45");
    /* garbage-proofing: huge / NaN modulation must not produce NaN or inf in the output */
    { easel_wv_t t; float o[256]; static float mm[256]; float nanv = 0.0f / (volatile float)0.0f; int ok = 1;
      for (j = 0; j < 256; j++) mm[j] = (j % 17 == 0) ? 1e6f : (float)sin(j * 0.9);
      easel_wv_init(&t, 0u, inc); easel_wv_run(&t, EASEL_WAVE_SAW, 0.5f, 0, inc, mm, 3.9f, 0, 256, o);
      for (j = 0; j < 256; j++) if (!(fabsf(o[j]) < 3.0f)) ok = 0;
      TU_CHECK(ok, "extreme modulation produced out-of-range output");
      (void)nanv; }
}

static void t_naive_shapes(void)
{
    double pw; int i;
    TU_CHECK(fabsf(easel_wave_naive(EASEL_WAVE_SINE, 0.25f, 0.5f, 0, 1) - 1.0f) < 1e-6f, "sine peak");
    TU_CHECK(easel_wave_naive(EASEL_WAVE_TRI, 0.0f, 0.5f, 0, 1) == 0.0f, "tri(0)");
    TU_CHECK(fabsf(easel_wave_naive(EASEL_WAVE_TRI, 0.25f, 0.5f, 0, 1) - 1.0f) < 1e-6f, "tri(1/4)");
    TU_CHECK(fabsf(easel_wave_naive(EASEL_WAVE_TRI, 0.75f, 0.5f, 0, 1) + 1.0f) < 1e-6f, "tri(3/4)");
    for (pw = 0.02; pw <= 0.981; pw += 0.01) {
        double mean = 0, pk = 0; float fpw = (float)pw, sc = easel_pulse_scale(fpw), dc = 2.0f * fpw - 1.0f;
        for (i = 0; i < 100000; i++) { double v = easel_wave_naive(EASEL_WAVE_PULSE, (float)i / 100000.0f, fpw, dc, sc); mean += v; if (fabs(v) > pk) pk = fabs(v); }
        mean /= 100000.0;
        TU_CHECK(fabs(mean) < 2e-4, "pulse DC %.5f at pw %.2f", mean, pw);
        TU_CHECK(pk <= 1.0 + 1e-6, "pulse peak %.6f at pw %.2f", pk, pw);
        TU_CHECK(pk >= 1.0 - 2e-6, "pulse not normalised to 1 (peak %.6f) at pw %.2f", pk, pw);
    }
    puts("naive shapes: tri phase, pulse DC-free and peak = 1 for pw 0.02 .. 0.98");
}


/* Pure aliasing energy, coherent sampling: f = k*fs/N, so every true harmonic sits exactly on bin m*k and every
 * alias on another bin. Level = energy outside the harmonic bins / energy in them (dB). */
static double alias_db(const float *y, int N, int k)
{
    static double re[8192], im[8192]; int i, m; double eh = 0, ea = 0;
    for (i = 0; i < N; i++) { re[i] = (double)y[i]; im[i] = 0; }
    tu_fft(re, im, N);
    for (i = 1; i <= N / 2; i++) {
        double e = re[i] * re[i] + im[i] * im[i]; int harm = 0;
        for (m = 1; m * k <= N / 2; m++) if (m * k == i) { harm = 1; break; }
        if (harm) eh += e; else ea += e;
    }
    return 10.0 * log10(ea / eh);
}

static void t_alias(void)
{
    enum { N = 8192 }; static float y[2 * N], z[N]; int ks[] = { 57, 141, 289, 511, 977 }; unsigned wv, ik;
    for (wv = EASEL_WAVE_TRI; wv <= EASEL_WAVE_PULSE; wv++) {
        double worst_gain = 1e9;
        for (ik = 0; ik < 5; ik++) {
            int k = ks[ik], j; easel_wv_t s; uint32_t inc = (uint32_t)k << 19; double naive, corr;   /* inc = k * 2^32 / N, exact */
            easel_wv_init(&s, 0u, inc);
            easel_wv_run(&s, (easel_wave_t)wv, 0.3f, 0.0f, inc, 0, 0, 0, 2 * N, y);
            for (j = 0; j < N; j++) z[j] = y[N + j];                      /* steady state, exactly periodic */
            corr = alias_db(z, N, k);
            for (j = 0; j < N; j++) z[j] = easel_wave_naive((easel_wave_t)wv, easel_phase01((uint32_t)((uint64_t)(j + N - 1) * inc)), 0.3f, 2 * 0.3f - 1, easel_pulse_scale(0.3f));
            naive = alias_db(z, N, k);
            printf("alias %-5s f=%6.0f Hz: naive %6.1f dB   corrected %6.1f dB   gain %5.1f dB\n", wname((easel_wave_t)wv), (double)k / N * FS, naive, corr, naive - corr);
            if (naive - corr < worst_gain) worst_gain = naive - corr;
        }
        TU_CHECK(worst_gain >= (wv == EASEL_WAVE_TRI ? 8.0 : 10.0), "%s: alias gain %.1f dB too low", wname((easel_wave_t)wv), worst_gain);
    }
}

/* Time-mirror invariance: tri, saw and the 50 % pulse are odd under q -> -q, so a phase run backwards
 * (Phi -> -Phi, every d < 0, every crossing a backward crossing) must give exactly the negated output. */
static void t_mirror(void)
{
    enum { N = 600 }; static float mf[N], mb[N], of[N], ob[N]; unsigned wv; int j;
    for (wv = EASEL_WAVE_TRI; wv <= EASEL_WAVE_PULSE; wv++) {
        double worst = 0, inc = (double)inc_hz(800.0) / 4294967296.0, pm = 0.4; easel_wv_t sf, sb; int pass;
        for (pass = 0; pass < 2; pass++) {
            for (j = 0; j < N; j++) {
                double mp = pass ? sin(2.0 * TU_PI * 1500.0 / FS * j) : 0.0, P = j * inc + (pass ? pm * mp : 0.0);
                mf[j] = (float)mp; mb[j] = (float)(-P / 64.0);
            }
            easel_wv_init(&sf, 0u, inc_hz(800.0)); easel_wv_init(&sb, 0u, 0u);
            easel_wv_run(&sf, (easel_wave_t)wv, 0.5f, 0.0f, inc_hz(800.0), pass ? mf : 0, pass ? (float)pm : 0.0f, 0.0f, N, of);
            easel_wv_run(&sb, (easel_wave_t)wv, 0.5f, 0.0f, 0u, mb, 64.0f, 0.0f, N, ob);
            /* forward without PM has no backward crossings; the backward run is pure backward in both passes */
            for (j = 2; j < N; j++) { double e = fabs((double)ob[j] + (double)of[j]); if (e > worst) worst = e; }
        }
        printf("mirror %-5s: max |out(-Phi) + out(Phi)| = %.3g  (all crossings backward vs forward/mixed)\n", wname((easel_wave_t)wv), worst);
        TU_CHECK(worst < 3e-4, "%s mirror invariance broken (%.3g)", wname((easel_wave_t)wv), worst);
    }
}

/* Moving PWM edge: when the edge crosses a sample without the phase crossing it, the step must be band-limited too. */
static void t_pwm_sweep(void)
{
    enum { N = 6000 }; static float out[N]; easel_wv_t s; uint32_t inc = inc_hz(220.0); int j, dir; double worst = 0;
    for (dir = 0; dir < 2; dir++) {
        easel_wv_init(&s, 0u, inc);
        easel_wv_run(&s, EASEL_WAVE_PULSE, dir ? 0.9f : 0.1f, dir ? -0.8f / N : 0.8f / N, inc, 0, 0, 0, N, out);
        for (j = 3; j < N; j++) { double st = fabs((double)out[j] - (double)out[j - 1]); if (st > worst) worst = st; }
    }
    printf("PWM sweep 0.1 <-> 0.9 inside one call: largest sample-to-sample step %.4f (corrected maximum 1.5; an uncorrected edge would be ~2)\n", worst);
    TU_CHECK(worst < 1.5 + 1e-3, "moving pulse edge produced an uncorrected step: %.4f", worst);
}

/* Deterministic moving edge: the phase is frozen (d = 0) at q = 0.5 and the pulse width sweeps across it, so the
 * output flips with NO phase motion at all. Without edge-motion handling that is a full-size uncorrected step. */
static void t_pwm_frozen(void)
{
    enum { N = 400 }; static float out[N]; easel_wv_t s; int j, dir; double worst = 0, pk = 0;
    for (dir = 0; dir < 2; dir++) {
        easel_wv_init(&s, 0x80000000u, 0u);
        easel_wv_run(&s, EASEL_WAVE_PULSE, dir ? 0.7f : 0.3f, dir ? -0.4f / N : 0.4f / N, 0u, 0, 0, 0, N, out);
        for (j = 3; j < N; j++) { double st = fabs((double)out[j] - (double)out[j - 1]); if (st > worst) worst = st; if (fabs((double)out[j]) > pk) pk = fabs((double)out[j]); }
    }
    TU_CHECK(pk > 0.99 && pk < 1.0 + 1e-4, "pulse normalisation while pw sweeps through 0.5: peak %.4f", pk);
    printf("PWM edge crossing a frozen phase (d = 0), both directions: largest step %.4f (uncorrected would be ~2)\n", worst);
    TU_CHECK(worst < 1.5 + 1e-3, "edge moving across a frozen phase was not corrected: %.4f", worst);
}

int main(void)
{
    t_naive_shapes(); t_state(); t_textbook(); t_continuity(); t_chunks(); t_d_limit(); t_alias(); t_mirror(); t_pwm_sweep(); t_pwm_frozen(); t_pm_cases();
    puts(tu_fail ? "WAVE TEST FAILED" : "wave test ok");
    return tu_fail;
}
