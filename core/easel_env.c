/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Attack / Sustain / Decay envelope. See easel_env.h. */
#include "easel_env.h"

static void env_attack(easel_env_t *e) { e->stage = EASEL_ENV_ATTACK; }

void easel_env_init(easel_env_t *e, float sample_rate)
{
    e->fs = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    e->level = 0.0f;
    e->hold = 0u;
    e->stage = EASEL_ENV_IDLE;
    e->gate = 0u;
    easel_env_set(e, 0.005f, 0.0f, 0.5f);
}

void easel_env_set(easel_env_t *e, float attack_s, float sustain_s, float decay_s)
{
    attack_s = easel_clampf(attack_s, 0.0005f, 20.0f);
    decay_s = easel_clampf(decay_s, 0.001f, 30.0f);
    e->sus_s = easel_clampf(sustain_s, 0.0f, 20.0f);
    e->ra = 1.0f / (attack_s * e->fs);
    e->rd = 1.0f / (decay_s * e->fs);
}

void easel_env_gate(easel_env_t *e, int gate, int trig)
{
    uint8_t g = gate ? 1u : 0u;
    if (trig || (g && !e->gate))
        env_attack(e);
    e->gate = g;
}

void easel_env_run(easel_env_t *e, float *out, uint32_t n)
{
    uint32_t i;
    float l = e->level;
    for (i = 0; i < n; i++) {
        switch (e->stage) {
        case EASEL_ENV_ATTACK:
            l += e->ra;
            if (l >= 1.0f) {
                l = 1.0f;
                e->stage = EASEL_ENV_SUSTAIN;
                e->hold = (uint32_t)(e->sus_s * e->fs + 0.5f);
            }
            break;
        case EASEL_ENV_SUSTAIN:
            if (e->hold)
                e->hold--;
            else if (!e->gate)
                e->stage = EASEL_ENV_DECAY;
            break;
        case EASEL_ENV_DECAY:
            l -= e->rd;
            if (l <= 0.0f) {
                l = 0.0f;
                e->stage = EASEL_ENV_IDLE;
            }
            break;
        default:
            l = 0.0f;
            break;
        }
        out[i] = l;
    }
    e->level = l;
}
