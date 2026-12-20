/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_math.h and easel_fold.h. cc -std=c99 -Wall -Wextra -pedantic */
#include "test_util.h"
#include "../easel_math.h"
#include "../easel_fold.h"

static void t_frac_floor(void)
{
    double x; long bad_range = 0, bad_floor = 0; double maxerr = 0;
    for (x = -4.0; x < 5.0; x += 1.0 / 4093.0) {
        float f = (float)x, fr = easel_frac01(f);
        if (!(fr >= 0.0f && fr < 1.0f)) bad_range++;
        if (easel_floor_s(f) != floorf(f)) bad_floor++;
        { double e = fabs((double)fr - ((double)f - floor((double)f))); if (e > maxerr && e < 0.5) maxerr = e; }
    }
    /* tiny negative inputs: x - floor(x) rounds to 1.0f, must map to 0 */
    { float tiny[4] = { -1e-9f, -1e-12f, -5e-8f, -1e-30f }; int i;
      for (i = 0; i < 4; i++) { float fr = easel_frac01(tiny[i]); TU_CHECK(fr >= 0.0f && fr < 1.0f, "frac01(%g) = %.9g out of range", (double)tiny[i], (double)fr); } }
    /* exact integers and exactness for [0,1) */
    TU_CHECK(easel_frac01(3.0f) == 0.0f && easel_frac01(-2.0f) == 0.0f, "frac of integers");
    TU_CHECK(easel_frac01(0.123456f) == 0.123456f, "frac must be exact on [0,1)");
    printf("frac01/floor_s over (-4,5): out-of-range %ld, floor mismatches %ld, max err %.3g\n", bad_range, bad_floor, maxerr);
    TU_CHECK(bad_range == 0, "frac01 left [0,1)");
    TU_CHECK(bad_floor == 0, "floor_s mismatches");
    TU_CHECK(maxerr < 1e-6, "frac01 error");
}

static void t_phase01(void)
{
    uint32_t i; long bad = 0; float prev = -1.0f;
    for (i = 0; i < 20000u; i++) {
        uint32_t ph = i * 214748u + (tu_rand() & 0x1FFu);
        float f = easel_phase01(ph);
        double ref = (double)(ph >> 9) / 8388608.0;
        if (!(f >= 0.0f && f < 1.0f) || (double)f != ref) bad++;
    }
    for (i = 0; i < 4096u; i++) { float f = easel_phase01(i << 20); if (f < prev) bad++; prev = f; }
    TU_CHECK(easel_phase01(0u) == 0.0f, "phase01(0)");
    TU_CHECK(easel_phase01(0xFFFFFFFFu) < 1.0f, "phase01(max) < 1");
    printf("phase01: %ld mismatches\n", bad);
    TU_CHECK(bad == 0, "phase01 exactness / monotonicity");
}

static void t_sin_exp2(void)
{
    double maxe = 0, maxr = 0; long i;
    for (i = -2000000; i <= 2000000; i++) {
        float t = (float)i / 500000.0f;                   /* [-4, 4] turns */
        double e = fabs((double)easel_sin_c(t) - sin(2.0 * TU_PI * (double)t));
        if (e > maxe) maxe = e;
    }
    printf("sin_c max abs error vs libm over +-4 turns: %.3g\n", maxe);
    TU_CHECK(maxe < 3e-7, "sin_c error %.3g", maxe);
    TU_CHECK(easel_sin_c(0.0f) == 0.0f, "sin_c(0)");
    for (i = -100000; i <= 100000; i++) {
        float x = (float)i / 3000.0f;                     /* [-33, 33] */
        double ref = pow(2.0, (double)x), r = fabs((double)easel_exp2f(x) / ref - 1.0);
        if (r > maxr) maxr = r;
    }
    for (i = -20; i <= 20; i++) TU_CHECK(easel_exp2f((float)i) == (float)ldexp(1.0, (int)i), "exp2 not exact on %ld", i);
    printf("exp2 max rel error: %.3g\n", maxr);
    TU_CHECK(maxr < 3e-7, "exp2 error %.3g", maxr);
    { float nanv = 0.0f / (volatile float)0.0f; float v = easel_exp2f(nanv); TU_CHECK(v == v && v > 0.0f, "exp2(NaN) must be finite"); }
    TU_CHECK(easel_exp2f(1e30f) < 1e38f && easel_exp2f(-1e30f) > 0.0f, "exp2 clamp");
}

static void t_inc(void)
{
    double fs[2] = { 44100.0, 44117.647 }; int k; double worst = 0;
    for (k = 0; k < 2; k++) {
        float inv = (float)(1.0 / fs[k]); double hz;
        for (hz = 8.18; hz < 0.449 * fs[k]; hz *= 1.01) {
            uint32_t inc = easel_inc_from_turns((float)hz * inv);
            double ideal = hz / fs[k] * 4294967296.0, rel = fabs((double)inc - ideal) / ideal;
            if (rel > worst) worst = rel;
        }
    }
    printf("hz->inc worst relative error (8.18 Hz .. 0.449 fs, fs 44100 / 44117.647): %.3g (limit 2^-20 = %.3g)\n", worst, pow(2, -20));
    TU_CHECK(worst <= pow(2, -20), "hz->inc relative error");
    TU_CHECK(easel_inc_from_turns(-1.0f) == 0u && easel_inc_from_turns(0.0f) == 0u, "negative/zero inc");
    { float nanv = 0.0f / (volatile float)0.0f; TU_CHECK(easel_inc_from_turns(nanv) == 0u, "NaN inc"); }
    TU_CHECK(easel_inc_from_turns(0.5f) == EASEL_INC_MAX && easel_inc_from_turns(1e30f) == EASEL_INC_MAX, "inc clamp");
    TU_CHECK(easel_inc_from_turns(0.4499999f) <= EASEL_INC_MAX, "inc just below clamp");
    TU_CHECK(EASEL_INC_MAX == (uint32_t)(0.45f * 4294967296.0f), "EASEL_INC_MAX constant");
}

static void t_phase_exact(void)
{
    /* the accumulator advances exactly N*inc modulo 2^32 (no drift), 10 simulated minutes at 440 Hz */
    uint32_t inc = easel_inc_from_turns(440.0f / 44100.0f), ph = 0u; uint32_t N = 26460000u, i;
    for (i = 0; i < N; i++) ph += inc;
    TU_CHECK(ph == (uint32_t)((uint64_t)N * inc), "phase drift after 10 min");
    printf("phase after %u samples = N*inc mod 2^32: %s\n", N, ph == (uint32_t)((uint64_t)N * inc) ? "exact" : "MISMATCH");
}

static void t_ramp(void)
{
    long bad = 0, i; int ncase;
    for (ncase = 0; ncase < 200000; ncase++) {
        uint32_t a, b, n, inc, lo, hi; int32_t err = 0, nn; easel_dinc_t k; uint32_t s;
        int mode = ncase & 7;
        a = (uint32_t)(tu_rand01() * (double)EASEL_INC_MAX);
        b = (uint32_t)(tu_rand01() * (double)EASEL_INC_MAX);
        if (mode == 0) { a = 0u; } else if (mode == 1) { b = 0u; } else if (mode == 2) { a = EASEL_INC_MAX; }
        else if (mode == 3) { b = EASEL_INC_MAX; } else if (mode == 4) { b = a; } else if (mode == 5) { b = a + 1u; if (b > EASEL_INC_MAX) b = EASEL_INC_MAX; }
        n = 1u + (tu_rand() % 256u);
        nn = (int32_t)n; k = easel_dinc(a, b, n);
        lo = a < b ? a : b; hi = a < b ? b : a; inc = a;
        for (s = 0; s < n; s++) {
            easel_rs_t r = easel_ramp_step(inc, err, k, nn);
            inc = r.inc; err = r.err;
            if (inc < lo || inc > hi || inc > EASEL_INC_MAX) { bad++; break; }
        }
        if (inc != b || err != 0) bad++;
    }
    /* monotone, one case checked step by step */
    { uint32_t inc = 1000u; int32_t err = 0; easel_dinc_t k = easel_dinc(1000u, 1000u + 77u, 256u); uint32_t prev = inc;
      for (i = 0; i < 256; i++) { easel_rs_t r = easel_ramp_step(inc, err, k, 256); inc = r.inc; err = r.err; if (inc < prev) bad++; prev = inc; }
      TU_CHECK(inc == 1077u, "ramp end 1077, got %u", inc); }
    { uint32_t inc = 5000u; int32_t err = 0; easel_dinc_t k = easel_dinc(5000u, 4000u, 256u); uint32_t prev = inc; long j;
      for (j = 0; j < 256; j++) { easel_rs_t r = easel_ramp_step(inc, err, k, 256); inc = r.inc; err = r.err; if (inc > prev) bad++; prev = inc; }
      TU_CHECK(inc == 4000u, "descending ramp end"); }
    printf("200000 random increment ramps (incl. 0 and EASEL_INC_MAX endpoints): %ld violations\n", bad);
    TU_CHECK(bad == 0, "dinc ramps");
}

static void t_fold(void)
{
    double x, worst_h = 0, worst_s = 0, maxd = 0; int tb;
    long bad_b = 0, bad_sym = 0;
    /* transparency at zero drive */
    for (x = -1.0; x <= 1.0; x += 1.0 / 997.0) {
        float f = (float)x;
        TU_CHECK(easel_fold_smooth(f, 0.0f) == f, "smooth fold not transparent at beta=0");
        TU_CHECK(fabs((double)easel_fold_hard(f, 1.0f) - x) < 2e-7, "hard fold not transparent at g=1: %g", (double)easel_fold_hard(f, 1.0f) - x);
    }
    /* bounded, odd, accurate vs double reference */
    for (tb = 0; tb <= 400; tb++) {
        double beta = 8.0 * TU_PI * tb / 400.0, g = 1.0 + 15.0 * tb / 400.0;
        for (x = -1.0; x <= 1.0; x += 1.0 / 211.0) {
            float f = (float)x, ys = easel_fold_smooth(f, (float)beta), yh = easel_fold_hard(f, (float)g);
            double w = 2.0 * beta / TU_PI; double us = (double)f + (w > 1 ? 1 : w) * (sin(beta * (double)f) - (double)f);
            double u = g * (double)f, uh = 1.0 - fabs(fmod(fmod(u + 1.0, 4.0) + 4.0, 4.0) - 2.0);
            double es = fabs((double)ys - us), eh = fabs((double)yh - uh);
            if (fabs((double)ys) > 1.0 + 1e-6 || fabs((double)yh) > 1.0 + 1e-5) bad_b++;
            if (es > worst_s) worst_s = es;
            if (eh > worst_h) worst_h = eh;
            if (easel_fold_smooth(-f, (float)beta) != -ys) bad_sym++;
        }
    }
    printf("smooth fold: max error vs double %.3g, out of +-1: %ld, asymmetric: %ld\n", worst_s, bad_b, bad_sym);
    printf("hard fold:   max error vs double %.3g (g in 1..16)\n", worst_h);
    TU_CHECK(bad_b == 0, "fold output outside +-1");
    TU_CHECK(bad_sym == 0, "smooth fold not odd");
    TU_CHECK(worst_s < 5e-6, "smooth fold error %.3g", worst_s);
    TU_CHECK(worst_h < 5e-5, "hard fold error %.3g", worst_h);
    /* continuity in x (smooth: Lipschitz bound) and in beta */
    for (tb = 0; tb <= 40; tb++) {
        double beta = 8.0 * TU_PI * tb / 40.0; double prev = 0; int first = 1;
        for (x = -1.0; x <= 1.0; x += 1.0 / 20000.0) {
            double y = (double)easel_fold_smooth((float)x, (float)beta);
            if (!first) { double d = fabs(y - prev); if (d > maxd) maxd = d; }
            prev = y; first = 0;
        }
    }
    printf("smooth fold max step between adjacent x (1/20000 apart, beta up to 8pi): %.3g\n", maxd);
    TU_CHECK(maxd < 0.015, "smooth fold step %.3g", maxd);
}

/* amplitude response of the smooth fold to a full-scale sine, as a function of fold level */
static void t_fold_amp(void)
{
    int k, i; double prev_rms = -1, max_jump = 0, max_peak = 0, rms0 = 0, min_rms = 9, min_beta = 0;
    double beta_cap = 8.0 * TU_PI;
    for (k = 0; k <= 1000; k++) {
        double t = k / 1000.0, beta = beta_cap * t, s2 = 0, pk = 0;
        for (i = 0; i < 4096; i++) {
            float x = (float)sin(2.0 * TU_PI * i / 4096.0);
            float y = easel_fold_smooth(x, (float)beta);
            s2 += (double)y * y; if (fabs((double)y) > pk) pk = fabs((double)y);
        }
        { double rms = sqrt(s2 / 4096.0);
          if (k == 0) rms0 = rms;
          if (prev_rms >= 0) { double j = fabs(rms - prev_rms); if (j > max_jump) max_jump = j; }
          if (rms < min_rms && k < 200) { min_rms = rms; min_beta = beta; }
          prev_rms = rms; if (pk > max_peak) max_peak = pk; }
    }
    printf("smooth fold, full-scale sine: rms(0)=%.4f, peak max %.6f, largest rms step per 0.001 of fold: %.3g\n", rms0, max_peak, max_jump);
    printf("  initial dip (property of w = 2*beta/pi): minimum rms %.4f (%.2f dB) at beta = %.3f\n", min_rms, 20.0 * log10(min_rms / rms0), min_beta);
    TU_CHECK(fabs(rms0 - 0.70710678) < 1e-4, "rms at fold 0");
    TU_CHECK(max_peak <= 1.000001, "peak above 1");
    /* analytic bound: |d rms / d fold| <= ~12 (initial slope -(2/pi)*8pi*rms) => <= 0.012 per 0.001 */
    TU_CHECK(max_jump < 0.0125, "rms response not smooth (%.3g)", max_jump);
    TU_CHECK(min_rms > 0.55, "initial dip deeper than expected: %.4f", min_rms);
}

int main(void)
{
    t_frac_floor(); t_phase01(); t_sin_exp2(); t_inc(); t_phase_exact(); t_ramp(); t_fold(); t_fold_amp();
    puts(tu_fail ? "MATH/FOLD TEST FAILED" : "math/fold test ok");
    return tu_fail;
}
