/* SPDX-License-Identifier: MPL-2.0 */
/* Test helpers (host only; libm is allowed here as the reference). */
#ifndef TEST_UTIL_H
#define TEST_UTIL_H
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#define TU_PI 3.14159265358979323846

static int tu_fail = 0;
#define TU_CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); tu_fail = 1; } } while (0)

static uint32_t tu_rng_state = 12345u;
static inline uint32_t tu_rand(void)           /* xorshift32 */
{
    uint32_t x = tu_rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    tu_rng_state = x;
    return x;
}
static inline double tu_rand01(void) { return (double)(tu_rand() >> 8) / 16777216.0; }

/* Naive DFT-free RMS helpers */
static inline double tu_rms(const double *a, size_t n)
{
    double s = 0; size_t i;
    for (i = 0; i < n; i++) s += a[i] * a[i];
    return sqrt(s / (double)n);
}
static inline double tu_db(double ratio) { return 20.0 * log10(ratio > 1e-30 ? ratio : 1e-30); }


/* In-place radix-2 complex FFT (n power of two), double precision. */
static inline void tu_fft(double *re, double *im, int n)
{
    int i, j = 0, k, len;
    for (i = 1; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (len = 2; len <= n; len <<= 1) {
        double ang = -2.0 * TU_PI / len;
        for (i = 0; i < n; i += len)
            for (k = 0; k < len / 2; k++) {
                double wr = cos(ang * k), wi = sin(ang * k);
                double ur = re[i + k], ui = im[i + k];
                double vr = re[i + k + len / 2] * wr - im[i + k + len / 2] * wi;
                double vi = re[i + k + len / 2] * wi + im[i + k + len / 2] * wr;
                re[i + k] = ur + vr; im[i + k] = ui + vi;
                re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
            }
    }
}

#endif
