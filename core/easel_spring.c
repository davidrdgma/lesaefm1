/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: spring reverb. See easel_spring.h. */
#include "easel_spring.h"

#define LIN   0.5f                       /* the limiter: linear up to here */
#define LIM   0.98f                      /* and never beyond */
#define FLUSH 1e-15f

static void spring_clear(easel_spring_t *s)
{
    uint32_t i, k;
    for (i = 0; i < EASEL_SPR_N1; i++) s->buf1[i] = 0.0f;
    for (i = 0; i < EASEL_SPR_N2; i++) s->buf2[i] = 0.0f;
    for (i = 0; i < EASEL_SPR_M; i++)
        for (k = 0; k < EASEL_SPR_K; k++)
            s->ap1[i][k] = s->ap2[i][k] = 0.0f;
    s->p1 = s->p2 = s->kp = 0u;
    s->lp1 = s->lp2 = s->hp_x = s->hp_y = s->bl_y = 0.0f;
}

static float spring_kc(float a)          /* sqrt(1 - a^2), |a| <= 0.8: Newton from 1 (no libm) */
{
    float v = 1.0f - a * a, r = 1.0f;
    int i;
    for (i = 0; i < 5; i++)
        r = 0.5f * (r + v / r);
    return r;
}

static float onepole_c(float fc, float fs)   /* 1 - exp(-2 pi fc / fs) */
{
    return 1.0f - easel_exp2f(-EASEL_TWO_PI * 1.44269504f * fc / fs);
}

float easel_spring_loop_gain(float decay_s, float a, uint32_t d, float fs)
{
    float loop = (float)d + (float)(EASEL_SPR_M * EASEL_SPR_K) * (1.0f - a) / (1.0f + a);   /* samples at DC */
    return easel_exp2f(-9.96578428f * loop / (decay_s * fs));    /* 10^(-3 loop / (RT60 fs)) */
}

void easel_spring_init(easel_spring_t *s, float sample_rate)
{
    s->fs = easel_clampf(sample_rate, 8000.0f, 48000.0f);
    s->d1 = (uint32_t)(EASEL_SPR_D1_S * s->fs + 0.5f);
    s->d2 = (uint32_t)(EASEL_SPR_D2_S * s->fs + 0.5f);
    if (s->d1 > EASEL_SPR_N1) s->d1 = EASEL_SPR_N1;
    if (s->d2 > EASEL_SPR_N2) s->d2 = EASEL_SPR_N2;
    s->hp_c = 1.0f - onepole_c(100.0f, s->fs);              /* high-pass pole */
    s->bl_c = onepole_c(4500.0f, s->fs);
    spring_clear(s);
    s->amt = s->amt_t = 0.0f;
    s->active = 0u;
    easel_spring_set(s, 0.0f, 2.0f, 0.5f, 0.5f);
    s->g = s->g_t; s->g2 = s->g2_t; s->c = s->c_t; s->a = s->a_t;
}

void easel_spring_set(easel_spring_t *s, float amount, float decay_s, float damping, float character)
{
    float decay = easel_clampf(decay_s, 0.2f, 10.0f);
    float damp = easel_clampf(damping, 0.0f, 1.0f);
    s->amt_t = easel_clampf(amount, 0.0f, 1.0f);
    s->a_t = -0.4f - 0.4f * easel_clampf(character, 0.0f, 1.0f);
    s->c_t = onepole_c(10000.0f * easel_exp2f(-3.32192809f * damp), s->fs);   /* 10 kHz .. 1 kHz */
    s->g_t = easel_spring_loop_gain(decay, s->a_t, s->d1, s->fs);              /* each spring: the same RT60 */
    s->g2_t = easel_spring_loop_gain(decay, 0.92f * s->a_t, s->d2, s->fs);
}

static inline float soft_limit(float x)  /* linear to LIN, then a rational tanh up to LIM */
{
    float ax = x < 0.0f ? -x : x, u, t;
    if (ax <= LIN)
        return x;
    u = (ax - LIN) * (1.0f / (LIM - LIN));
    t = u < 3.0f ? u * (27.0f + u * u) / (27.0f + 9.0f * u * u) : 1.0f;   /* tanh, |error| < 2.5 %, monotonic */
    t = LIN + (LIM - LIN) * (t < 1.0f ? t : 1.0f);
    return x < 0.0f ? -t : t;
}

void easel_spring_process(easel_spring_t *s, float *x, uint32_t n)
{
    uint32_t i, m, kp = s->kp, p1 = s->p1, p2 = s->p2;
    float inv_n, dg, dg2, dc, g, g2, c, amt = s->amt;
    float k1, kc1, k2, kc2, dk1, dkc1, dk2, dkc2;   /* the allpasses' (a, sqrt(1 - a^2)) for both springs, gliding */
    float lp1 = s->lp1, lp2 = s->lp2, hp_x = s->hp_x, hp_y = s->hp_y, bl_y = s->bl_y;
    const float step = 1.0f / 256.0f;
    if (n == 0u)
        return;
    if (s->amt_t == 0.0f && amt == 0.0f) {   /* off: not a single operation on the signal */
        s->active = 0u;
        return;
    }
    if (!s->active) {                        /* on again: empty springs, parameters at their targets */
        spring_clear(s);
        kp = p1 = p2 = 0u;
        lp1 = lp2 = hp_x = hp_y = bl_y = 0.0f;
        s->g = s->g_t; s->g2 = s->g2_t; s->c = s->c_t; s->a = s->a_t;
        s->active = 1u;
    }
    if (!(lp1 - lp1 == 0.0f && lp2 - lp2 == 0.0f && hp_y - hp_y == 0.0f)) {   /* non-finite state: start again */
        spring_clear(s);
        kp = p1 = p2 = 0u;
        lp1 = lp2 = hp_x = hp_y = bl_y = 0.0f;
    }
    inv_n = 1.0f / (float)n;
    g = s->g; g2 = s->g2; c = s->c;
    dg = (s->g_t - g) * inv_n; dg2 = (s->g2_t - g2) * inv_n; dc = (s->c_t - c) * inv_n;
    /* the allpasses in normalised (orthogonal) form: y = k x + kc d, w = kc x - k d. Energy-preserving for any k,
     * so changing the character while the springs ring cannot pump energy into the loops; (k, kc) glide in a
     * straight line between two points of the unit circle: |(k, kc)| <= 1 on the way (never a gain) */
    k1 = s->a; kc1 = spring_kc(k1); k2 = 0.92f * s->a; kc2 = spring_kc(k2);   /* the second spring: less dispersive */
    dk1 = (s->a_t - k1) * inv_n; dkc1 = (spring_kc(s->a_t) - kc1) * inv_n;
    dk2 = (0.92f * s->a_t - k2) * inv_n; dkc2 = (spring_kc(0.92f * s->a_t) - kc2) * inv_n;
    for (i = 0; i < n; i++) {
        float dry = x[i], in = (dry - dry == 0.0f) ? dry : 0.0f, y1, y2, w;
        uint32_t r1, r2;
        g += dg; g2 += dg2; c += dc;
        k1 += dk1; kc1 += dkc1; k2 += dk2; kc2 += dkc2;
        /* band-limit */
        hp_y = s->hp_c * (hp_y + in - hp_x);
        hp_x = in;
        bl_y += s->bl_c * (hp_y - bl_y);
        /* spring 1 */
        r1 = p1 + EASEL_SPR_N1 - s->d1; if (r1 >= EASEL_SPR_N1) r1 -= EASEL_SPR_N1;
        y1 = s->buf1[r1];
        for (m = 0; m < EASEL_SPR_M; m++) {
            float d = s->ap1[m][kp];
            s->ap1[m][kp] = kc1 * y1 - k1 * d;
            y1 = k1 * y1 + kc1 * d;
        }
        lp1 += c * (y1 - lp1);
        w = bl_y + g * lp1;
        s->buf1[p1] = (w > FLUSH || w < -FLUSH) ? w : 0.0f;
        if (++p1 >= EASEL_SPR_N1) p1 = 0u;
        /* spring 2 */
        r2 = p2 + EASEL_SPR_N2 - s->d2; if (r2 >= EASEL_SPR_N2) r2 -= EASEL_SPR_N2;
        y2 = s->buf2[r2];
        for (m = 0; m < EASEL_SPR_M; m++) {
            float d = s->ap2[m][kp];
            s->ap2[m][kp] = kc2 * y2 - k2 * d;
            y2 = k2 * y2 + kc2 * d;
        }
        lp2 += c * (y2 - lp2);
        w = bl_y + g2 * lp2;
        s->buf2[p2] = (w > FLUSH || w < -FLUSH) ? w : 0.0f;
        if (++p2 >= EASEL_SPR_N2) p2 = 0u;
        if (++kp >= EASEL_SPR_K) kp = 0u;
        /* the mix: dry + amount * wet, rounded off only above LIN */
        amt += (s->amt_t - amt > step) ? step : ((amt - s->amt_t > step) ? -step : s->amt_t - amt);
        x[i] = soft_limit(in + amt * 0.5f * (y1 + y2));   /* in = dry when finite (a NaN / inf: 0) */
    }
    for (m = 0; m < EASEL_SPR_M; m++) {      /* no denormals in the allpasses' states */
        uint32_t k;
        for (k = 0; k < EASEL_SPR_K; k++) {
            if (s->ap1[m][k] < FLUSH && s->ap1[m][k] > -FLUSH) s->ap1[m][k] = 0.0f;
            if (s->ap2[m][k] < FLUSH && s->ap2[m][k] > -FLUSH) s->ap2[m][k] = 0.0f;
        }
    }
    if (lp1 < FLUSH && lp1 > -FLUSH) lp1 = 0.0f;
    if (lp2 < FLUSH && lp2 > -FLUSH) lp2 = 0.0f;
    s->g = s->g_t; s->g2 = s->g2_t; s->c = s->c_t; s->a = s->a_t;
    s->amt = amt; s->kp = kp; s->p1 = p1; s->p2 = p2;
    s->lp1 = lp1; s->lp2 = lp2; s->hp_x = hp_x; s->hp_y = hp_y; s->bl_y = bl_y;
}
