/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_osc (libm is used here only, as the reference). cc -std=c99 -Wall -Wextra -pedantic */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../easel_osc.h"
int main(void)
{
    int fail = 0;
    double maxerr = 0; uint32_t i;
    for (i = 0; i < 1000000u; i++) {
        float t = (float)i / 1000000.0f;
        double e = fabs((double)easel_sin_turns(t) - sin(6.283185307179586 * (double)t));
        if (e > maxerr) maxerr = e;
    }
    printf("sin max abs error vs libm: %.3g\n", maxerr);
    if (maxerr > 2e-6) { puts("FAIL sin error"); fail = 1; }
    {
        easel_osc_t o; static float b[44100]; uint32_t crossings = 0; float mx = 0;
        easel_osc_init(&o, 44100.0f);
        easel_osc_set_freq(&o, 440.0f);
        easel_osc_render(&o, b, 44100u);
        for (i = 1; i < 44100u; i++) {
            if (b[i - 1] < 0 && b[i] >= 0) crossings++;
            if (fabsf(b[i]) > mx) mx = fabsf(b[i]);
            if (b[i] != b[i]) { puts("FAIL NaN"); fail = 1; break; }
        }
        printf("440 Hz: %u upward zero crossings in 1 s, peak %.6f\n", crossings, mx);
        if (crossings < 439u || crossings > 441u || mx > 1.0001f) { puts("FAIL freq/peak"); fail = 1; }
        easel_osc_set_freq(&o, 1e9f);
        printf("clamp: inc=%.3f (max 0.45)\n", (double)o.inc);
        if (o.inc > 0.4501f) { puts("FAIL clamp"); fail = 1; }
        easel_osc_set_freq(&o, -5.0f);
        if (o.inc != 0.0f) { puts("FAIL negative"); fail = 1; }
    }
    puts(fail ? "CORE TEST FAILED" : "core test ok");
    return fail;
}
