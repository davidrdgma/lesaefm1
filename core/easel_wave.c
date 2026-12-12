/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: band-limited oscillator with PM. See easel_wave.h. */
#include "easel_wave.h"

#define EASEL_D_LIMIT 0.45f

typedef struct { float y, a; } easel_corr_t;     /* returned by value: no address-taken locals */

float easel_pulse_scale(float pw)
{
    float dc = 2.0f * pw - 1.0f;
    if (dc < 0.0f) dc = -dc;
    return 1.0f / (1.0f + dc);
}

float easel_wave_naive(easel_wave_t wave, float q, float pw, float dc, float sc)
{
    switch (wave) {
    case EASEL_WAVE_TRI: {
        float a = q + 0.25f, b;
        if (a >= 1.0f) a -= 1.0f;
        b = a - 0.5f;
        if (b < 0.0f) b = -b;
        return 1.0f - 4.0f * b;
    }
    case EASEL_WAVE_SAW:   return 2.0f * q - 1.0f;
    case EASEL_WAVE_PULSE: return (((q < pw) ? 1.0f : -1.0f) - dc) * sc;
    default:               return easel_sin_c(q);
    }
}

/* One edge. The edge sits at phase e0 for the earlier sample and e1 for the later one (e0 == e1 except for the moving
 * PWM edge). For ramp = 0 `amp` is the output jump when the phase crosses the edge forward (a step);
 * for ramp = 1 it is the slope change per turn (s_right - s_left), a corner.
 * qp = q[n-1], u = qp + d. In the frame of the edge the phase goes from x0 = qp - e0 to x1 = u - e1; a crossing is
 * floor(x1) != floor(x0); tau = crossing position inside the interval (0 = at the earlier sample, 1 = at the later one).
 * y  -> added to the earlier sample (n-1);  a -> pending for the later sample (n).
 *   step:  y = +J/2 (1-tau)^2,  a = -J/2 tau^2,  J = amp * (+1 forward / -1 backward)
 *   corner: B(t) = (1-|t|)^3/6, slope change per sample = amp*|d|:  y = amp|d| (1-tau)^3/6,  a = amp|d| tau^3/6 */
static easel_corr_t easel_edge(float qp, float u, float d, float e0, float e1, float amp, int ramp)
{
    easel_corr_t r;
    float x0 = qp - e0, x1 = u - e1;
    float fu = easel_floor_s(x1), fq = easel_floor_s(x0);
    r.y = 0.0f; r.a = 0.0f;
    if (fu != fq) {
        float c = (fu > fq) ? fu : fq;
        float tau = (c - x0) / (d - (e1 - e0)), om;
        if (!(tau >= 0.0f)) tau = 0.0f;               /* also catches NaN */
        if (tau > 1.0f) tau = 1.0f;
        om = 1.0f - tau;
        if (ramp) {
            float s = amp * ((d < 0.0f) ? -d : d) * 0.16666666666666666f;
            r.y = s * om * om * om;
            r.a = s * tau * tau * tau;
        } else {
            float j = (fu > fq) ? amp : -amp;
            r.y = 0.5f * j * om * om;
            r.a = -0.5f * j * tau * tau;
        }
    }
    return r;
}

void easel_wv_init(easel_wv_t *s, uint32_t ph, uint32_t inc)
{
    s->ph = ph;
    s->inc = (inc > EASEL_INC_MAX) ? EASEL_INC_MAX : inc;
    s->incf = (float)s->inc * EASEL_INV_TWO32;
    s->q_prev = 0.0f;
    s->o_prev = 0.0f;
    s->corr_after = 0.0f;
    s->pw_last = 0.5f;
    s->primed = 0u;
}

void easel_wv_set_inc(easel_wv_t *s, uint32_t inc)
{
    s->inc = (inc > EASEL_INC_MAX) ? EASEL_INC_MAX : inc;
    s->incf = (float)s->inc * EASEL_INV_TWO32;
}

void easel_wv_run(easel_wv_t *s, easel_wave_t wave, float pw, float dpw, uint32_t inc_end,
                  const float *m, float idx, float didx, uint32_t n, float *out)
{
    uint32_t i, ph = s->ph, inc = s->inc;
    int32_t err = 0, nn = (int32_t)n;
    easel_dinc_t k;
    float incf = s->incf, q_prev = s->q_prev, o_prev = s->o_prev, corr = s->corr_after;
    float inv_n, end_f, dincf, sc = 1.0f, pwl = s->primed ? s->pw_last : pw, scl = 1.0f;
    uint8_t primed = s->primed;
    const int pwm = (wave == EASEL_WAVE_PULSE) && (dpw != 0.0f);

    if (n == 0u) return;
    if ((uint32_t)wave >= (uint32_t)EASEL_WAVE_COUNT) wave = EASEL_WAVE_SINE;
    if (inc_end > EASEL_INC_MAX) inc_end = EASEL_INC_MAX;
    k = easel_dinc(inc, inc_end, n);
    inv_n = 1.0f / (float)n;
    end_f = (float)inc_end * EASEL_INV_TWO32;
    dincf = (end_f - incf) * inv_n;
    if (wave == EASEL_WAVE_PULSE) {
        sc = easel_pulse_scale(pw);
        scl = easel_pulse_scale(pwl);
    }

    for (i = 0u; i < n; i++) {
        float phi = easel_phase01(ph), o = 0.0f, q, d, y, ca = 0.0f;
        easel_rs_t rs;
        if (m != 0) { o = idx * m[i]; idx += didx; }
        q = easel_frac01(phi + o);
        d = incf + (o - o_prev);
        if (!primed) {
            y = 0.0f;
            primed = 1u;
        } else {
            y = easel_wave_naive(wave, q_prev, pwl, 2.0f * pwl - 1.0f, scl) + corr;
            if (d > -EASEL_D_LIMIT && d < EASEL_D_LIMIT) {
                float u = q_prev + d;
                easel_corr_t c1, c2;
                switch (wave) {
                case EASEL_WAVE_SAW:
                    c1 = easel_edge(q_prev, u, d, 0.0f, 0.0f, -2.0f, 0);
                    y += c1.y; ca += c1.a;
                    break;
                case EASEL_WAVE_PULSE:
                    c1 = easel_edge(q_prev, u, d, 0.0f, 0.0f, 2.0f * sc, 0);
                    c2 = easel_edge(q_prev, u, d, pwl, pw, -2.0f * sc, 0);
                    y += c1.y + c2.y; ca += c1.a + c2.a;
                    break;
                case EASEL_WAVE_TRI:
                    c1 = easel_edge(q_prev, u, d, 0.25f, 0.25f, -8.0f, 1);
                    c2 = easel_edge(q_prev, u, d, 0.75f, 0.75f, 8.0f, 1);
                    y += c1.y + c2.y; ca += c1.a + c2.a;
                    break;
                default:
                    break;
                }
            }
        }
        out[i] = y;
        q_prev = q; o_prev = o; corr = ca;
        pwl = pw; scl = sc;
        rs = easel_ramp_step(inc, err, k, nn);
        inc = rs.inc; err = rs.err;
        ph += inc;
        incf += dincf;
        pw += dpw;
        if (pwm) sc = easel_pulse_scale(pw);        /* 1/(1+|2pw-1|) is V-shaped: exact while pw moves (one division per sample), constant otherwise */
    }
    s->ph = ph; s->inc = inc; s->incf = end_f;
    s->q_prev = q_prev; s->o_prev = o_prev; s->corr_after = corr; s->pw_last = pwl; s->primed = primed;
}
