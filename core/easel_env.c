/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Attack / Sustain / Decay envelope. See easel_env.h. */
#include "easel_env.h"

#define ENV_ONE_F 2147483648.0f          /* EASEL_ENV_ONE as float (exact) */
#define ENV_INV_ONE 4.656612873e-10f     /* 2^-31 (exact) */

void easel_env_init(easel_env_t *e, float sample_rate)
{
    e->fs = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    e->level = 0.0f;
    e->q = 0u;
    e->held = 0u;
    e->stage = EASEL_ENV_IDLE;
    e->gate = 0u;
    e->mode = EASEL_ENV_SUSTAINED;
    easel_env_set(e, 0.005f, 0.0f, 0.5f);
}

/* steps of 1/(t fs) of the full level per sample: t fs >= 4 samples, so a step is at most 2^29 and the level plus one
 * step stays below 2^32 */
static uint32_t env_rate(float t, float fs)
{
    float r = ENV_ONE_F / (t * fs) + 0.5f;
    return r < 1.0f ? 1u : (uint32_t)r;
}

void easel_env_set(easel_env_t *e, float attack_s, float sustain_s, float decay_s)
{
    attack_s = easel_clampf(attack_s, EASEL_ENV_T_MIN, EASEL_ENV_T_MAX);
    decay_s = easel_clampf(decay_s, EASEL_ENV_D_MIN, EASEL_ENV_T_MAX);
    sustain_s = easel_clampf(sustain_s, 0.0f, EASEL_ENV_T_MAX);
    e->ra = env_rate(attack_s, e->fs);
    e->rd = env_rate(decay_s, e->fs);
    e->sus_n = (uint32_t)(sustain_s * e->fs + 0.5f);   /* <= 60 s * 192 kHz: exact in float */
}

void easel_env_set_mode(easel_env_t *e, easel_env_mode_t m)
{
    e->mode = ((uint32_t)m < (uint32_t)EASEL_ENV_MODES) ? (uint8_t)m : (uint8_t)EASEL_ENV_SUSTAINED;
}

void easel_env_gate(easel_env_t *e, int gate, int trig)
{
    uint8_t g = gate ? 1u : 0u;
    if (trig || (g && !e->gate))
        e->stage = EASEL_ENV_ATTACK;     /* from the level now; at the top it sustains again (its time restarts) */
    e->gate = g;
}

void easel_env_run(easel_env_t *e, float *out, uint32_t n)
{
    uint32_t i, q = e->q, held = e->held;
    const uint32_t ra = e->ra, rd = e->rd, sus_n = e->sus_n;
    const int hold_gate = e->mode == EASEL_ENV_SUSTAINED && e->gate;   /* the gate holds the sustain (SUSTAINED only) */
    uint8_t stage = e->stage;
    if (q > EASEL_ENV_ONE)
        q = EASEL_ENV_ONE;
    for (i = 0; i < n; i++) {
        switch (stage) {
        case EASEL_ENV_ATTACK:
            q += ra;
            if (q >= EASEL_ENV_ONE) {
                q = EASEL_ENV_ONE;
                stage = EASEL_ENV_SUSTAIN;
                held = 0u;
            }
            break;
        case EASEL_ENV_SUSTAIN:
            if (held < sus_n) {          /* the sustain time first (its length read now: a change applies at once) */
                held++;
                break;
            }
            if (hold_gate)
                break;
            stage = EASEL_ENV_DECAY;     /* released: the decay's first step on this sample */
            /* fall through */
        case EASEL_ENV_DECAY:
            if (q > rd)
                q -= rd;
            else {
                q = 0u;
                stage = EASEL_ENV_IDLE;
            }
            break;
        default:
            q = 0u;
            break;
        }
        out[i] = (float)q * ENV_INV_ONE;
    }
    e->q = q;
    e->held = held;
    e->stage = stage;
    e->level = n ? out[n - 1u] : (float)q * ENV_INV_ONE;
}

float easel_env_time_from_norm(float x)
{
    return EASEL_ENV_T_MIN * easel_exp2f(easel_clampf(x, 0.0f, 1.0f) * EASEL_ENV_T_OCT);
}

float easel_env_norm_from_time(float t)
{
    t = easel_clampf(t, EASEL_ENV_T_MIN, EASEL_ENV_T_MAX);
    return easel_clampf(easel_log2f(t * (1.0f / EASEL_ENV_T_MIN)) * (1.0f / EASEL_ENV_T_OCT), 0.0f, 1.0f);
}
