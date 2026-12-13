/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: Complex Oscillator. See easel_cx.h. */
#include "easel_cx.h"

#define EASEL_PITCH_MIN 8.18f

void easel_cx_params_default(easel_cx_params_t *p)
{
    p->pitch_hz = 440.0f;
    p->pitch_mod_oct = 0.0f;
    p->wave = EASEL_WAVE_SINE;
    p->pw = 0.5f;
    p->mod_track = 1u;
    p->mod_ratio = 1.0f;
    p->mod_hz = 5.0f;
    p->mod_wave = EASEL_WAVE_SINE;
    p->fm_index = 0.0f;
    p->fm_bw = 0.30f;
    p->tim_mod = 0.0f;
    p->am_depth = 0.0f;
    p->am_ring = 0u;
    p->fold_shape = EASEL_FOLD_SMOOTH;
    p->fold = 0.0f;
    p->fold_bw = 0.30f;
    p->fold_bias = 0.0f;
}

static easel_wave_t cx_wave(easel_wave_t w) { return ((uint32_t)w >= (uint32_t)EASEL_WAVE_COUNT) ? EASEL_WAVE_SINE : w; }

/* Field-wise copy + clamp (no struct copy: keeps the core free of memcpy calls at any optimisation level). */
static void cx_load(easel_cx_params_t *d, const easel_cx_params_t *s, float fs)
{
    d->pitch_hz      = easel_clampf(s->pitch_hz, EASEL_PITCH_MIN, 0.45f * fs);
    d->pitch_mod_oct = easel_clampf(s->pitch_mod_oct, 0.0f, 2.0f);
    d->wave          = cx_wave(s->wave);
    d->pw            = easel_clampf(s->pw, 0.02f, 0.98f);
    d->mod_track     = s->mod_track ? 1u : 0u;
    d->mod_ratio     = easel_clampf(s->mod_ratio, 0.125f, 16.0f);
    d->mod_hz        = easel_clampf(s->mod_hz, 0.02f, 5000.0f);
    d->mod_wave      = cx_wave(s->mod_wave);
    d->fm_index      = easel_clampf(s->fm_index, 0.0f, 4.0f);
    d->fm_bw         = easel_clampf(s->fm_bw, 0.05f, 8.0f);
    d->tim_mod       = easel_clampf(s->tim_mod, 0.0f, 1.0f);
    d->am_depth      = easel_clampf(s->am_depth, 0.0f, 1.0f);
    d->am_ring       = s->am_ring ? 1u : 0u;
    d->fold_shape    = ((uint32_t)s->fold_shape >= (uint32_t)EASEL_FOLD_COUNT) ? EASEL_FOLD_SMOOTH : s->fold_shape;
    d->fold          = easel_clampf(s->fold, 0.0f, 1.0f);
    d->fold_bw       = easel_clampf(s->fold_bw, 0.05f, 8.0f);
    d->fold_bias     = 0.0f;
}

void easel_cx_init(easel_cx_t *c, float sample_rate)
{
    uint32_t i;
    sample_rate = easel_clampf(sample_rate, 8000.0f, 192000.0f);
    c->sample_rate = sample_rate;
    c->inv_sr = 1.0f / sample_rate;
    easel_cx_params_default(&c->p);
    cx_load(&c->p, &c->p, sample_rate);
    easel_wv_init(&c->main, 0u, 0u);
    easel_wv_init(&c->main_prev, 0u, 0u);
    easel_wv_init(&c->mod, 0u, 0u);
    c->wave_prev = EASEL_WAVE_SINE;
    easel_wv_init(&c->mod_prev, 0u, 0u);
    c->mod_wave_prev = EASEL_WAVE_SINE;
    c->wave_cur = c->mod_wave_cur = EASEL_WAVE_SINE;
    c->xf_left = c->mxf_left = 0u;
    c->fold_cur = 0.0f; c->cap_cur = 0.0f; c->idx_cur = 0.0f; c->tim_cur = 0.0f; c->am_cur = 0.0f; c->pw_cur = 0.5f;
    c->oct_cur = 0.0f;
    c->oct_gain = 1.0f;
    c->m_ctl = 0.0f;
    c->m_last = 0.0f;
    c->ctl_pos = 0u;
    c->ctl_inc0 = 0u; c->ctl_end = 0u; c->ctl_base = 0u; c->ctl_q = 0; c->ctl_r = 0;
    c->cur_valid = 0u;
    for (i = 0u; i < EASEL_BLOCK_MAX; i++) { c->mod_buf[i] = 0.0f; c->xbuf[i] = 0.0f; }
}

void easel_cx_set(easel_cx_t *c, const easel_cx_params_t *p)
{
    cx_load(&c->p, p, c->sample_rate);   /* a new wave is taken at the next chunk (cx_fades) */
}

/* At a chunk's start: a wave that differs from the one running starts a cross-fade, unless one is under way (it then
 * waits: easel_cx_render_mod ends a piece where that fade ends, so it starts on the exact sample, however the caller
 * splits its calls). The outgoing generator is a copy of the running one: it goes on with its own BLEP pipeline. */
static void cx_fades(easel_cx_t *c)
{
    if (!c->cur_valid) {
        c->wave_cur = c->p.wave;
        c->mod_wave_cur = c->p.mod_wave;
        return;
    }
    if (!c->mxf_left && c->p.mod_wave != c->mod_wave_cur) {
        c->mod_prev = c->mod;
        c->mod_wave_prev = c->mod_wave_cur;
        c->mod_wave_cur = c->p.mod_wave;
        c->mxf_left = (uint16_t)EASEL_CX_XFADE;
    }
    if (!c->xf_left && c->p.wave != c->wave_cur) {
        c->main_prev = c->main;        /* 28-byte copy */
        c->wave_prev = c->wave_cur;
        c->wave_cur = c->p.wave;
        c->xf_left = (uint16_t)EASEL_CX_XFADE;
    }
}

/* the outgoing wave's weight at the sample with `left` samples of fade to go: 255/256 .. 0 */
static void cx_xfade(float *y, const float *old, uint32_t n, uint16_t *left)
{
    uint32_t i;
    for (i = 0u; i < n && *left; i++, (*left)--) {
        float a = (float)(*left - 1u) * (1.0f / (float)EASEL_CX_XFADE);
        y[i] += (old[i] - y[i]) * a;
    }
}

static void cx_chunk(easel_cx_t *c, float *out, float *mod_out, uint32_t n)
{
    const easel_cx_params_t *p = &c->p;
    const float fs = c->sample_rate, inv_n = 1.0f / (float)n;
    float f_mod, g_pm, tgt_oct, hz, idx_t, cap_t, mlast;
    float d_idx, d_fold, d_cap, d_tim, d_am, d_pw, fold_c, cap_c, tim_c, am_c;
    uint32_t i, inc_mod, inc_main;

    cx_fades(c);
    /* ---- modulator ---- */
    f_mod = easel_clampf(p->mod_track ? p->pitch_hz * p->mod_ratio : p->mod_hz, 0.02f, 0.45f * fs);
    inc_mod = easel_inc_from_turns(f_mod * c->inv_sr);
    if (!c->cur_valid) easel_wv_set_inc(&c->mod, inc_mod);
    easel_wv_run(&c->mod, c->mod_wave_cur, 0.5f, 0.0f, inc_mod, 0, 0.0f, 0.0f, n, c->mod_buf);
    if (c->mxf_left) {                 /* the modulator's wave changed: the old one fades out */
        easel_wv_run(&c->mod_prev, c->mod_wave_prev, 0.5f, 0.0f, inc_mod, 0, 0.0f, 0.0f, n, c->xbuf);
        cx_xfade(c->mod_buf, c->xbuf, n, &c->mxf_left);
    }

    /* ---- slow pitch modulation. Control update only on absolute 256-sample boundaries (ctl_pos == 0), so the result does
     * not depend on how render calls are split: fades out for a fast modulator, slope-limited, one exp2 per control block.
     * The integer increment ramp runs over the REMAINING steps of the control block; a piece ends exactly on the
     * Bresenham value of that line (q*n + r*n/R, all in int32: |r*n| < 2^16). ---- */
    if (c->ctl_pos == 0u) {
        g_pm = easel_clampf((60.0f - f_mod) * (1.0f / 30.0f), 0.0f, 1.0f);
        tgt_oct = p->pitch_mod_oct * g_pm * c->m_ctl;
        c->oct_cur += easel_clampf(tgt_oct - c->oct_cur, -0.5f, 0.5f);
        c->oct_gain = (c->oct_cur != 0.0f) ? easel_exp2f(c->oct_cur) : 1.0f;
    }
    hz = p->pitch_hz * c->oct_gain;
    inc_main = easel_inc_from_turns(hz * c->inv_sr);
    if (!c->cur_valid) {
        easel_wv_set_inc(&c->main, inc_main); easel_wv_set_inc(&c->main_prev, inc_main);
        c->ctl_inc0 = inc_main; c->ctl_end = inc_main; c->ctl_base = 0u; c->ctl_q = 0; c->ctl_r = 0;
    } else {
        int32_t i, rem, delta;
        if (c->ctl_pos == 0u || inc_main != c->ctl_end) {      /* new line: block start, or pitch_hz changed mid-block */
            easel_dinc_t k = easel_dinc(c->main.inc, inc_main, EASEL_BLOCK_MAX - c->ctl_pos);
            c->ctl_inc0 = c->main.inc; c->ctl_end = inc_main; c->ctl_base = c->ctl_pos; c->ctl_q = k.q; c->ctl_r = k.r;
        }
        i = (int32_t)(c->ctl_pos + n - c->ctl_base);
        rem = (int32_t)(EASEL_BLOCK_MAX - c->ctl_base);
        delta = c->ctl_q * i + (c->ctl_r * i) / rem;
        inc_main = c->ctl_inc0 + (uint32_t)delta;
        if (inc_main > EASEL_INC_MAX) inc_main = EASEL_INC_MAX;
    }

    /* ---- targets with their bandwidth limits ---- */
    idx_t = p->fm_index;
    if (idx_t > 0.0f && p->fm_bw < 8.0f) {          /* Carson: highest sideband ~ f_c + (beta+1) f_m <= fm_bw * fs */
        float bmax = (p->fm_bw * fs - p->pitch_hz) / f_mod - 1.0f, imax;
        if (!(bmax > 0.0f)) bmax = 0.0f;
        imax = bmax * EASEL_INV_TWO_PI;
        if (idx_t > imax) idx_t = imax;
    }
    cap_t = EASEL_FOLD_BETA_MAX;                      /* smooth-fold drive cap: beta <= fold_bw * fs / f - 1 */
    if (p->fold_bw < 8.0f) cap_t = easel_clampf(p->fold_bw * fs / p->pitch_hz - 1.0f, 0.0f, EASEL_FOLD_BETA_MAX);

    if (!c->cur_valid) {
        c->fold_cur = p->fold; c->cap_cur = cap_t; c->idx_cur = idx_t;
        c->tim_cur = p->tim_mod; c->am_cur = p->am_depth; c->pw_cur = p->pw;
    }
    d_idx = (idx_t - c->idx_cur) * inv_n;
    d_fold = (p->fold - c->fold_cur) * inv_n;
    d_cap = (cap_t - c->cap_cur) * inv_n;
    d_tim = (p->tim_mod - c->tim_cur) * inv_n;
    d_am = (p->am_depth - c->am_cur) * inv_n;
    d_pw = (p->pw - c->pw_cur) * inv_n;

    /* ---- main oscillator (PM + BLEP/BLAMP); after a change, the previous wave fades out (EASEL_CX_XFADE samples) ---- */
    easel_wv_run(&c->main, c->wave_cur, c->pw_cur, d_pw, inc_main, c->mod_buf, c->idx_cur, d_idx, n, out);
    if (c->xf_left) {
        easel_wv_run(&c->main_prev, c->wave_prev, c->pw_cur, d_pw, inc_main, c->mod_buf, c->idx_cur, d_idx, n, c->xbuf);
        cx_xfade(out, c->xbuf, n, &c->xf_left);
    }

    /* ---- fold + AM + clip, per sample, with the modulator delayed like the wave ---- */
    mlast = c->m_last;
    fold_c = c->fold_cur; cap_c = c->cap_cur; tim_c = c->tim_cur; am_c = c->am_cur;
    for (i = 0u; i < n; i++) {
        float md = (i == 0u) ? mlast : c->mod_buf[i - 1u];
        float x = out[i], t = easel_clampf(fold_c + tim_c * md, 0.0f, 1.0f), g;
        if (mod_out) mod_out[i] = c->mod_buf[i];    /* the modulator as heard: the PM's own samples (one sample late) */
        if (t > 0.0f) {
            if (p->fold_shape == EASEL_FOLD_HARD) x = easel_fold_hard(x, 1.0f + 15.0f * t);
            else { float beta = cap_c * t; if (beta > 0.0f) x = easel_fold_smooth(x, beta); }
        }
        g = p->am_ring ? (1.0f - am_c + am_c * md) : (1.0f - 0.5f * am_c * (1.0f - md));
        x *= g;
        if (x != x) x = 0.0f;
        out[i] = (x > 1.0f) ? 1.0f : ((x < -1.0f) ? -1.0f : x);
        fold_c += d_fold; cap_c += d_cap; tim_c += d_tim; am_c += d_am;
    }
    c->fold_cur = p->fold; c->cap_cur = cap_t; c->idx_cur = idx_t;
    c->tim_cur = p->tim_mod; c->am_cur = p->am_depth; c->pw_cur = p->pw;
    c->m_last = c->mod_buf[n - 1u];
    c->ctl_pos += n;
    if (c->ctl_pos >= EASEL_BLOCK_MAX) { c->ctl_pos = 0u; c->m_ctl = c->m_last; }
    c->cur_valid = 1u;
}

void easel_cx_render_mod(easel_cx_t *c, float *out, float *mod_out, uint32_t n)
{
    while (n > 0u) {
        uint32_t room = EASEL_BLOCK_MAX - c->ctl_pos;        /* never cross a control boundary inside a piece */
        uint32_t t;
        if (c->xf_left && c->p.wave != c->wave_cur && c->xf_left < room)
            room = c->xf_left;                                /* a change waits: end the piece where the fade ends */
        if (c->mxf_left && c->p.mod_wave != c->mod_wave_cur && c->mxf_left < room)
            room = c->mxf_left;
        t = (n > room) ? room : n;
        cx_chunk(c, out, mod_out, t);
        out += t;
        if (mod_out) mod_out += t;
        n -= t;
    }
}

void easel_cx_render(easel_cx_t *c, float *out, uint32_t n) { easel_cx_render_mod(c, out, 0, n); }

float easel_cx_mod_last(const easel_cx_t *c) { return c->m_last; }

uint32_t easel_cx_main_phase(const easel_cx_t *c, uint32_t *inc)
{
    if (inc)
        *inc = c->main.inc;
    return c->main.ph;
}

float easel_cx_mod_hz(const easel_cx_t *c)
{
    return easel_clampf(c->p.mod_track ? c->p.pitch_hz * c->p.mod_ratio : c->p.mod_hz, 0.02f, 0.45f * c->sample_rate);
}
