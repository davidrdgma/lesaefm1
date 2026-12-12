/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the modulation matrix. See easel_matrix.h. */
#include "easel_matrix.h"

static const easel_mx_src_info_t SRC_INFO[EASEL_MX_SRC_COUNT] = {
    {"MODOSC", "", -1.0f, 1.0f}, {"ENV", "", 0.0f, 1.0f}, {"PULSER", "", 0.0f, 1.0f},
    {"RND1", "", -1.0f, 1.0f}, {"RND2", "", -1.0f, 1.0f}, {"RND3", "", -1.0f, 1.0f}, {"RND4", "", -1.0f, 1.0f},
    {"SEQ", "", 0.0f, 1.0f}, {"PRESSURE", "", -1.0f, 1.0f},
};
static const easel_mx_dst_info_t DST_INFO[EASEL_MX_DST_COUNT] = {
    {"PITCH", "st", 24.0f, 0u, 0u}, {"PM", "turns", 2.0f, 1u, 0u}, {"TIMBRE", "", 1.0f, 1u, 0u},
    {"AM", "", 1.0f, 1u, 0u}, {"MODFREQ", "oct", 4.0f, 1u, 0u}, {"LPG1", "", 1.0f, 0u, 1u},
    {"LPG2", "", 1.0f, 0u, 1u}, {"PERIOD", "oct", 4.0f, 0u, 0u},
};

const easel_mx_src_info_t *easel_mx_src_info(uint32_t s) { return s < EASEL_MX_SRC_COUNT ? &SRC_INFO[s] : 0; }
const easel_mx_dst_info_t *easel_mx_dst_info(uint32_t d) { return d < EASEL_MX_DST_COUNT ? &DST_INFO[d] : 0; }

void easel_mx_init(easel_mx_t *m, float sample_rate)
{
    uint32_t i;
    float fs = easel_clampf(sample_rate, 8000.0f, 192000.0f), t = (float)EASEL_MX_TICK;
    for (i = 0; i < EASEL_MX_SLOTS; i++) {
        m->c[i].src = m->c[i].dst = 0u;
        m->c[i].on = m->c[i].used = 0u;
        m->c[i].depth = 0.0f;
        m->cur_src[i] = m->cur_dst[i] = 0u;
        m->dup[i] = m->dying[i] = 0u;
        m->g[i] = 0.0f;
    }
    for (i = 0; i < EASEL_MX_SRC_COUNT; i++)
        m->src[i] = 0.0f;
    for (i = 0; i < EASEL_MX_DST_COUNT; i++)
        m->out[i] = m->prev[i] = m->acc[i] = 0.0f;
    m->a_smooth = t / (EASEL_MX_TAU_SMOOTH * fs + t);
    m->g_step = t / (EASEL_MX_SLEW_S * fs);
    m->pos = 0u;
    m->ticks = 0u;
}

/* a slot is a duplicate when a lower live slot asks for the same pair: it adds nothing (the lower one wins) */
static void mx_dups(easel_mx_t *m)
{
    uint32_t i, j;
    for (i = 0; i < EASEL_MX_SLOTS; i++) {
        m->dup[i] = 0u;
        if (!m->c[i].used || m->dying[i])
            continue;
        for (j = 0; j < i; j++)
            if (m->c[j].used && !m->dying[j] && m->c[j].src == m->c[i].src && m->c[j].dst == m->c[i].dst) {
                m->dup[i] = 1u;
                break;
            }
    }
}

int easel_mx_set(easel_mx_t *m, uint32_t slot, easel_mx_src_t s, easel_mx_dst_t d, float depth, int on)
{
    easel_mx_conn_t *c;
    if (slot >= EASEL_MX_SLOTS || (uint32_t)s >= (uint32_t)EASEL_MX_SRC_COUNT || (uint32_t)d >= (uint32_t)EASEL_MX_DST_COUNT)
        return 0;
    c = &m->c[slot];
    if (!(depth == depth))
        depth = 0.0f;
    if (!c->used || (m->dying[slot] && m->g[slot] == 0.0f)) {   /* a new connection: it sounds on its route at once */
        m->cur_src[slot] = (uint8_t)s;
        m->cur_dst[slot] = (uint8_t)d;
        m->g[slot] = 0.0f;
    }
    c->src = (uint8_t)s;
    c->dst = (uint8_t)d;
    c->depth = easel_clampf(depth, -1.0f, 1.0f);
    c->on = on ? 1u : 0u;
    c->used = 1u;
    m->dying[slot] = 0u;
    mx_dups(m);
    return 1;
}

int easel_mx_connect(easel_mx_t *m, easel_mx_src_t s, easel_mx_dst_t d, float depth)
{
    uint32_t i, free_i = EASEL_MX_SLOTS;
    for (i = 0; i < EASEL_MX_SLOTS; i++) {
        if (m->c[i].used && !m->dying[i] && m->c[i].src == (uint8_t)s && m->c[i].dst == (uint8_t)d)
            return easel_mx_set(m, i, s, d, depth, 1) ? (int)i : -1;   /* the pair has its slot: no second cord */
        if (!m->c[i].used && free_i == EASEL_MX_SLOTS)
            free_i = i;
    }
    if (free_i == EASEL_MX_SLOTS)
        return -1;
    return easel_mx_set(m, free_i, s, d, depth, 1) ? (int)free_i : -1;
}

void easel_mx_remove(easel_mx_t *m, uint32_t slot)
{
    if (slot >= EASEL_MX_SLOTS || !m->c[slot].used)
        return;
    m->dying[slot] = 1u;
    m->c[slot].on = 0u;
    mx_dups(m);                           /* a duplicate of it, if any, takes over (and fades in) */
}

void easel_mx_set_source(easel_mx_t *m, easel_mx_src_t s, float v)
{
    if ((uint32_t)s >= (uint32_t)EASEL_MX_SRC_COUNT)
        return;
    m->src[s] = (v == v) ? easel_clampf(v, SRC_INFO[s].lo, SRC_INFO[s].hi) : 0.0f;
}

void easel_mx_tick(easel_mx_t *m)
{
    float *sum = m->acc;
    uint32_t i;
    const float step = m->g_step;
    for (i = 0; i < EASEL_MX_DST_COUNT; i++) {
        m->prev[i] = m->out[i];
        sum[i] = 0.0f;
    }
    for (i = 0; i < EASEL_MX_SLOTS; i++) {             /* in slot order; reads src[] only, writes sum[] only */
        easel_mx_conn_t *c = &m->c[i];
        float want, g;
        if (!c->used)
            continue;
        want = (c->on && !m->dying[i] && !m->dup[i] && c->src == m->cur_src[i] && c->dst == m->cur_dst[i])
             ? c->depth : 0.0f;
        g = m->g[i];
        if (g < want)
            g = (g + step < want) ? g + step : want;
        else if (g > want)
            g = (g - step > want) ? g - step : want;
        m->g[i] = g;
        if (g == 0.0f) {
            if (m->dying[i]) {                         /* faded out: the slot is free */
                c->used = c->on = 0u;
                m->dying[i] = 0u;
            } else {                                   /* silent: a new route can take over */
                m->cur_src[i] = c->src;
                m->cur_dst[i] = c->dst;
            }
            continue;
        }
        sum[m->cur_dst[i]] += g * m->src[m->cur_src[i]];
    }
    for (i = 0; i < EASEL_MX_DST_COUNT; i++) {
        float s = easel_clampf(sum[i], -1.0f, 1.0f);   /* saturation: never past full scale */
        if (DST_INFO[i].smooth) {
            float o = m->out[i] + (s - m->out[i]) * m->a_smooth;
            if (s == 0.0f && o > -1e-7f && o < 1e-7f)  /* back at rest: exactly 0 (no denormals, not busy) */
                o = 0.0f;
            m->out[i] = o;
        } else {
            m->out[i] = s;
        }
    }
    m->ticks++;
}

uint32_t easel_mx_until_tick(const easel_mx_t *m) { return EASEL_MX_TICK - m->pos; }

void easel_mx_advance(easel_mx_t *m, uint32_t n) { m->pos = (m->pos + n) % EASEL_MX_TICK; }

int easel_mx_busy(const easel_mx_t *m)
{
    uint32_t i;
    for (i = 0; i < EASEL_MX_SLOTS; i++)
        if (m->c[i].used)
            return 1;
    for (i = 0; i < EASEL_MX_DST_COUNT; i++)
        if (m->out[i] != 0.0f || m->prev[i] != 0.0f)
            return 1;
    return 0;
}

float easel_mx_value(const easel_mx_t *m, easel_mx_dst_t d)
{
    return (uint32_t)d < (uint32_t)EASEL_MX_DST_COUNT ? m->out[d] * DST_INFO[d].scale : 0.0f;
}

void easel_mx_ramp_add(const easel_mx_t *m, easel_mx_dst_t d, float *buf, uint32_t n)
{
    uint32_t i;
    float a, step;
    if ((uint32_t)d >= (uint32_t)EASEL_MX_DST_COUNT || (m->out[d] == 0.0f && m->prev[d] == 0.0f))
        return;
    step = (m->out[d] - m->prev[d]) * DST_INFO[d].scale * (1.0f / (float)EASEL_MX_TICK);
    a = m->prev[d] * DST_INFO[d].scale;
    for (i = 0; i < n; i++)               /* from the tick's position, not accumulated: the same however it is split */
        buf[i] += a + step * (float)(m->pos + i + 1u);   /* lands on out at the tick's last sample */
}

float easel_mx_modosc_gain(float hz)
{
    return easel_clampf((EASEL_MX_MODOSC_HI - hz) * (1.0f / (EASEL_MX_MODOSC_HI - EASEL_MX_MODOSC_LO)), 0.0f, 1.0f);
}
