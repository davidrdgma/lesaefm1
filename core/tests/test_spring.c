/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_spring. libm and double precision only as the reference.
 * cc -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off core/tests/test_spring.c core/easel_spring.c -lm */
#include <string.h>
#include <time.h>
#include "test_util.h"
#include "../easel_spring.h"

#define FS 44100.0
#define IRN (44100 * 5)
static easel_spring_t sp, sq;
static float ir[IRN], buf[IRN], buf2[IRN];
static double band[IRN];

/* the wet impulse response (amplitude 1), from a 0.01 impulse (the limiter stays linear) */
static void impulse_response(float decay, float damping, float character, uint32_t n)
{
    uint32_t i;
    easel_spring_init(&sp, (float)FS);
    easel_spring_set(&sp, 1.0f, decay, damping, character);
    memset(ir, 0, sizeof ir);
    ir[0] = 0.01f;
    for (i = 0; i < n; i += 256) easel_spring_process(&sp, ir + i, n - i < 256 ? n - i : 256);
    ir[0] -= 0.01f;                                  /* the dry impulse out: wet only */
    for (i = 0; i < n; i++) ir[i] *= 100.0f;
}

static void bandpass(const float *x, double *y, uint32_t n, double f, double q)   /* RBJ band-pass, 0 dB peak */
{
    double w = 2 * TU_PI * f / FS, al = sin(w) / (2 * q), a0 = 1 + al;
    double b0 = al / a0, b2 = -al / a0, a1 = -2 * cos(w) / a0, a2 = (1 - al) / a0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    uint32_t i;
    for (i = 0; i < n; i++) { double v = b0 * x[i] + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = x[i]; y2 = y1; y1 = v; y[i] = v; }
}

static double cascade_gd(double a, double f)     /* group delay of the M stretched allpasses, samples */
{
    double w = 2 * TU_PI * f / FS;
    return EASEL_SPR_M * EASEL_SPR_K * (1 - a * a) / (1 + 2 * a * cos(EASEL_SPR_K * w) + a * a);
}

static double lp_mag(double c, double f) { double w = 2 * TU_PI * f / FS, p = 1 - c; return c / sqrt(1 - 2 * p * cos(w) + p * p); }

static double rt60_model(const easel_spring_t *s, double f)   /* the two springs' mean */
{
    double a1 = s->a, a2 = 0.92 * s->a, l1 = s->d1 + cascade_gd(a1, f), l2 = s->d2 + cascade_gd(a2, f);
    double r1 = 3 * l1 / (FS * -log10(s->g * lp_mag(s->c, f))), r2 = 3 * l2 / (FS * -log10(s->g2 * lp_mag(s->c, f)));
    return 0.5 * (r1 + r2);
}

static double rt60_measured(uint32_t n)          /* Schroeder integral of band[], slope fitted from -5 to -25 dB */
{
    static double edc[IRN]; double acc = 0, t5 = -1, t25 = -1; uint32_t i;
    for (i = n; i-- > 0;) { acc += band[i] * band[i]; edc[i] = acc; }
    for (i = 0; i < n; i++) {
        double db = 10 * log10(edc[i] / edc[0] + 1e-30);
        if (t5 < 0 && db <= -5) t5 = i;
        if (t25 < 0 && db <= -25) { t25 = i; break; }
    }
    return (t25 > t5 && t5 >= 0) ? 3.0 * (t25 - t5) / FS : -1;
}

static void t_bypass(void)
{
    uint32_t i;
    for (i = 0; i < 44100; i++) buf[i] = buf2[i] = (float)(0.3 * sin(0.05 * i) + (i == 777 ? NAN : 0.0));
    easel_spring_init(&sp, (float)FS);
    for (i = 0; i < 44100; i += 256) easel_spring_process(&sp, buf + i, 256 < 44100 - i ? 256 : 44100 - i);
    TU_CHECK(!memcmp(buf, buf2, 44100 * sizeof buf[0]) && !sp.active, "off must not touch the signal");
    /* on, then off again: after the 256-sample ramp the signal is untouched again and the springs idle */
    easel_spring_set(&sp, 0.8f, 3.0f, 0.3f, 0.7f);
    for (i = 0; i < 22050; i += 256) easel_spring_process(&sp, buf + i, 256);
    easel_spring_set(&sp, 0.0f, 3.0f, 0.3f, 0.7f);
    easel_spring_process(&sp, buf + 22016, 256);
    memcpy(buf + 22272, buf2 + 22272, 4096 * sizeof buf[0]);
    easel_spring_process(&sp, buf + 22272, 256);
    TU_CHECK(!memcmp(buf + 22272, buf2 + 22272, 256 * sizeof buf[0]) && !sp.active, "after the ramp to 0: bypass");
    printf("spring off: the signal bit for bit (a NaN included), the springs idle; on then off: bypass after the ramp\n");
}

static void t_impulse_dispersion(void)
{
    static const double F[2] = {300.0, 3000.0};
    double tau[2], want[2], acpk = 0, acmed, spec_pk = 0, spec_med;
    uint32_t i, k, n = (uint32_t)(0.0403 * FS + 0.5);   /* up to spring 2's first echo: spring 1's alone */
    impulse_response(2.0f, 0.5f, 0.5f, IRN);
    TU_CHECK(fabs(ir[1000]) < 1e-9 && fabs(ir[1290]) < 1e-3, "nothing before the first transit (29.5 ms)");
    /* dispersion: the group delay of spring 1's first echo, from the phase slope of its spectrum */
    for (k = 0; k < 2; k++) {
        double ph[2];
        int j;
        for (j = 0; j < 2; j++) {
            double f = F[k] + (j ? 5.0 : -5.0), re = 0, im = 0;
            for (i = 0; i < n; i++) { re += ir[i] * cos(2 * TU_PI * f * i / FS); im -= ir[i] * sin(2 * TU_PI * f * i / FS); }
            ph[j] = atan2(im, re);
        }
        { double d = ph[1] - ph[0]; while (d > TU_PI) d -= 2 * TU_PI; while (d < -TU_PI) d += 2 * TU_PI;
          tau[k] = -d / (2 * TU_PI * 10.0 / FS); }
        want[k] = sp.d1 + cascade_gd(sp.a, F[k]);
    }
    printf("spring dispersion (character 0.5): first echo at 300 Hz %.0f samples (model %.0f), at 3 kHz %.0f (model %.0f):"
           " the lows %.1f ms later (model %.1f)\n", tau[0], want[0], tau[1], want[1], (tau[0] - tau[1]) / 44.1,
           (want[0] - want[1]) / 44.1);
    TU_CHECK(fabs((tau[0] - tau[1]) - (want[0] - want[1])) < 0.1 * (want[0] - want[1]) + 8, "dispersion off the model");
    TU_CHECK(tau[0] - tau[1] > 60, "the lows must come later");
    /* periodic, distinct echoes (a spring, not a hall): the 300 Hz band's envelope repeats at spring 1's round trip */
    bandpass(ir, band, IRN, 300.0, 3.0);
    {
        static double env[IRN]; double l = sp.d1 + cascade_gd(sp.a, 300.0), e0 = 0; uint32_t lag, N = 44100;
        for (i = 0; i < N; i++) env[i] = band[i] * band[i];
        for (i = 0; i < N; i++) e0 += env[i] * env[i];
        for (lag = (uint32_t)(0.97 * l); lag <= (uint32_t)(1.03 * l); lag++) {
            double s = 0; for (i = 0; i + lag < N; i++) s += env[i] * env[i + lag];
            if (s / e0 > acpk) acpk = s / e0;
        }
        { double s[40]; int j; for (j = 0; j < 40; j++) { double t = 0; uint32_t lg = 300 + (uint32_t)j * 37; for (i = 0; i + lg < N; i++) t += env[i] * env[i + lg]; s[j] = t / e0; }
          for (j = 0; j < 40; j++) { int q; for (q = j + 1; q < 40; q++) if (s[q] < s[j]) { double t = s[j]; s[j] = s[q]; s[q] = t; } }
          acmed = s[20]; }
    }
    printf("spring echoes: envelope autocorrelation at the round trip %.2f, at other lags (median) %.2f\n", acpk, acmed);
    TU_CHECK(acpk > 0.3 && acpk > 3 * acmed, "the echoes must repeat at the round trip");
    /* metallic resonances: a peaky spectrum (the comb of the loops), 200 Hz .. 3 kHz */
    {
        static double mag[2800]; uint32_t f, N = 22050;
        for (f = 200; f < 3000; f++) {
            double re = 0, im = 0;
            for (i = 1200; i < 1200 + N; i++) { re += ir[i] * cos(2 * TU_PI * f * i / FS); im += ir[i] * sin(2 * TU_PI * f * i / FS); }
            mag[f - 200] = re * re + im * im;
            if (mag[f - 200] > spec_pk) spec_pk = mag[f - 200];
        }
        spec_med = 0;                             /* (the mean power) */
        for (f = 0; f < 2800; f++) spec_med += mag[f];
        spec_med /= 2800;
        printf("spring resonances: spectrum peak %.1f dB over its mean (200 Hz .. 3 kHz, 1 Hz steps)\n", 10 * log10(spec_pk / spec_med));
        TU_CHECK(10 * log10(spec_pk / spec_med) > 10, "not resonant enough");
    }
}

static void t_decay(void)
{
    static const double F[3] = {250.0, 1000.0, 3000.0};
    double r[2][3], m[2][3]; int d, k;
    for (d = 0; d < 2; d++) {                         /* damping 0 (bright), then 1 (dark) */
        impulse_response(2.0f, (float)d, 0.5f, IRN);
        for (k = 0; k < 3; k++) {
            bandpass(ir, band, IRN, F[k], 6.0);   /* narrow: with heavy damping a wide band's lower edge outlives it */
            r[d][k] = rt60_measured(IRN);
            m[d][k] = rt60_model(&sp, F[k]);
            /* 15 %; 35 % for a decay under 0.5 s (a few round trips: the fit sees the dispersion's spread) */
            TU_CHECK(fabs(r[d][k] - m[d][k]) < (m[d][k] < 0.5 ? 0.35 : 0.15) * m[d][k], "damping %d, %.0f Hz: RT60 %.2f s, model %.2f s",
                     d, F[k], r[d][k], m[d][k]);
        }
        printf("spring decay 2 s, damping %d: RT60 at 250 Hz / 1 kHz / 3 kHz: %.2f / %.2f / %.2f s (model %.2f / %.2f / %.2f)\n",
               d, r[d][0], r[d][1], r[d][2], m[d][0], m[d][1], m[d][2]);
    }
    TU_CHECK(fabs(r[0][0] - 2.0) < 0.3, "the low band decays in the set time: %.2f", r[0][0]);
    TU_CHECK(r[1][2] < 0.6 * r[1][0] && r[1][2] < r[0][2], "damping must shorten the highs");
    impulse_response(6.0f, 0.3f, 0.5f, IRN);
    bandpass(ir, band, IRN, 250.0, 2.0);
    { double rt = rt60_measured(IRN);
      printf("spring decay 6 s: RT60 at 250 Hz %.2f s\n", rt);
      TU_CHECK(fabs(rt - 6.0) < 0.9, "decay 6 s: %.2f", rt); }
}

static void t_linear_limit(void)
{
    uint32_t i; double e = 0, mx = 0, step = 0;
    /* small signals: superposition (the reverb is linear below the limiter's knee) */
    easel_spring_init(&sp, (float)FS); easel_spring_set(&sp, 1.0f, 4.0f, 0.2f, 0.8f);
    easel_spring_init(&sq, (float)FS); easel_spring_set(&sq, 1.0f, 4.0f, 0.2f, 0.8f);
    for (i = 0; i < 88200; i++) { buf[i] = (float)(0.02 * sin(0.03 * i)); buf2[i] = (float)(0.02 * sin(0.03 * i) + 0.02 * sin(0.21 * i)); }
    for (i = 0; i < 88200; i += 256) { easel_spring_process(&sp, buf + i, 256 < 88200 - i ? 256 : 88200 - i); easel_spring_process(&sq, buf2 + i, 256 < 88200 - i ? 256 : 88200 - i); }
    easel_spring_init(&sp, (float)FS); easel_spring_set(&sp, 1.0f, 4.0f, 0.2f, 0.8f);
    for (i = 0; i < 88200; i++) ir[i] = (float)(0.02 * sin(0.21 * i));
    for (i = 0; i < 88200; i += 256) easel_spring_process(&sp, ir + i, 256 < 88200 - i ? 256 : 88200 - i);
    for (i = 0; i < 88200; i++) { double d = fabs((double)buf[i] + ir[i] - buf2[i]); if (d > e) e = d; }
    printf("spring small-signal superposition error %.1e\n", e);
    TU_CHECK(e < 1e-5, "not linear below the knee: %g", e);
    /* loud: two channels' worth of sine (0.5) and a long bright decay at full amount: never past 0.98, no jump */
    easel_spring_init(&sp, (float)FS); easel_spring_set(&sp, 1.0f, 10.0f, 0.0f, 1.0f);
    for (i = 0; i < IRN; i++) buf[i] = (float)(0.5 * sin(2 * TU_PI * 220.0 * i / FS) * (i < IRN / 2 ? 1.0 : 0.0));
    for (i = 0; i < IRN; i += 256) easel_spring_process(&sp, buf + i, 256 < IRN - i ? 256 : IRN - i);
    for (i = 0; i < IRN; i++) { TU_CHECK(isfinite(buf[i]), "nan"); if (fabs(buf[i]) > mx) mx = fabs(buf[i]); }
    for (i = 1; i < IRN; i++) if (fabs(buf[i] - buf[i - 1]) > step) step = fabs(buf[i] - buf[i - 1]);
    printf("spring loud (sine 0.5 + 10 s decay at full amount): peak %.3f (limit 0.98), largest step %.3f\n", mx, step);
    TU_CHECK(mx <= 0.98f + 1e-6, "past the limit: %g", mx);
    TU_CHECK(step < 0.2, "a jump: %g", step);
}

static void t_changes_stability(void)
{
    uint32_t i, j, zero_at = 0; double step = 0, mx = 0;
    /* parameters changed at every block while a sine plays: no click (the sine's own slope + the ramps) */
    tu_rng_state = 2024u;
    easel_spring_init(&sp, (float)FS);
    {   /* the reference: the same sine, the parameters held at their loudest (full amount, 10 s, bright, character 1) */
        double ref_step = 0, ref_pk = 0, pk = 0;
        easel_spring_init(&sp, (float)FS); easel_spring_set(&sp, 1.0f, 10.0f, 0.0f, 1.0f);
        for (i = 0; i < 800; i++) {
            for (j = 0; j < 256; j++) buf[i * 256 + j] = (float)(0.2 * sin(2 * TU_PI * 330.0 * (i * 256 + j) / FS));
            easel_spring_process(&sp, buf + i * 256, 256);
        }
        for (i = 1; i < 204800; i++) { if (fabs(buf[i] - buf[i - 1]) > ref_step) ref_step = fabs(buf[i] - buf[i - 1]); if (fabs(buf[i]) > ref_pk) ref_pk = fabs(buf[i]); }
        easel_spring_init(&sp, (float)FS);
        for (i = 0; i < 800; i++) {
            easel_spring_set(&sp, (float)tu_rand01(), (float)(0.2 + tu_rand01() * 9.8), (float)tu_rand01(), (float)tu_rand01());
            for (j = 0; j < 256; j++) buf[i * 256 + j] = (float)(0.2 * sin(2 * TU_PI * 330.0 * (i * 256 + j) / FS));
            easel_spring_process(&sp, buf + i * 256, 256);
        }
        for (i = 1; i < 204800; i++) { if (fabs(buf[i] - buf[i - 1]) > step) step = fabs(buf[i] - buf[i - 1]); if (fabs(buf[i]) > pk) pk = fabs(buf[i]); }
        printf("spring: every parameter changed at random every block for 4.6 s: peak %.3f, largest step %.4f "
               "(a 330 Hz sine of that peak: %.4f; held settings: peak %.3f, step %.4f)\n", pk, step,
               2 * TU_PI * 330.0 / FS * pk, ref_pk, ref_step);
        /* the peak moves with the loops' resonances (the character moves them); a click is a step beyond the slope */
        TU_CHECK(pk <= 0.98 + 1e-6 && step <= 1.5 * 2 * TU_PI * 330.0 / FS * pk + 1e-3, "a click on a change (step %g)", step);
    }
    {   /* no pumping: springs loaded with noise, then silence, every parameter changed at random every block for
         * 10 s at long decays: a passive system cannot gain energy (100 ms RMS never above the first) */
        double r0 = 0, rmax = 0, rlast = 0;
        easel_spring_init(&sp, (float)FS); easel_spring_set(&sp, 1.0f, 10.0f, 0.0f, 0.5f);
        for (i = 0; i < 172; i++) { for (j = 0; j < 256; j++) buf[j] = (float)(tu_rand01() - 0.5) * 0.2f; easel_spring_process(&sp, buf, 256); }
        for (i = 0; i < 1720; i++) {
            double e = 0;
            easel_spring_set(&sp, 1.0f, (float)(5.0 + tu_rand01() * 5.0), (float)tu_rand01() * 0.3f, (float)tu_rand01());
            memset(buf, 0, 256 * sizeof buf[0]);
            easel_spring_process(&sp, buf, 256);
            for (j = 0; j < 256; j++) e += buf[j] * buf[j];
            rlast += e;
            if (i % 17 == 16) {                           /* every ~100 ms */
                double r = sqrt(rlast / (17 * 256));
                if (i == 16) r0 = r;
                if (r > rmax) rmax = r;
                rlast = 0;
            }
        }
        printf("spring: free decay with every parameter changed every block: 100 ms RMS at most %+.2f dB over the first\n",
               20 * log10(rmax / r0));
        TU_CHECK(rmax <= r0 * 1.122, "the springs gain energy from parameter changes (%+.2f dB)", 20 * log10(rmax / r0));
    }
    /* nonsense: NaN / inf parameters and samples, a minute of loud noise at the longest decay */
    easel_spring_init(&sp, (float)FS);
    easel_spring_set(&sp, NAN, NAN, NAN, NAN);
    easel_spring_set(&sp, 1.0f, INFINITY, -5.0f, 7.0f);
    for (i = 0; i < 44100 * 60 / 256; i++) {
        for (j = 0; j < 256; j++) buf[j] = (float)(tu_rand01() - 0.5);
        if (i % 97 == 3) buf[5] = NAN;
        if (i % 89 == 7) buf[9] = INFINITY;
        if (i % 50 == 0) easel_spring_set(&sp, 1.0f, (float)(tu_rand01() * 20), (float)(tu_rand01() * 2 - 0.5), (float)(tu_rand01() * 2 - 0.5));
        easel_spring_process(&sp, buf, 256);
        for (j = 0; j < 256; j++) { TU_CHECK(isfinite(buf[j]), "non-finite out"); if (fabs(buf[j]) > mx) mx = fabs(buf[j]); }
    }
    TU_CHECK(mx <= 0.98 + 1e-6, "bound %g", mx);
    /* the tail ends in exact silence (decay 2 s) */
    easel_spring_set(&sp, 1.0f, 2.0f, 0.5f, 0.5f);
    for (i = 0; i < 44100 * 40 / 256; i++) {
        int all0 = 1;
        memset(buf, 0, 256 * sizeof buf[0]);
        easel_spring_process(&sp, buf, 256);
        for (j = 0; j < 256; j++) if (buf[j] != 0.0f) all0 = 0;
        if (all0 && !zero_at) zero_at = i * 256; else if (!all0) zero_at = 0;
    }
    printf("spring: a minute of noise with NaN / inf samples and nonsense parameters: finite, peak %.3f; the tail "
           "(decay 2 s) is digital silence after %.1f s\n", mx, zero_at / FS);
    TU_CHECK(zero_at > 0 && zero_at < 30 * 44100, "the tail must end in exact silence");
}

static void t_cost(void)
{
    clock_t t0; uint32_t i; double ns;
    easel_spring_init(&sp, (float)FS); easel_spring_set(&sp, 0.5f, 3.0f, 0.5f, 0.5f);
    for (i = 0; i < 256; i++) buf2[i] = (float)(tu_rand01() - 0.5) * 0.2f;
    t0 = clock();
    for (i = 0; i < 20000; i++) { memcpy(buf, buf2, 256 * sizeof buf[0]); easel_spring_process(&sp, buf, 256); }
    ns = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e9 / (20000.0 * 256);
    printf("spring cost on this host: %.1f ns/sample; state %u bytes\n", ns, (unsigned)sizeof(easel_spring_t));
}

int main(void)
{
    t_bypass();
    t_impulse_dispersion();
    t_decay();
    t_linear_limit();
    t_changes_stability();
    t_cost();
    if (tu_fail) { printf("spring test FAILED\n"); return 1; }
    printf("spring test ok\n");
    return 0;
}
