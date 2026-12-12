/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The template app: every control on the screen as it arrives, by the name the app knows it by (plat.h B_*, EN_*,
 * the keys), and a few of them doing something: the keys play a voice and go out over USB-MIDI (MIDI in plays it
 * too), OCT- / OCT+ set the octave, PRESET the wave, MASTER the volume, SAVE stores the settings; the keys are
 * played with velocity and pressure (lib/touch.h), shown on them. One of each thing the platform offers, kept short. Part of the unity build (device/unity.c, host/plat_host.c), after the platform:
 * gfx.c and announce.c are in scope. */
#include "fastmath.h"
#include "easel_cx.h"                  /* EASEL core (core/): pure C99, no platform headers */
#include "easel_env.h"                 /* attack / sustain / decay */
#include "easel_vactrol.h"             /* the low pass gate's cell */
#include "easel_lpg.h"                 /* low pass gate: VCA, LPF, BOTH */
#include "easel_mix.h"                 /* the two channels' mixer */
#include "easel_pulser.h"              /* the pulser (and core/easel_events.h) */
#include "easel_random.h"              /* the Source of Uncertainty */
#include "easel_seq.h"                 /* the five-stage sequencer */
#include "easel_spring.h"              /* the spring reverb */
#include "easel_matrix.h"              /* the modulation matrix */
#include "easel_glide.h"               /* portamento */
#include "easel_arp.h"                 /* the arpeggiator */
#include "easel_clock.h"               /* MIDI clock in */

/* The spring reverb (core/easel_spring) after the mixer, before MASTER; off at boot (the output bit for bit). The
 * REVERB page (FX) sets K1 the amount, K2 the decay, K3 the damping, K4 the spring's character (not saved). The
 * springs ring on after the notes end; the amount glides; the wet sum is rounded off above half scale (the dry mix
 * never reaches it), so nothing clips at any MASTER. */
static easel_spring_t spring;
static const uint16_t RVB_MS[] = {200, 300, 500, 700, 1000, 1500, 2000, 3000, 4000, 5000, 6000, 8000, 10000};
#define RVB_N ((int32_t)(sizeof RVB_MS / sizeof RVB_MS[0]))
static volatile int32_t rvb_amt;         /* K1: % */
static volatile int32_t rvb_dec_i = 6;   /* K2: RVB_MS index: 2 s */
static volatile int32_t rvb_damp = 50;   /* K3: % */
static volatile int32_t rvb_char = 50;   /* K4: % */
static int32_t rvb_ms(void) { return RVB_MS[clamp(rvb_dec_i, 0, RVB_N - 1)]; }
#include "easel_notes.h"               /* held-note stack, last-note priority */
#include "easel_pitch.h"               /* MIDI note -> Hz, A4 = 440 */

#define SET_MAGIC 0x54504C31u            /* "TPL1": the settings record; another magic loads defaults */
typedef struct {
    uint32_t magic;
    int8_t octave;                       /* -2 .. +2 */
    uint8_t wave;                        /* 0 sine, 1 triangle */
    uint8_t ble_off;                     /* Bluetooth switched off (REC held); 0, the default: on */
    uint8_t rsv[1];
} settings_t;
static settings_t set;
static uint8_t set_dirty;                /* changed since the last save: SAVE is lit */

static const char *const WAVE_NAME[] = {"SINE", "TRIANGLE", "SAW", "PULSE"};   /* = easel_wave_t (PRESET) */
#define WAVES 4u
/* the controls by their names in plat.h, in its order */
static const char *const BTN_NAME[NB] = {"FX", "SEL", "ENV", "LFO", "EDIT", "GLO", "HOME", "SAVE", "ARP", "SEQ",
                                         "PLAY", "REC", "OCT-", "OCT+"};
static const char *const ENC_NAME[NE] = {"SELECT", "ALGO", "PRESET", "K1", "K2", "K3", "K4"};

/* ------------------------------------------------------------------ voice --- */
/* One monophonic voice, last-note priority. Two writers want the note state: the keyboard (main loop, input()) and
 * MIDI in (audio interrupt, midi_in()). Only the audio interrupt touches the stack: the main loop posts key events
 * to a single-producer / single-consumer ring (kbd_post / kbd_drain), so nothing is shared by two writers. */
static volatile int32_t voice_note = -1;     /* the sounding note: top of the stack, -1 = none (audio interrupt writes) */
static volatile float voice_vel = 1.0f;      /* the note's velocity, 0..1 */
static float voice_level, gain_now;      /* gain_now glides to MASTER: no step at a block's edge */
/* EASEL prototype: the complex oscillator (core/easel_cx), sine or triangle (PRESET), pitched by the note
 * (core/easel_pitch). Provisional controls, not saved (they start at zero: the plain oscillator):
 * K1 the modulator's frequency as a ratio of the note's, K2 the PM index, K3 the (smooth) fold, K4 the AM depth.
 * Timbre modulation and pitch modulation stay off. */
static easel_cx_t osc;
static easel_cx_params_t osc_par;        /* touched only by the audio interrupt, after app_init */
static float osc_buf[APP_BLOCK];
static volatile uint8_t drone_on;        /* PLAY latches the sound on, whatever the keys do */
static const uint16_t MOD_RATIO_X1000[] = {125, 250, 500, 750, 1000, 1250, 1500, 2000, 2500, 3000, 3500, 4000,
                                           5000, 6000, 7000, 8000, 12000, 16000};
#define MOD_RATIO_N ((int32_t)(sizeof MOD_RATIO_X1000 / sizeof MOD_RATIO_X1000[0]))
#define MOD_RATIO_DEFAULT 4              /* 1.000 */
#define PM_IDX_MAX 80                    /* K2: 0..80 steps of 0.05 turns = 0..4 (easel_cx fm_index range) */
#define PCT_MAX 100                      /* K3, K4: 0..100 % */
static volatile int32_t mod_ratio_i = MOD_RATIO_DEFAULT; /* K1: index into MOD_RATIO_X1000 (main loop writes) */
static volatile int32_t pm_idx_q;        /* K2: PM index in 0.05 turns */
static volatile int32_t fold_pct;        /* K3: fold amount, % */
static volatile int32_t am_pct;          /* K4: AM depth, % (unipolar) */

/* The oscillators' other controls (core/easel_cx: all of it was there; nothing saved, the boot values give the
 * previous sound bit for bit). PRESET: the main wave (sine, triangle, saw, pulse). SEL: the MODOSC page (K1 the
 * modulator's wave, K2 its mode: TRACK = the note x ratio (OSC K1), FREE = its own frequency, K3 that frequency by
 * semitone (0.02 Hz .. 5 kHz: sub-audio to audio), K4 fine, cents), SEL again: MODDST (K1 pitch modulation, octaves
 * x 100 for m = +-1: a slow modulator only, the core fades it above ~30..60 Hz; K2 timbre modulation: the modulator
 * drives the fold, %; K3 the main pulse width, %; K4 shows the main wave), SEL again: OSC.
 * Each control is a row of OSC_PARAM: an id, a range, a default, a unit, its value; param_norm / param_set_norm read
 * and write any of them as 0..1. A modulation matrix or presets will address them by id (not done yet). */
enum { MODE_TRACK, MODE_FREE, MODE_COUNT };
static const char *const MODE_NAME[MODE_COUNT] = {"TRACK", "FREE"};
enum { U_PLAIN, U_WAVE, U_MODE, U_HZ, U_CENT, U_PCT };
enum { P_MOD_WAVE, P_MOD_MODE, P_MOD_NOTE, P_MOD_FINE, P_PITCH_MOD, P_TIM_MOD, P_PW, P_COUNT };
static volatile int32_t osc_pv[P_COUNT] = {0, MODE_TRACK, -8, 0, 0, 0, 50};   /* the values, at their defaults */
typedef struct { const char *name; int16_t lo, hi, def; uint8_t unit; } param_t;
static const param_t OSC_PARAM[P_COUNT] = {
    {"MOD WAVE", 0, (int16_t)WAVES - 1, 0, U_WAVE},          /* easel_wave_t */
    {"MODE", 0, MODE_COUNT - 1, MODE_TRACK, U_MODE},
    {"FREQ", -104, 111, -8, U_HZ},                           /* MIDI-style note: 440 * 2^((n - 69) / 12) Hz; -8: 5.1 Hz */
    {"FINE", -100, 100, 0, U_CENT},
    {"PITCH", 0, 200, 0, U_PLAIN},                           /* octaves x 100 */
    {"TIMBRE", 0, 100, 0, U_PCT},
    {"PW", 2, 98, 50, U_PCT},
};
static float param_norm(int id)          /* 0..1 over its range */
{
    const param_t *p = &OSC_PARAM[id];
    return (float)(osc_pv[id] - p->lo) / (float)(p->hi - p->lo);
}
static void param_set_norm(int id, float x)   /* (for a matrix / presets: not used yet) */
{
    const param_t *p = &OSC_PARAM[id];
    osc_pv[id] = p->lo + (int32_t)(fm_clampf(x, 0.0f, 1.0f) * (float)(p->hi - p->lo) + 0.5f);
}
static void param_turn(int id, int32_t e) { osc_pv[id] = clamp(osc_pv[id] + e, OSC_PARAM[id].lo, OSC_PARAM[id].hi); }
static float mod_free_hz(void)           /* the modulator's own frequency (FREE) */
{
    return 440.0f * easel_exp2f(((float)(osc_pv[P_MOD_NOTE] - 69) + (float)osc_pv[P_MOD_FINE] * 0.01f) * (1.0f / 12.0f));
}
static void osc_params_apply(easel_cx_params_t *p)   /* the new controls into the core's parameters */
{
    p->mod_wave = (easel_wave_t)osc_pv[P_MOD_WAVE];
    p->mod_track = osc_pv[P_MOD_MODE] == MODE_TRACK ? 1u : 0u;
    p->mod_hz = mod_free_hz();
    p->pitch_mod_oct = (float)osc_pv[P_PITCH_MOD] / 100.0f;
    p->tim_mod = (float)osc_pv[P_TIM_MOD] / 100.0f;
    p->pw = (float)osc_pv[P_PW] / 100.0f;    /* 50 / 100: exactly the core's default 0.5 */
}

/* The low pass gate after the oscillator: envelope (gate: a note or the drone; strikes: note-ons, the pulser, the
 * sequencer, ROUTE K2) -> vactrol -> LPG. Off at boot (the bypass: the previous voice, bit for bit); turning it on or
 * off crossfades the two paths over LPG_XF samples. The ENV page sets K1 attack, K2 sustain, K3 decay, K4 the LPG mode,
 * and ALGO the envelope's mode (provisional, not saved): SUSTAINED (at boot: the previous envelope) holds the top while
 * a key or the drone holds the gate; TRANSIENT gives the whole attack, sustain time and decay at each strike whatever
 * the gate (the 208's switch: pulser or sequencer strikes over a held drone, percussion). Times 1 ms .. 60 s. */
static easel_env_t env;
static easel_vactrol_t vac;
static easel_lpg_t lpg;
static float ctl_buf[APP_BLOCK], lpg_buf[APP_BLOCK];
static float env_cv[APP_BLOCK];          /* the envelope's output this block, 0..1, untouched: the LPGs' drives are copies
                                          * (a modulation matrix will read it as a source: not done yet) */
static const uint16_t TIME_MS[] = {1, 2, 3, 5, 7, 10, 15, 20, 30, 50, 70, 100, 150, 200, 300, 500, 700, 1000, 1500,
                                   2000, 3000, 5000, 7000, 10000, 15000, 20000, 30000, 60000};   /* the slow drones' */
#define TIME_N ((int32_t)(sizeof TIME_MS / sizeof TIME_MS[0]))
enum { LPG_OFF, LPG_VCA, LPG_LPF, LPG_BOTH, LPG_MODES };
static const char *const LPG_NAME[LPG_MODES] = {"OFF", "VCA", "LPF", "BOTH"};
static const char *const ENV_MODE_NAME[EASEL_ENV_MODES] = {"SUSTAINED", "TRANSIENT"};
#define LPG_XF 256
static volatile int32_t env_a_i = 3;     /* K1 (ENV page): attack, TIME_MS index: 5 ms */
static volatile int32_t env_s_i;         /* K2: sustain, 0 = none, else TIME_MS[i - 1] */
static volatile int32_t env_d_i = 15;    /* K3: decay: 500 ms */
static volatile int32_t lpg_mode_i;      /* K4: LPG_OFF.. */
static volatile int32_t env_mode_i = EASEL_ENV_SUSTAINED;   /* ALGO (ENV page): the envelope's mode */
static uint8_t env_trig;                 /* a note-on since the last block (audio interrupt only) */
static float lpg_level = 0.25f, tail_vel = 1.0f;   /* the LPG path's level: the last note's velocity, kept for the tail */
static int32_t lpg_mix;                  /* 0 = bypass .. LPG_XF = the LPG path */
/* Channel 2 (Music Easel 208): the modulation oscillator's own signal (easel_cx_render_mod: the samples that drive the
 * PM, no second oscillator) -> its own vactrol and LPG. Each LPG takes its drive from a control source: today the
 * envelope or OPEN (a steady 1); later the pulser, random, the sequencer (add to SRC_*, src_fill). Channel 1 keeps the
 * envelope (lpg1_src). The mixer (core/easel_mix) sums channel 1 (the voice as before) and channel 2; the MIX page
 * (GLO) sets K1 level 1, K2 level 2, K3 LPG 2's mode, K4 its source (not saved). At boot 100 % / 0 %: the previous
 * output, bit for bit. Each channel is at most 0.25 of full scale: both at 100 % stay at -6 dBFS before MASTER. */
enum { SRC_ENV, SRC_OPEN, SRC_PULSE, SRC_SEQ, SRC_COUNT };
static const char *const SRC_NAME[SRC_COUNT] = {"ENV", "OPEN", "PULSE", "SEQ"};
static easel_vactrol_t vac2;
static easel_lpg_t lpg2;
static easel_mix_t mixer;
static float mod_buf[APP_BLOCK], cell2_buf[APP_BLOCK];
static volatile int32_t mix1_pct = 100;  /* K1 (MIX page): channel 1's level, % */
static volatile int32_t mix2_pct;        /* K2: channel 2's level, %: muted at boot */
static volatile int32_t lpg2_mode_i = EASEL_LPG_BOTH;   /* K3: LPG 2's mode (VCA, LPF, BOTH: no bypass) */
static volatile int32_t lpg2_src = SRC_ENV;             /* K4: LPG 2's control source */

/* The pulser and the Source of Uncertainty (core/easel_pulser, core/easel_random), off at boot. The pulser fires on
 * its own (CYCLE) or once per trigger (TRIG: the ARP button, and note-ons when EXT is KEYS); its decaying ramp can be
 * either LPG's source (SRC_PULSE), its firings can strike the envelope and new random values. Events
 * (core/easel_events.h) cut the block at the sample they happen: the envelope, the pitch and the timbre change there.
 * Random value 0 -> pitch (held: steps, +-depth semitones), 1 -> timbre (smoothed, tau RND_TAU: adds to the fold);
 * 2 and 3 are free. The sequencer will be one more event source (its events into the same list) and one more
 * control source (SRC_*). Pages: LFO -> PULSE (K1 mode, K2 period, K3 random -> pitch, K4 random -> timbre), LFO again
 * -> ROUTE (K1 LPG 1's source, K2 what strikes the envelope, K3 the pulser's external trigger, K4 what triggers the
 * random values). Nothing of it is saved. */
static easel_pulser_t pulser;
static easel_random_t rnd;
static easel_events_t pev;               /* the pulser's firings this block (audio interrupt only) */
static float pulse_cv[APP_BLOCK];
#define RND_SEED 0x2081EA5Eu             /* the same values at every boot: reproducible (tests) */
#define RND_TAU 0.04f                    /* the timbre's smoothing, s */
static const uint16_t PERIOD_MS[] = {10, 20, 30, 50, 70, 100, 150, 200, 250, 300, 400, 500, 700, 1000, 1500, 2000,
                                     3000, 5000, 10000};
#define PERIOD_N ((int32_t)(sizeof PERIOD_MS / sizeof PERIOD_MS[0]))
static const char *const PULSE_NAME[EASEL_PULSER_COUNT] = {"OFF", "TRIG", "CYCLE"};
enum { TRIG_KEYS, TRIG_PULSE, TRIG_BOTH, TRIG_SEQ, TRIG_COUNT };   /* what strikes the envelope / the random values */
static const char *const TRIG_NAME[TRIG_COUNT] = {"KEYS", "PULSE", "BOTH", "SEQ"};
enum { EVB_KEYS = 1, EVB_PULSE = 2, EVB_SEQ = 4 };        /* the event sources, as bits */
static const uint8_t TRIG_MASK[TRIG_COUNT] = {EVB_KEYS, EVB_PULSE, EVB_KEYS | EVB_PULSE, EVB_SEQ};
enum { EXT_OFF, EXT_KEYS, EXT_COUNT };   /* the pulser's external trigger */
static const char *const EXT_NAME[EXT_COUNT] = {"OFF", "KEYS"};
static volatile int32_t pulse_mode_i;    /* PULSE page K1: EASEL_PULSER_OFF.. */
static volatile int32_t pulse_per_i = 8; /* K2: PERIOD_MS index: 250 ms */
static volatile int32_t rnd_pitch_st;    /* K3: random -> pitch, +- semitones, 0..24 */
static volatile int32_t rnd_tim_pct;     /* K4: random -> timbre (fold), 0..100 % */
static volatile int32_t lpg1_src = SRC_ENV;       /* ROUTE page K1: LPG 1's control source */
static volatile int32_t env_trig_src = TRIG_KEYS; /* K2: what strikes the envelope */
static volatile int32_t pulse_ext = EXT_OFF;      /* K3: note-ons trigger the pulser */
static volatile int32_t rnd_trig_src = TRIG_PULSE;/* K4: what draws new random values */
static volatile uint8_t pulse_manual_req;         /* the ARP button: main loop -> audio interrupt */
static int32_t period_ms(void) { return PERIOD_MS[clamp(pulse_per_i, 0, PERIOD_N - 1)]; }

/* The five-stage sequencer (core/easel_seq), off at boot. It advances on the SEQ button (manual), on the pulser's
 * firings and / or on note-ons (ADVANCE); a reset (HOME) puts it back on stage 1. Its held value can be either LPG's
 * source (SRC_SEQ), a pitch offset (quantised to semitones, 0..+depth) and a timbre offset (smoothed, SEQ_TAU: adds
 * to the fold); its pulses (the stages whose pulse is on) can strike the envelope and draw random values. The events
 * only flow one way, keys / buttons -> pulser -> sequencer -> envelope / random: nothing it sends reaches the
 * pulser or the sequencer itself, so no trigger loop can form. Pages: EDIT -> SEQ (K1 advance, K2 length, K3 -> pitch,
 * K4 -> timbre), EDIT again -> STAGES (K1 the stage edited, K2 its value, K3 its pulse, K4 the stage playing). */
static easel_seq_t seq;
static easel_events_t adv_ev, sev, cut_ev;   /* advances, the sequencer's pulses, where the block is cut */
static float seq_cv[APP_BLOCK];
static float seq_sm;                     /* the sequencer's value, smoothed for the timbre */
#define SEQ_TAU 0.02f
enum { ADV_OFF, ADV_MAN, ADV_PULSE, ADV_KEYS, ADV_BOTH, ADV_COUNT };   /* what advances the sequencer (MAN: the button) */
static const char *const ADV_NAME[ADV_COUNT] = {"OFF", "MANUAL", "PULSE", "KEYS", "P+K"};
static volatile int32_t seq_adv_i;       /* SEQ page K1: ADV_OFF: the sequencer stands still */
static volatile int32_t seq_len = 5;     /* K2: 3..5 */
static volatile int32_t seq_pitch_st;    /* K3: value -> pitch, 0..24 semitones at value 1 */
static volatile int32_t seq_tim_pct;     /* K4: value -> timbre (fold), 0..100 % at value 1 */
static volatile int32_t seq_val[EASEL_SEQ_STAGES] = {0, 25, 50, 75, 100};   /* STAGES page: the values, % */
static volatile uint8_t seq_pulse_on[EASEL_SEQ_STAGES] = {1, 1, 1, 1, 1};    /* and their pulses */
static volatile int32_t seq_sel;         /* STAGES page K1: the stage edited, 0..4 */
static volatile uint8_t seq_step_req, seq_reset_req;   /* the SEQ and HOME buttons: main loop -> audio interrupt */

static void src_fill(int32_t src, float *drive, uint32_t a, uint32_t b)   /* an LPG's drive from its source, a..b-1 */
{
    uint32_t i;
    for (i = a; i < b; i++)
        drive[i] = src == SRC_OPEN ? 1.0f : (src == SRC_PULSE ? pulse_cv[i] : (src == SRC_SEQ ? seq_cv[i] : env_cv[i]));
}

/* The modulation matrix (core/easel_matrix): a virtual patch field, EASEL_MX_SLOTS cords, empty at boot (then nothing
 * changes: the previous sound bit for bit). Sources: the modulation oscillator (as an LFO, faded out above 40..80 Hz),
 * the envelope, the pulser's ramp, the four random values, the sequencer's value. Destinations: pitch, PM index,
 * timbre (fold), AM depth, the modulator's frequency, the drives of LPG 1 and 2, the pulser's period. It runs at
 * control rate, on a grid of EASEL_MX_TICK samples (the block is cut there while it is busy); the LPG drives are
 * interpolated per sample, the pulser's period is taken once per block (from the last tick: a block of delay).
 * Its offsets add once, at each destination's summing point, to the knob and to the fixed routes (random / sequencer
 * -> pitch and fold, the LPG sources, the oscillator's own PM / AM / fold / pitch modulation at audio rate), which stay
 * as they were: the matrix never writes a knob. The PATCH page (the SELECT encoder: turned, it opens the page, then
 * picks the slot) edits one cord: K1 its source, K2 its destination, K3 its depth (-100..+100 %), K4 EMPTY / OFF / ON
 * (EMPTY deletes it; turning K1..K3 on an empty slot creates it, ON, depth 0). Not saved. The main loop writes the
 * pat_* table, the audio interrupt brings the matrix in line with it at each block (each field a single store). */
static easel_mx_t mx;
enum { PAT_EMPTY, PAT_OFF, PAT_ON, PAT_STATES };
static const char *const PAT_STATE_NAME[PAT_STATES] = {"EMPTY", "OFF", "ON"};
static volatile int8_t pat_src[EASEL_MX_SLOTS], pat_dst[EASEL_MX_SLOTS], pat_depth[EASEL_MX_SLOTS];   /* depth: % */
static volatile uint8_t pat_state[EASEL_MX_SLOTS];
static volatile int32_t pat_sel;         /* the slot the PATCH page edits, 0..15 */
static int8_t pat_had_src[EASEL_MX_SLOTS], pat_had_dst[EASEL_MX_SLOTS], pat_had_depth[EASEL_MX_SLOTS];   /* (audio) */
static uint8_t pat_had_state[EASEL_MX_SLOTS];
static void mx_sync(void)                /* audio interrupt: the matrix follows the PATCH page's table */
{
    uint32_t k;
    for (k = 0; k < EASEL_MX_SLOTS; k++) {
        int8_t s = pat_src[k], d = pat_dst[k], p = pat_depth[k];
        uint8_t st = pat_state[k];
        if (s == pat_had_src[k] && d == pat_had_dst[k] && p == pat_had_depth[k] && st == pat_had_state[k])
            continue;
        if (st == PAT_EMPTY)
            easel_mx_remove(&mx, k);
        else
            easel_mx_set(&mx, k, (easel_mx_src_t)s, (easel_mx_dst_t)d, (float)p * 0.01f, st == PAT_ON);
        pat_had_src[k] = s; pat_had_dst[k] = d; pat_had_depth[k] = p; pat_had_state[k] = st;
    }
}
static int32_t env_ms(int32_t i) { return TIME_MS[clamp(i, 0, TIME_N - 1)]; }
static int32_t sus_ms(int32_t i) { return i > 0 ? TIME_MS[clamp(i - 1, 0, TIME_N - 1)] : 0; }
/* The envelope's times as a modulation matrix will address them (not done yet): by id, in seconds, and as 0..1 on the
 * core's time curve (easel_env_norm_from_time: equal steps are equal ratios; modulation will add there, then
 * easel_env_time_from_norm). A sustain of 0 (none) reads 0. Its CV is env_cv. */
enum { EP_ATTACK, EP_SUSTAIN, EP_DECAY, EP_COUNT };
static float env_param_s(int id)
{
    return (float)(id == EP_ATTACK ? env_ms(env_a_i) : (id == EP_SUSTAIN ? sus_ms(env_s_i) : env_ms(env_d_i))) * 0.001f;
}
static float env_param_norm(int id)
{
    float s = env_param_s(id);
    return s > 0.0f ? easel_env_norm_from_time(s) : 0.0f;
}
#define NOTE_DEFAULT 57                  /* the pitch before any note: A3 = 220 Hz */
static volatile int32_t last_note = NOTE_DEFAULT;   /* the pitch: the last note played (the drone keeps it) */
static volatile float cur_hz;            /* the oscillator's frequency now */

static easel_notes_t notes;              /* the held notes: touched only by the audio interrupt */
static volatile uint8_t notes_clear_req; /* app_panic asks the audio interrupt to empty the stack */

/* Performance (all off at boot: the previous behaviour, bit for bit). Provisional pages, ALGO opens them (but on ENV,
 * where it is the envelope's mode), and toggles between them; nothing saved:
 *   PERF   K1 portamento OFF / ON / LEGATO (glides only when the note changes with the gate already high: an overlapping
 *          key, the note below coming back, an arpeggio's step), K2 its time (95 % of the way, core/easel_glide),
 *          K3 the pressure source's polarity for the matrix (UNI 0..1, 0 at rest; BI -1..1, -1 at rest), K4 the
 *          sequencer's pitch QUANT (to the semitone, as before) / CONT (continuous).
 *   CLOCK  K1 the arpeggiator OFF / UP / DOWN / UPDOWN / RANDOM (core/easel_arp), K2 the pulser's clock INT (its own
 *          period, as before) / MIDI (core/easel_clock: it fires every DIV of the MIDI clock in, at the start of the
 *          block the tick came in: up to one block, 5.8 ms, of jitter; Start (the sequencer and the arpeggio from the
 *          top), Stop, Continue; its ramp spans the measured DIV, so the matrix's PERIOD does not apply), K3 DIV
 *          (1/4 .. 1/32), K4 the clock's state (shown).
 * The pressure: the held keys' highest (touch_pressure, lib/touch.h: the 20 sensed keys F3..C5; the top row has
 * none), as MIDI's channel pressure would be; the main loop reads it, the matrix's tick smooths it (PRESS_TAU).
 * The arpeggiator steps at the pulser's firings (internal or MIDI clock): the first note at once when a key goes
 * down with none held, the next ones at each firing; its notes strike the envelope and draw the random values as
 * note-ons do (ROUTE K2 / K4: KEYS), and never trigger the pulser (EXT) or advance the sequencer (ADVANCE KEYS),
 * which keep to the keys' own note-ons: the events flow one way, keys -> pulser -> arpeggiator, so no loop. No key
 * held: no note (nothing hangs). Portamento applies to its steps as to keys. */
enum { PORTA_OFF, PORTA_ON, PORTA_LEGATO, PORTA_MODES };
static const char *const PORTA_NAME[PORTA_MODES] = {"OFF", "ON", "LEGATO"};
static const uint16_t GLIDE_MS[] = {10, 20, 30, 50, 70, 100, 150, 200, 300, 500, 700, 1000, 1500, 2000, 3000};
#define GLIDE_N ((int32_t)(sizeof GLIDE_MS / sizeof GLIDE_MS[0]))
static const char *const ARP_NAME[EASEL_ARP_MODES] = {"OFF", "UP", "DOWN", "UPDOWN", "RANDOM"};
static const uint8_t CLK_DIV[] = {24, 12, 8, 6, 4, 3};
static const char *const CLK_DIV_NAME[] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
#define CLK_DIV_N ((int32_t)(sizeof CLK_DIV / sizeof CLK_DIV[0]))
enum { SYNC_INT, SYNC_MIDI, SYNC_COUNT };
static const char *const SYNC_NAME[SYNC_COUNT] = {"INT", "MIDI"};
#define PRESS_TAU 0.02f                  /* the pressure's smoothing, s */
#define ARP_SEED 0x5EA5ED01u
static volatile int32_t porta_i;         /* PERF K1 */
static volatile int32_t glide_i = 7;     /* K2: GLIDE_MS index: 200 ms */
static volatile int32_t press_bi;        /* K3: 0 UNI, 1 BI */
static volatile int32_t seq_cont;        /* K4: 0 QUANT, 1 CONT */
static volatile int32_t arp_i;           /* CLOCK K1: EASEL_ARP_OFF.. */
static volatile int32_t sync_i;          /* K2: SYNC_INT.. */
static volatile int32_t div_i = 3;       /* K3: CLK_DIV index: 1/16 */
static volatile uint8_t press_raw;       /* main loop -> audio: the held keys' highest pressure, 0..127 */
static float press_sm;                   /* audio: the pressure, smoothed, 0..1 */
static easel_glide_t glide;
static easel_arp_t arp;
static easel_clock_t clk;
static int32_t glide_note = NOTE_DEFAULT;   /* the note the glide heads for */
static int16_t arp_note = -1;            /* the arpeggiator's note sounding (-1: none) */
static uint32_t blk_t;                   /* samples rendered since boot: the clock's time base */
static uint8_t clk_fire;                 /* a MIDI clock firing in this block (placed at its start) */
static float glide_s(void) { return (float)GLIDE_MS[clamp(glide_i, 0, GLIDE_N - 1)] * 0.001f; }
static void glide_to(int32_t note, int legato)   /* audio: the pitch's target changes (or not) */
{
    if (note == glide_note)
        return;
    glide_note = note;
    easel_glide_set(&glide, (float)note, porta_i == PORTA_ON || (porta_i == PORTA_LEGATO && legato));
}

static void voice_update(void)           /* audio interrupt: the stack's top is the note that sounds */
{
    uint8_t n, v;
    if (easel_notes_top(&notes, &n, &v)) {
        voice_vel = (float)v / 127.0f;
        voice_note = n;
        last_note = n;
    } else {
        voice_note = -1;
    }
}
static void note_on(uint8_t src, int32_t note, uint32_t vel)     /* audio interrupt only */
{
    easel_notes_on(&notes, src, (uint8_t)(note & 0x7F), (uint8_t)(vel < 1u ? 1u : vel > 127u ? 127u : vel));
    voice_update();
    env_trig = 1;                        /* every note-on strikes the envelope again (legato too) */
}
static void note_off(uint8_t src, int32_t note)                  /* audio interrupt only */
{
    easel_notes_off(&notes, src, (uint8_t)(note & 0x7F));
    voice_update();
}

/* main loop -> audio interrupt: the keyboard's presses and releases, in order. head is written by the main loop,
 * tail by the audio interrupt (one core: a volatile ring is enough). A full ring drops the event and counts it */
typedef struct { uint8_t on, note, vel; } kev_t;
#define KEV_N 64u                        /* power of two */
static volatile kev_t kev[KEV_N];
static volatile uint32_t kev_head, kev_tail, kev_dropped;
static uint8_t key_note[NKEYS];          /* the note each held key started, for its release (main loop only) */

static void kbd_post(uint8_t on, uint8_t note, uint8_t vel)      /* main loop */
{
    uint32_t h = kev_head;
    if (h - kev_tail >= KEV_N) {
        kev_dropped++;
        return;
    }
    kev[h & (KEV_N - 1u)].on = on;
    kev[h & (KEV_N - 1u)].note = note;
    kev[h & (KEV_N - 1u)].vel = vel;
    kev_head = h + 1u;                   /* last: the interrupt sees the event whole */
}
static void kbd_drain(void)              /* audio interrupt */
{
    while (kev_tail != kev_head) {
        uint32_t t = kev_tail & (KEV_N - 1u);
        if (kev[t].on)
            note_on(EASEL_SRC_KEYS, kev[t].note, kev[t].vel);
        else
            note_off(EASEL_SRC_KEYS, kev[t].note);
        kev_tail++;
    }
}

static volatile uint32_t midi_last, midi_last_port, midi_count;   /* the last message in (shown), and how many */
static void midi_in(void)                    /* audio interrupt: the packets that came in */
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint32_t st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, d2 = pkt >> 24;
        if (st != 0xF8u && st != 0xFEu) {    /* (clock and active sensing would flood the screen) */
            midi_last = pkt;
            midi_last_port = (uint32_t)port;
            midi_count++;
        }
        if ((st & 0xF0u) == 0x90u && d2)
            note_on(EASEL_SRC_MIDI, (int32_t)d1, d2);
        else if ((st & 0xF0u) == 0x80u || (st & 0xF0u) == 0x90u)
            note_off(EASEL_SRC_MIDI, (int32_t)d1);
        else if (st == 0xF8u) {              /* the clock: always followed (its tempo); it fires only with SYNC MIDI */
            if (easel_clock_tick(&clk, blk_t))
                clk_fire = 1;
        } else if (st == 0xFAu) {            /* Start: from the top; synced, the sequencer and the arpeggio too */
            easel_clock_start(&clk);
            if (sync_i == SYNC_MIDI) {
                seq_reset_req = 1;
                easel_arp_reset(&arp);
            }
        } else if (st == 0xFBu) {
            easel_clock_continue(&clk);
        } else if (st == 0xFCu) {
            easel_clock_stop(&clk);
        }
    }
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, a, b;
    int gate, key, kstrike, mode = lpg_mode_i, mx_live, pmode, arp_first = 0;
    float target, lpg_target, gain = (float)master_q12 / 4096.0f * 8300000.0f;   /* MASTER, read once a block */
    float period_s;
    static int gate_was;                 /* the gate at the previous block (portamento's LEGATO) */
    if (notes_clear_req) {               /* app_panic: forget every held note */
        notes_clear_req = 0;
        easel_notes_init(&notes);
        kev_tail = kev_head;
        voice_update();
        easel_env_init(&env, 44100.0f);  /* and the gate shuts at once: no tail */
        easel_vactrol_init(&vac, 44100.0f);
        easel_vactrol_init(&vac2, 44100.0f);
        env_trig = 0;
        arp_note = -1;                   /* the arpeggio stops; the glide lands */
        easel_arp_reset(&arp);
        easel_glide_set(&glide, (float)glide_note, 0);
    }
    clk_fire = 0;
    kbd_drain();                         /* the keyboard's events, then MIDI's: the later source wins a tie in one block */
    midi_in();
    easel_clock_set_div(&clk, CLK_DIV[clamp(div_i, 0, CLK_DIV_N - 1)]);
    if (arp_i != EASEL_ARP_OFF) {        /* the arpeggiator: the held notes now; a new run's first note at once */
        uint8_t held[EASEL_NOTES_MAX];
        uint32_t k, c = 0;
        for (k = 0; k < EASEL_NOTES_MAX; k++)
            if (notes.used[k])
                held[c++] = notes.note[k];
        easel_arp_set_notes(&arp, held, c);
        if (!c)
            arp_note = -1;               /* nothing held: no note (none can hang) */
        else if (arp_note < 0) {
            arp_note = (int16_t)easel_arp_step(&arp, (easel_arp_mode_t)arp_i);
            arp_first = 1;
        }
        voice_note = arp_note;           /* the arpeggio sounds, not the stack's top (velocity: the last key's) */
        if (arp_note >= 0)
            last_note = arp_note;
    } else if (arp_note >= 0) {          /* switched off while playing: the keys' own note again */
        arp_note = -1;
        easel_arp_reset(&arp);
        voice_update();
    }
    gate = voice_note >= 0 || drone_on;
    glide_to(last_note, gate && gate_was);   /* the new note glides (ON), or only if the gate stayed high (LEGATO) */
    gate_was = gate;
    target = gate ? 0.25f * (voice_note >= 0 ? voice_vel : 1.0f) : 0.0f;
    if (gate)                                /* the LPG path keeps the last level for the tail; the gate shapes it */
        tail_vel = voice_note >= 0 ? voice_vel : 1.0f;
    lpg_target = 0.25f * tail_vel;
    if (n > APP_BLOCK)                       /* the platform renders APP_BLOCK frames; never more */
        n = APP_BLOCK;
    /* the pulser: its triggers (the ARP button; note-ons when EXT is KEYS), then its ramp and firings for the block */
    key = env_trig;                          /* the keys' and MIDI's note-ons: they trigger the pulser (EXT) and advance */
    env_trig = 0;                            /* the sequencer (KEYS); the envelope and the random values take kstrike: */
    kstrike = arp_i != EASEL_ARP_OFF ? arp_first : key;   /* with the arpeggiator, its notes instead */
    mx_sync();                               /* the matrix: the PATCH page's edits; busy: cords in use, or settling */
    mx_live = easel_mx_busy(&mx);
    period_s = (float)period_ms() * 0.001f;
    if (mx_live)                             /* the matrix's PERIOD, from its last tick (the block before) */
        period_s *= easel_exp2f(easel_mx_value(&mx, EASEL_MX_DST_PERIOD));
    pmode = pulse_mode_i;
    if (sync_i == SYNC_MIDI && pmode != EASEL_PULSER_OFF) {   /* MIDI clock: it fires at the clock's divisions, its */
        float cp = easel_clock_period(&clk);                   /* ramp spans one (the measured tempo; the knob's */
        if (cp > 0.0f)                                         /* period until there is one) */
            period_s = cp * (1.0f / 44100.0f);
        pmode = EASEL_PULSER_TRIG;
    }
    easel_pulser_set(&pulser, (easel_pulser_mode_t)pmode, period_s);
    if (pulse_manual_req) {
        pulse_manual_req = 0;
        easel_pulser_trigger(&pulser);
    }
    if (key && pulse_ext == EXT_KEYS)
        easel_pulser_trigger(&pulser);
    if (clk_fire && pmode == EASEL_PULSER_TRIG && sync_i == SYNC_MIDI)
        easel_pulser_trigger(&pulser);       /* (at the block's start: up to one block of jitter) */
    easel_ev_clear(&pev);
    easel_pulser_run(&pulser, pulse_cv, n, &pev);
    /* the sequencer: its stages, then its advances (the button, the pulser's firings, note-ons: one per sample), then
     * its held value and its pulses for the block. It reads the pulser's events and writes its own list only */
    for (i = 0; i < EASEL_SEQ_STAGES; i++)
        easel_seq_set_stage(&seq, i, (float)seq_val[i] * 0.01f, seq_pulse_on[i]);
    easel_seq_set_length(&seq, (uint32_t)seq_len);
    if (seq_reset_req) {
        seq_reset_req = 0;
        easel_seq_reset(&seq);
    }
    if (seq_step_req) {
        seq_step_req = 0;
        if (seq_adv_i != ADV_OFF)
            easel_seq_step(&seq);
    }
    easel_ev_clear(&adv_ev);
    if (seq_adv_i == ADV_PULSE || seq_adv_i == ADV_BOTH)
        easel_ev_merge(&adv_ev, &pev);
    if (key && (seq_adv_i == ADV_KEYS || seq_adv_i == ADV_BOTH) && !easel_ev_at(&adv_ev, 0u)) {
        easel_events_t k0;
        k0.n = 0u;
        k0.dropped = 0u;
        easel_ev_add(&k0, 0u);
        easel_ev_merge(&adv_ev, &k0);
    }
    easel_ev_clear(&sev);
    easel_seq_run(&seq, &adv_ev, seq_cv, n, &sev);
    /* the block in pieces, cut at each firing and each sequencer pulse: there the envelope strikes, the random values
     * change, and the pitch and timbre follow. No event: one piece (the previous render, call for call) */
    easel_ev_clear(&cut_ev);
    easel_ev_merge(&cut_ev, &pev);
    easel_ev_merge(&cut_ev, &adv_ev);       /* (the sequencer's value steps at each advance, pulse or not) */
    easel_env_set(&env, env_param_s(EP_ATTACK), env_param_s(EP_SUSTAIN), env_param_s(EP_DECAY));
    easel_env_set_mode(&env, (easel_env_mode_t)env_mode_i);
    for (a = 0; a < n; a = b) {
        uint8_t src = (uint8_t)((a == 0 && kstrike ? EVB_KEYS : 0) | (easel_ev_at(&pev, a) ? EVB_PULSE : 0)
                                | (easel_ev_at(&sev, a) ? EVB_SEQ : 0));   /* what happens at this sample */
        int strike;
        float semis = 0.0f;
        if (arp_note >= 0 && (src & EVB_PULSE) && !(a == 0 && arp_first)) {   /* an arpeggio step at the firing: a */
            int v = easel_arp_step(&arp, (easel_arp_mode_t)arp_i);              /* note-on for the envelope and the */
            if (v >= 0) {                                                       /* random values (as KEYS) */
                arp_note = (int16_t)v;
                voice_note = v;
                last_note = v;
                glide_to(v, 1);
                src |= EVB_KEYS;
            }
        }
        strike = (src & TRIG_MASK[env_trig_src]) != 0;
        b = easel_ev_next(&cut_ev, a, n);
        if (mx_live && b - a > easel_mx_until_tick(&mx))   /* busy: also cut at the matrix's ticks (absolute grid) */
            b = a + easel_mx_until_tick(&mx);
        if (src & TRIG_MASK[rnd_trig_src])  /* one draw per sample, whatever the sources */
            easel_random_trigger(&rnd);
        if (mx_live && easel_mx_until_tick(&mx) == EASEL_MX_TICK) {   /* a tick: the sources as they stand now (the
                                                                       * state the samples before left), then the sums */
            easel_mx_set_source(&mx, EASEL_MX_SRC_MODOSC,
                                easel_cx_mod_last(&osc) * easel_mx_modosc_gain(easel_cx_mod_hz(&osc)));
            easel_mx_set_source(&mx, EASEL_MX_SRC_ENV, env.level);
            easel_mx_set_source(&mx, EASEL_MX_SRC_PULSER, pulse_cv[a]);
            for (i = 0; i < EASEL_RND_N; i++)
                easel_mx_set_source(&mx, (easel_mx_src_t)(EASEL_MX_SRC_RND1 + i), 2.0f * rnd.v[i] - 1.0f);
            easel_mx_set_source(&mx, EASEL_MX_SRC_SEQ, seq_cv[a]);
            press_sm += ((float)press_raw * (1.0f / 127.0f) - press_sm)          /* the pressure, smoothed here */
                      * ((float)EASEL_MX_TICK / (PRESS_TAU * 44100.0f + (float)EASEL_MX_TICK));
            easel_mx_set_source(&mx, EASEL_MX_SRC_PRESSURE, press_bi ? 2.0f * press_sm - 1.0f : press_sm);
            easel_mx_tick(&mx);
        }
        if (porta_i == PORTA_OFF) {              /* equal temperament, A4 = 440 Hz (core/easel_pitch): as before */
            if (glide.d != 0.0f)                 /* (switched off mid-glide: it lands) */
                easel_glide_set(&glide, (float)glide_note, 0);
            cur_hz = easel_midi_to_hz(last_note);
        } else {                                 /* portamento: the glide's pitch at the piece's end (the core ramps) */
            float nf = easel_glide_run(&glide, b - a, glide_s());
            cur_hz = 440.0f * easel_exp2f((nf - 69.0f) * (1.0f / 12.0f));
        }
        if (rnd_pitch_st)                        /* random value 0: +- depth semitones, held (steps) */
            semis = (float)rnd_pitch_st * (2.0f * rnd.v[0] - 1.0f);
        if (seq_pitch_st)                        /* the sequencer: 0..+depth, to the nearest semitone (QUANT) or not */
            semis += seq_cont ? seq_cv[a] * (float)seq_pitch_st
                              : (float)(int32_t)(seq_cv[a] * (float)seq_pitch_st + 0.5f);
        if (mx_live)                             /* the matrix's PITCH: semitones, added once with the others */
            semis += easel_mx_value(&mx, EASEL_MX_DST_PITCH);
        if (rnd_pitch_st || seq_pitch_st || mx_live)
            cur_hz *= easel_exp2f(semis * (1.0f / 12.0f));
        osc_par.pitch_hz = cur_hz;
        osc_par.wave = (easel_wave_t)set.wave;   /* 0 sine, 1 triangle as before; 2 saw, 3 pulse */
        osc_params_apply(&osc_par);
        osc_par.mod_ratio = (float)MOD_RATIO_X1000[mod_ratio_i] * 0.001f;   /* the core ramps these over the piece */
        osc_par.fm_index = (float)pm_idx_q * 0.05f;
        osc_par.fold = (float)fold_pct * 0.01f;
        if (rnd_tim_pct)                         /* random value 1, smoothed: adds to the fold */
            osc_par.fold = fm_clampf(osc_par.fold + (float)rnd_tim_pct * 0.01f * rnd.sm[1], 0.0f, 1.0f);
        if (seq_tim_pct)                         /* the sequencer's value, smoothed: adds to the fold */
            osc_par.fold = fm_clampf(osc_par.fold + (float)seq_tim_pct * 0.01f * seq_sm, 0.0f, 1.0f);
        osc_par.am_depth = (float)am_pct * 0.01f;
        if (mx_live) {                           /* the matrix's offsets on the knobs (and fixed routes): clamped */
            float g = easel_exp2f(easel_mx_value(&mx, EASEL_MX_DST_MODFREQ));
            osc_par.fm_index = fm_clampf(osc_par.fm_index + easel_mx_value(&mx, EASEL_MX_DST_PM), 0.0f, 4.0f);
            osc_par.fold = fm_clampf(osc_par.fold + easel_mx_value(&mx, EASEL_MX_DST_TIMBRE), 0.0f, 1.0f);
            osc_par.am_depth = fm_clampf(osc_par.am_depth + easel_mx_value(&mx, EASEL_MX_DST_AM), 0.0f, 1.0f);
            osc_par.mod_ratio *= g;              /* TRACK: the ratio; FREE: its Hz (the core clamps both) */
            osc_par.mod_hz *= g;
        }
        easel_cx_set(&osc, &osc_par);
        easel_cx_render_mod(&osc, osc_buf + a, mod_buf + a, b - a);   /* the core: mono float; and the modulator heard */
        easel_env_gate(&env, gate, strike);
        easel_env_run(&env, env_cv + a, b - a);
        /* envelope / pulser / sequencer -> each LPG's source (env_cv stays the envelope's CV), + the matrix's offset */
        src_fill(lpg2_src, cell2_buf, a, b);
        src_fill(lpg1_src, ctl_buf, a, b);
        if (mx_live) {
            easel_mx_ramp_add(&mx, EASEL_MX_DST_LPG1, ctl_buf + a, b - a);   /* per sample; the vactrol clamps 0..1 */
            easel_mx_ramp_add(&mx, EASEL_MX_DST_LPG2, cell2_buf + a, b - a);
            easel_mx_advance(&mx, b - a);
        }
        easel_random_smooth(&rnd, b - a, 44100.0f, RND_TAU);
        seq_sm += (seq_cv[a] - seq_sm) * ((float)(b - a) / (SEQ_TAU * 44100.0f + (float)(b - a)));
    }
    if (!mx_live)                            /* idle: the grid keeps time all the same */
        easel_mx_advance(&mx, n);
    blk_t += n;                              /* (the MIDI clock's time base) */
    /* each drive -> its vactrol -> its LPG, always running (a switch finds them warm) */
    easel_vactrol_run(&vac, ctl_buf, n);
    easel_vactrol_run(&vac2, cell2_buf, n);
    if (mode != LPG_OFF)
        easel_lpg_set_mode(&lpg, (easel_lpg_mode_t)(mode - LPG_VCA));   /* a change crossfades in the LPG */
    easel_lpg_set_mode(&lpg2, (easel_lpg_mode_t)lpg2_mode_i);
    for (i = 0; i < n; i++)
        lpg_buf[i] = osc_buf[i];
    easel_lpg_run(&lpg, lpg_buf, ctl_buf, n);
    easel_lpg_run(&lpg2, mod_buf, cell2_buf, n);
    for (i = 0; i < n; i++) {                /* channel 1 (in lpg_buf) and channel 2 (in mod_buf), before MASTER */
        voice_level += (target - voice_level) * 0.002f;          /* ~10 ms attack and release */
        lpg_level += (lpg_target - lpg_level) * 0.02f;           /* ~1 ms: a new velocity, under the gate */
        if (mode != LPG_OFF ? lpg_mix < LPG_XF : lpg_mix > 0)    /* bypass <-> LPG: a linear crossfade */
            lpg_mix += mode != LPG_OFF ? 1 : -1;
        if (lpg_mix == 0)                                        /* bypass: the previous voice, exactly */
            lpg_buf[i] = osc_buf[i] * voice_level;
        else {
            float w = (float)lpg_mix * (1.0f / (float)LPG_XF);
            lpg_buf[i] = osc_buf[i] * voice_level + w * (lpg_buf[i] * lpg_level - osc_buf[i] * voice_level);
        }
        mod_buf[i] *= lpg_level;                                 /* channel 2: the same velocity */
    }
    easel_mix_set(&mixer, (float)mix1_pct * 0.01f, (float)mix2_pct * 0.01f);
    easel_mix_run(&mixer, lpg_buf, mod_buf, lpg_buf, n);        /* at 100 % / 0 %: channel 1, bit for bit */
    easel_spring_set(&spring, (float)rvb_amt * 0.01f, (float)rvb_ms() * 0.001f, (float)rvb_damp * 0.01f,
                     (float)rvb_char * 0.01f);
    easel_spring_process(&spring, lpg_buf, n);   /* off: returns at once, nothing touched */
    for (i = 0; i < n; i++) {
        float s;
        gain_now += (gain - gain_now) * 0.004f;                  /* ~5 ms: turning MASTER does not click */
        s = lpg_buf[i] * gain_now;
        s = s > 8388607.0f ? 8388607.0f : (s < -8388607.0f ? -8388607.0f : s);   /* never past Q23 (not reached) */
        lr[2 * i] = (int32_t)s;                                  /* Q23 in a 32-bit word (felucca-bsp BOARD_IO.md) */
        lr[2 * i + 1] = (int32_t)s;
    }
}

void app_panic(void)
{
    voice_note = -1;
    drone_on = 0;
    voice_level = 0.0f;
    notes_clear_req = 1;                     /* the audio interrupt empties the stack at its next block */
}

/* --------------------------------------------------------------- settings --- */
static void settings_defaults(void)
{
    set.magic = SET_MAGIC;
    set.octave = 0;
    set.wave = 0;
    set.ble_off = 0;
}

static void settings_load(void)          /* the saved settings, or the defaults when there are none or they are wrong */
{
    if (plat_store_load(OBJ_SETTINGS, &set, sizeof set) != (int)sizeof set || set.magic != SET_MAGIC
        || set.octave < -2 || set.octave > 2 || set.wave >= WAVES || set.ble_off > 1u)
        settings_defaults();
}

void app_init(void)
{
    settings_load();
    easel_notes_init(&notes);
    cur_hz = easel_midi_to_hz(NOTE_DEFAULT);
    easel_cx_init(&osc, 44100.0f);           /* nominal; the hardware runs at ~44117.6 Hz (felucca-bsp BOARD_IO.md) */
    easel_cx_params_default(&osc_par);
    osc_par.pitch_mod_oct = 0.0f;            /* at boot the plain oscillator: PM, AM and fold at zero (K2..K4) */
    osc_par.tim_mod = 0.0f;                  /* not assigned yet */
    osc_par.mod_track = 1u;                  /* the modulator follows the note: pitch_hz * mod_ratio (K1) */
    osc_par.mod_wave = EASEL_WAVE_SINE;
    osc_par.mod_ratio = (float)MOD_RATIO_X1000[mod_ratio_i] * 0.001f;
    osc_par.fm_index = (float)pm_idx_q * 0.05f;
    osc_par.fold_shape = EASEL_FOLD_SMOOTH;
    osc_par.fold = (float)fold_pct * 0.01f;
    osc_par.am_ring = 0u;
    osc_par.am_depth = (float)am_pct * 0.01f;
    osc_par.pitch_hz = cur_hz;
    osc_par.wave = (easel_wave_t)set.wave;
    osc_params_apply(&osc_par);
    easel_cx_set(&osc, &osc_par);
    easel_env_init(&env, 44100.0f);
    easel_vactrol_init(&vac, 44100.0f);
    easel_lpg_init(&lpg, 44100.0f);
    easel_vactrol_init(&vac2, 44100.0f);
    easel_lpg_init(&lpg2, 44100.0f);
    easel_mix_init(&mixer, (float)mix1_pct * 0.01f, (float)mix2_pct * 0.01f);
    easel_pulser_init(&pulser, 44100.0f);
    easel_random_init(&rnd, RND_SEED);
    easel_seq_init(&seq);
    easel_spring_init(&spring, 44100.0f);
    easel_mx_init(&mx, 44100.0f);            /* empty: the pat_* table is all EMPTY, as the matrix */
    easel_glide_init(&glide, 44100.0f, (float)NOTE_DEFAULT);   /* performance: all off (PERF, CLOCK pages) */
    easel_arp_init(&arp, ARP_SEED);
    easel_clock_init(&clk, 44100.0f);
    (void)param_set_norm;                   /* the hooks for a modulation matrix / presets: not called yet */
    (void)env_param_norm;
    pev.n = sev.n = adv_ev.n = cut_ev.n = 0u;
    pev.dropped = sev.dropped = adv_ev.dropped = cut_ev.dropped = 0u;
}

/* --------------------------------------------------------------------- UI --- */
static struct {
    char msg[2][24];                     /* a short message over the header */
    uint32_t msg_until;
    uint32_t keys, btn;                  /* held at the last input */
    uint8_t vel[NKEYS], prs[NKEYS];      /* each key's last velocity, and its pressure while held */
    int32_t last_key;                    /* the key pressed last: its numbers in the header */
    uint8_t looking;                     /* Bluetooth MIDI devices: REC pressed, the scan's list up (lib/btdev) */
    uint32_t rec_t;                      /* REC went down (0: not held, or its hold already acted) */
    int32_t turns[NE];                   /* detents since boot, per encoder */
    uint32_t turned_at[NE];              /* when each was last turned: it shows lit for a moment */
    uint8_t redraw;
} ui;

static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}

static void int_text(int32_t v, char *b)     /* signed, no padding */
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}

/* K1..K4, the provisional controls, on three pages: OSC (the modulation), ENV (envelope and LPG 1: the ENV button
 * toggles it) and MIX (the two channels: the GLO button toggles it). Their names and values as shown and spoken */
enum { PAGE_OSC, PAGE_ENV, PAGE_MIX, PAGE_PULSE, PAGE_ROUTE, PAGE_SEQ, PAGE_STAGES, PAGE_RVB, PAGE_MODOSC, PAGE_MODDST,
       PAGE_PATCH, PAGE_PERF, PAGE_CLOCK, PAGES };   /* RVB: FX; MODOSC, MODDST: SEL; PATCH: the SELECT encoder;
                                                       * PERF, CLOCK: ALGO */
static const char *const PAGE_NAME[PAGES] = {"OSC", "ENV", "MIX", "PULSE", "ROUTE", "SEQ", "STAGES", "REVERB", "MODOSC",
                                             "MODDST", "PATCH", "PERF", "CLOCK"};
static const char *const MOD_NAME[PAGES][4] = {{"RATIO", "PM", "FOLD", "AM"}, {"ATTACK", "SUSTAIN", "DECAY", "LPG"},
                                               {"LEVEL1", "LEVEL2", "LPG2", "SRC2"},
                                               {"PULSER", "PERIOD", "RND PIT", "RND TIM"},
                                               {"SRC1", "ENV TRIG", "EXT", "RND TRIG"},
                                               {"ADVANCE", "LENGTH", "SEQ PIT", "SEQ TIM"},
                                               {"STAGE", "VALUE", "PULSE", "NOW"},
                                               {"REVERB", "DECAY", "DAMPING", "SPRING"},
                                               {"MOD WAVE", "MODE", "FREQ", "FINE"},
                                               {"PITCH", "TIMBRE", "PW", "MAIN"},
                                               {"SOURCE", "DEST", "DEPTH", "STATE"},
                                               {"PORTA", "GLIDE", "PRESSURE", "SEQ PITCH"},
                                               {"ARP", "SYNC", "DIV", "CLOCK"}};
/* the MODOSC / MODDST pages' K1..K4: rows of OSC_PARAM (-1: K4 of MODDST shows the main wave) */
static const int8_t PAGE_PARAM[2][4] = {{P_MOD_WAVE, P_MOD_MODE, P_MOD_NOTE, P_MOD_FINE}, {P_PITCH_MOD, P_TIM_MOD, P_PW, -1}};
static void hz_text(float hz, char *b)   /* 0.02HZ .. 9.99HZ, 10.0HZ .. 99.9HZ, 100HZ.. */
{
    int32_t h = (int32_t)(hz * 100.0f + 0.5f);
    char t[12];
    int_text(hz < 100.0f ? h / 100 : (h + 50) / 100, b);
    if (hz < 100.0f) {
        text_cat(b, ".");
        if (hz < 10.0f) {
            t[0] = (char)('0' + h % 100 / 10);
            t[1] = (char)('0' + h % 10);
            t[2] = 0;
        } else {
            t[0] = (char)('0' + h % 100 / 10);
            t[1] = 0;
        }
        text_cat(b, t);
    }
    text_cat(b, "HZ");
}
static void param_text(int id, char *b)
{
    int32_t v = osc_pv[id];
    char t[12];
    b[0] = 0;
    switch (OSC_PARAM[id].unit) {
    case U_WAVE: text_cat(b, WAVE_NAME[v]); break;
    case U_MODE: text_cat(b, MODE_NAME[v]); break;
    case U_HZ:   hz_text(mod_free_hz(), b); break;          /* the frequency with its fine */
    case U_CENT: if (v > 0) text_cat(b, "+"); int_text(v, t); text_cat(b, t); text_cat(b, "CT"); break;
    case U_PCT:  int_text(v, t); text_cat(b, t); text_cat(b, "%"); break;
    default:                                                 /* octaves x 100 */
        int_text(v / 100, t); text_cat(b, t); text_cat(b, ".");
        t[0] = (char)('0' + v % 100 / 10); t[1] = (char)('0' + v % 10); t[2] = 0;
        text_cat(b, t); text_cat(b, "OCT");
        break;
    }
}
static volatile uint8_t page;            /* main loop only */
static int is_mod_enc(uint32_t k) { return k >= (uint32_t)EN_K1 && k <= (uint32_t)EN_K4; }
static const char *mod_name(uint32_t k) { return MOD_NAME[page][k - (uint32_t)EN_K1]; }
static void time_text(int32_t ms, char *b)   /* 5MS, 150MS, 1.5S, 10S */
{
    char t[4] = {'.', 0, 0, 0};
    int_text(ms < 1000 ? ms : ms / 1000, b);
    if (ms >= 1000 && ms % 1000) {
        t[1] = (char)('0' + ms % 1000 / 100);
        text_cat(b, t);
    }
    text_cat(b, ms < 1000 ? "MS" : "S");
}
static void mod_text(uint32_t k, char *b)    /* k: EN_K1..EN_K4, on the page shown */
{
    int32_t v, w;
    char *p = b;
    if (page == PAGE_PERF || page == PAGE_CLOCK) {
        uint32_t kk = k - (uint32_t)EN_K1;
        b[0] = 0;
        if (page == PAGE_PERF) {
            switch (kk) {
            case 0:  text_cat(b, PORTA_NAME[porta_i]); break;
            case 1:  time_text(GLIDE_MS[clamp(glide_i, 0, GLIDE_N - 1)], b); break;
            case 2:  text_cat(b, press_bi ? "BI" : "UNI"); break;
            default: text_cat(b, seq_cont ? "CONT" : "QUANT"); break;
            }
        } else {
            switch (kk) {
            case 0:  text_cat(b, ARP_NAME[arp_i]); break;
            case 1:  text_cat(b, SYNC_NAME[sync_i]); break;
            case 2:  text_cat(b, CLK_DIV_NAME[clamp(div_i, 0, CLK_DIV_N - 1)]); break;
            default:                         /* the MIDI clock: running or not, and its tempo (BPM) once measured */
                text_cat(b, clk.running ? "RUN " : "STOP ");
                if (clk.per > 0.0f) {
                    char t[12];
                    int_text((int32_t)(44100.0f * 60.0f / (clk.per * (float)EASEL_CLOCK_PPQN) + 0.5f), t);
                    text_cat(b, t);
                } else
                    text_cat(b, "--");
                break;
            }
        }
        return;
    }
    if (page == PAGE_PATCH) {                /* the cord in the slot picked: SOURCE, DEST, DEPTH, STATE */
        int32_t s = pat_sel;
        b[0] = 0;
        switch (k - (uint32_t)EN_K1) {
        case 0:  text_cat(b, easel_mx_src_info((uint32_t)pat_src[s])->name); break;
        case 1:  text_cat(b, easel_mx_dst_info((uint32_t)pat_dst[s])->name); break;
        case 2:
            if (pat_depth[s] > 0)
                text_cat(b, "+");
            int_text(pat_depth[s], b + (pat_depth[s] > 0));
            text_cat(b, "%");
            break;
        default:
            text_cat(b, PAT_STATE_NAME[pat_state[s]]);
            if (pat_state[s] != PAT_EMPTY && mx.dup[s])   /* the pair is an earlier slot's: this one adds nothing */
                text_cat(b, " DUP");
            break;
        }
        return;
    }
    if (page == PAGE_ENV) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  time_text(env_ms(env_a_i), b); break;
        case 1:  time_text(sus_ms(env_s_i), b); break;
        case 2:  time_text(env_ms(env_d_i), b); break;
        default: b[0] = 0; text_cat(b, LPG_NAME[lpg_mode_i]); break;
        }
        return;
    }
    if (page == PAGE_MIX) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  int_text(mix1_pct, b); text_cat(b, "%"); break;
        case 1:  int_text(mix2_pct, b); text_cat(b, "%"); break;
        case 2:  b[0] = 0; text_cat(b, LPG_NAME[lpg2_mode_i + LPG_VCA]); break;
        default: b[0] = 0; text_cat(b, SRC_NAME[lpg2_src]); break;
        }
        return;
    }
    if (page == PAGE_PULSE) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  b[0] = 0; text_cat(b, PULSE_NAME[pulse_mode_i]); break;
        case 1:  time_text(period_ms(), b); break;
        case 2:  int_text(rnd_pitch_st, b); text_cat(b, " ST"); break;
        default: int_text(rnd_tim_pct, b); text_cat(b, "%"); break;
        }
        return;
    }
    if (page == PAGE_SEQ) {
        b[0] = 0;
        switch (k - (uint32_t)EN_K1) {
        case 0:  text_cat(b, ADV_NAME[seq_adv_i]); break;
        case 1:  int_text(seq_len, b); break;
        case 2:  int_text(seq_pitch_st, b); text_cat(b, " ST"); break;
        default: int_text(seq_tim_pct, b); text_cat(b, "%"); break;
        }
        return;
    }
    if (page == PAGE_MODOSC || page == PAGE_MODDST) {
        int id = PAGE_PARAM[page - PAGE_MODOSC][k - (uint32_t)EN_K1];
        if (id < 0) {
            b[0] = 0;
            text_cat(b, WAVE_NAME[set.wave]);
        } else {
            param_text(id, b);
        }
        return;
    }
    if (page == PAGE_RVB) {
        b[0] = 0;
        switch (k - (uint32_t)EN_K1) {
        case 0:  int_text(rvb_amt, b); text_cat(b, "%"); break;
        case 1:  time_text(rvb_ms(), b); break;
        case 2:  int_text(rvb_damp, b); text_cat(b, "%"); break;
        default: int_text(rvb_char, b); text_cat(b, "%"); break;
        }
        return;
    }
    if (page == PAGE_STAGES) {
        b[0] = 0;
        switch (k - (uint32_t)EN_K1) {
        case 0:  int_text(seq_sel + 1, b); break;
        case 1:  int_text(seq_val[seq_sel], b); text_cat(b, "%"); break;
        case 2:  text_cat(b, seq_pulse_on[seq_sel] ? "ON" : "OFF"); break;
        default: int_text((int32_t)seq.stage + 1, b); break;
        }
        return;
    }
    if (page == PAGE_ROUTE) {
        b[0] = 0;
        switch (k - (uint32_t)EN_K1) {
        case 0:  text_cat(b, SRC_NAME[lpg1_src]); break;
        case 1:  text_cat(b, TRIG_NAME[env_trig_src]); break;
        case 2:  text_cat(b, EXT_NAME[pulse_ext]); break;
        default: text_cat(b, TRIG_NAME[rnd_trig_src]); break;
        }
        return;
    }
    switch (k - (uint32_t)EN_K1) {
    case 0:  v = MOD_RATIO_X1000[mod_ratio_i]; w = 1000; break;   /* 0.125 .. 16.00 */
    case 1:  v = pm_idx_q * 5;  w = 100; break;                    /* 0.00 .. 4.00 turns */
    case 2:  v = fold_pct;      w = 0;   break;
    default: v = am_pct;        w = 0;   break;
    }
    if (!w) {
        int_text(v, b);
        text_cat(b, "%");
        return;
    }
    int_text(v / w, b);
    while (*p)
        p++;
    *p++ = '.';
    for (v %= w, w /= 10; w; w /= 10)
        *p++ = (char)('0' + v / w % 10);
    if (p[-1] == '0' && p[-4] == '.')        /* three decimals: 1.500 -> 1.50 (0.125 keeps its 5) */
        p--;
    *p = 0;
}
static void mod_turn(uint32_t k, int32_t e)  /* main loop: K1..K4 turned e detents */
{
    char t[12];
    if (page == PAGE_PERF) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  porta_i = clamp(porta_i + e, 0, PORTA_MODES - 1); break;
        case 1:  glide_i = clamp(glide_i + e, 0, GLIDE_N - 1); break;
        case 2:  press_bi = clamp(press_bi + e, 0, 1); break;
        default: seq_cont = clamp(seq_cont + e, 0, 1); break;
        }
    } else if (page == PAGE_CLOCK) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  arp_i = clamp(arp_i + e, 0, EASEL_ARP_MODES - 1); break;
        case 1:  sync_i = clamp(sync_i + e, 0, SYNC_COUNT - 1); break;
        case 2:  div_i = clamp(div_i + e, 0, CLK_DIV_N - 1); break;
        default: break;                      /* CLOCK: shown only */
        }
    } else if (page == PAGE_PATCH) {
        int32_t s = pat_sel;
        uint32_t kk = k - (uint32_t)EN_K1;
        if (kk < 3u && pat_state[s] == PAT_EMPTY)   /* turning SOURCE, DEST or DEPTH on an empty slot makes the cord */
            pat_state[s] = PAT_ON;
        switch (kk) {
        case 0:  pat_src[s] = (int8_t)clamp(pat_src[s] + e, 0, EASEL_MX_SRC_COUNT - 1); break;
        case 1:  pat_dst[s] = (int8_t)clamp(pat_dst[s] + e, 0, EASEL_MX_DST_COUNT - 1); break;
        case 2:  pat_depth[s] = (int8_t)clamp(pat_depth[s] + e, -100, 100); break;
        default:
            pat_state[s] = (uint8_t)clamp(pat_state[s] + e, PAT_EMPTY, PAT_STATES - 1);
            if (pat_state[s] == PAT_EMPTY) {     /* deleted: the slot back to its blank values (a new cord: depth 0) */
                pat_src[s] = 0;
                pat_dst[s] = 0;
                pat_depth[s] = 0;
            }
            break;
        }
    } else if (page == PAGE_ENV) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  env_a_i = clamp(env_a_i + e, 0, TIME_N - 1); break;
        case 1:  env_s_i = clamp(env_s_i + e, 0, TIME_N); break;
        case 2:  env_d_i = clamp(env_d_i + e, 0, TIME_N - 1); break;
        default: lpg_mode_i = clamp(lpg_mode_i + e, 0, LPG_MODES - 1); break;
        }
    } else if (page == PAGE_MIX) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  mix1_pct = clamp(mix1_pct + e, 0, PCT_MAX); break;
        case 1:  mix2_pct = clamp(mix2_pct + e, 0, PCT_MAX); break;
        case 2:  lpg2_mode_i = clamp(lpg2_mode_i + e, 0, EASEL_LPG_COUNT - 1); break;
        default: lpg2_src = clamp(lpg2_src + e, 0, SRC_COUNT - 1); break;
        }
    } else if (page == PAGE_PULSE) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  pulse_mode_i = clamp(pulse_mode_i + e, 0, EASEL_PULSER_COUNT - 1); break;
        case 1:  pulse_per_i = clamp(pulse_per_i + e, 0, PERIOD_N - 1); break;
        case 2:  rnd_pitch_st = clamp(rnd_pitch_st + e, 0, 24); break;
        default: rnd_tim_pct = clamp(rnd_tim_pct + e, 0, PCT_MAX); break;
        }
    } else if (page == PAGE_SEQ) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  seq_adv_i = clamp(seq_adv_i + e, 0, ADV_COUNT - 1); break;
        case 1:  seq_len = clamp(seq_len + e, 3, (int32_t)EASEL_SEQ_STAGES); break;
        case 2:  seq_pitch_st = clamp(seq_pitch_st + e, 0, 24); break;
        default: seq_tim_pct = clamp(seq_tim_pct + e, 0, PCT_MAX); break;
        }
    } else if (page == PAGE_MODOSC || page == PAGE_MODDST) {
        int id = PAGE_PARAM[page - PAGE_MODOSC][k - (uint32_t)EN_K1];
        if (id >= 0)
            param_turn(id, e);               /* (K4 of MODDST: the main wave is PRESET's) */
    } else if (page == PAGE_RVB) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  rvb_amt = clamp(rvb_amt + e, 0, PCT_MAX); break;
        case 1:  rvb_dec_i = clamp(rvb_dec_i + e, 0, RVB_N - 1); break;
        case 2:  rvb_damp = clamp(rvb_damp + e, 0, PCT_MAX); break;
        default: rvb_char = clamp(rvb_char + e, 0, PCT_MAX); break;
        }
    } else if (page == PAGE_STAGES) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  seq_sel = clamp(seq_sel + e, 0, (int32_t)EASEL_SEQ_STAGES - 1); break;
        case 1:  seq_val[seq_sel] = clamp(seq_val[seq_sel] + e, 0, PCT_MAX); break;
        case 2:  seq_pulse_on[seq_sel] = e > 0 ? 1u : 0u; break;
        default: break;                      /* NOW: shown only */
        }
    } else if (page == PAGE_ROUTE) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  lpg1_src = clamp(lpg1_src + e, 0, SRC_COUNT - 1); break;
        case 1:  env_trig_src = clamp(env_trig_src + e, 0, TRIG_COUNT - 1); break;
        case 2:  pulse_ext = clamp(pulse_ext + e, 0, EXT_COUNT - 1); break;
        default: rnd_trig_src = clamp(rnd_trig_src + e, 0, TRIG_COUNT - 1); break;
        }
    } else {
        switch (k - (uint32_t)EN_K1) {
        case 0:  mod_ratio_i = clamp(mod_ratio_i + e, 0, MOD_RATIO_N - 1); break;
        case 1:  pm_idx_q = clamp(pm_idx_q + e, 0, PM_IDX_MAX); break;
        case 2:  fold_pct = clamp(fold_pct + e, 0, PCT_MAX); break;
        default: am_pct = clamp(am_pct + e, 0, PCT_MAX); break;
        }
    }
    mod_text(k, t);
    app_say(mod_name(k), t);
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.redraw = 1;
    if (ann_on()) {                          /* and to a screen reader (announce.c, fm1-reader) */
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, " ");
            text_cat(t, ui.msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

static void octave_text(char *t)
{
    t[0] = set.octave < 0 ? '-' : '+';
    t[1] = (char)('0' + (set.octave < 0 ? -set.octave : set.octave));
    t[2] = 0;
}

/* a screen reader that has just started listening (or asks) hears the whole screen */
static void speak(void)
{
    char t[160], o[12];
    uint32_t k;
    if (ann_on() && ann_where()) {
        octave_text(o);
        t[0] = 0;
        text_cat(t, APP_NAME ". OCTAVE ");
        text_cat(t, o);
        text_cat(t, ". WAVE ");
        text_cat(t, WAVE_NAME[set.wave]);
        text_cat(t, ". PAGE ");
        text_cat(t, PAGE_NAME[page]);
        for (k = (uint32_t)EN_K1; k <= (uint32_t)EN_K4; k++) {   /* K1..K4: their values on the page shown */
            text_cat(t, ". ");
            text_cat(t, mod_name(k));
            text_cat(t, " ");
            mod_text(k, o);
            text_cat(t, o);
        }
        if (page == PAGE_ENV) {
            text_cat(t, ". ENV MODE ");
            text_cat(t, ENV_MODE_NAME[env_mode_i]);
        }
        if (page == PAGE_PATCH) {
            int_text(pat_sel + 1, o);
            text_cat(t, ". SLOT ");
            text_cat(t, o);
        }
        if (midi_count) {                    /* the last MIDI message in, as the screen shows it */
            static const char *const PORT[NPORTS] = {"USB", "BLE", "TRS"};
            static const char HEX[] = "0123456789ABCDEF";
            uint32_t m = midi_last, b;
            char h[10];
            for (b = 0; b < 3u; b++) {
                uint32_t v = (m >> (8u + 8u * b)) & 0xFFu;
                h[3 * b] = HEX[v >> 4];
                h[3 * b + 1] = HEX[v & 15u];
                h[3 * b + 2] = b < 2u ? ' ' : 0;
            }
            text_cat(t, ". MIDI IN ");
            text_cat(t, midi_last_port < NPORTS ? PORT[midi_last_port] : "");
            text_cat(t, " ");
            text_cat(t, h);
        }
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(plat_ms());
}

static void note_name(int32_t note, char *b)
{
    static const char *const N[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    char o[12];
    b[0] = 0;
    text_cat(b, N[note % 12]);
    int_text(note / 12 - 1, o);
    text_cat(b, o);
}

static void octave_step(int32_t d)
{
    int32_t o = clamp(set.octave + d, -2, 2);
    char t[4];
    if (o == set.octave)
        return;
    set.octave = (int8_t)o;
    set_dirty = 1;
    octave_text(t);
    app_say("OCTAVE", t);
}

int template_ble_off(void) { return set.ble_off; }

/* REC held a second: Bluetooth off or on (kept with the settings, so it stays so at the next power-on) */
static void ble_toggle(void)
{
    set.ble_off = (uint8_t)!set.ble_off;
    set_dirty = 1;
    plat_ble_enable(!set.ble_off);
    app_say("BLUETOOTH", set.ble_off ? "OFF" : "ON");
}

/* REC: a Bluetooth MIDI device (FM1B_BLE_CENTRAL, lib/btdev): look for devices, then connect to the one ALGORITHM
 * picks, then let it go */
static void ble_device_say(void)
{
    char name[21];
    if (btdev_found(btdev_pick(), name, 0))
        app_say("DEVICE", name);
    else
        app_say("BLE", "SCANNING");
}
static void ble_device_button(void)
{
    int ev;
    if (!btdev_busy() && !ui.looking) {
        ui.looking = 1;
        app_say("BLE", "SCANNING");
        return;
    }
    ev = btdev_save();
    ui.looking = 0;
    app_say(ev == BTDEV_CONNECTING ? btdev_word(ev) : "BLE", ev == BTDEV_CONNECTING ? btdev_name() : btdev_word(ev));
}

static void input(void)
{
    uint32_t keys, btn = plat_buttons(), k;
    int32_t e;
    touch_poll();                            /* the sensed keys' presses, velocities and pressure */
    keys = touch_keys();
    for (k = 0; k < NKEYS; k++) {            /* key 0 is F3 (MIDI 53) */
        uint32_t bit = 1u << k, v;
        int32_t note = 53 + (int32_t)k + 12 * set.octave;
        if ((keys & bit) && !(ui.keys & bit)) {
            v = touch_vel(k);
            ui.vel[k] = (uint8_t)v;
            ui.prs[k] = 0;
            ui.last_key = (int32_t)k;
            key_note[k] = (uint8_t)(note < 0 ? 0 : note > 127 ? 127 : note);   /* the release finds this note, whatever the octave then */
            kbd_post(1u, key_note[k], (uint8_t)v);
            plat_midi_send(0x09u | 0x90u << 8 | (uint32_t)note << 16 | v << 24, TO_USB | TO_BLE);   /* BLE: if built with it */
        } else if (!(keys & bit) && (ui.keys & bit)) {
            ui.prs[k] = 0;
            kbd_post(0u, key_note[k], 0u);
            plat_midi_send(0x08u | 0x80u << 8 | (uint32_t)key_note[k] << 16, TO_USB | TO_BLE);
        } else if ((keys & bit) && touch_pressure(k) != ui.prs[k]) {   /* pressure: poly aftertouch */
            ui.prs[k] = touch_pressure(k);
            ui.redraw = 1;
            plat_midi_send(0x0Au | 0xA0u << 8 | (uint32_t)key_note[k] << 16 | (uint32_t)ui.prs[k] << 24, TO_USB | TO_BLE);
        }
    }
    {                                        /* the matrix's PRESSURE: the held keys' highest (0 when none is held) */
        uint8_t p = 0;
        for (k = 0; k < NKEYS; k++)
            if ((keys >> k & 1u) && ui.prs[k] > p)
                p = ui.prs[k];
        press_raw = p;
    }
    for (k = 0; k < NB; k++) {               /* a button pressed: its name, and what it does here */
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        if (k == B_OCTDN)
            octave_step(-1);
        else if (k == B_OCTUP)
            octave_step(1);
        else if (k == B_REC && FM1B_BLE)
            ui.rec_t = plat_ms();                /* a press: on release (a hold switches Bluetooth) */
        else if (k == B_ENV || k == B_GLO) {     /* K1..K4: ENV toggles the ENV page, GLO the MIX page (else OSC) */
            uint8_t want = k == B_ENV ? PAGE_ENV : PAGE_MIX;
            page = page == want ? PAGE_OSC : want;
            app_say("PAGE", PAGE_NAME[page]);
        } else if (k == B_LFO) {                 /* PULSE, then ROUTE, then back to OSC */
            page = page == PAGE_PULSE ? PAGE_ROUTE : (page == PAGE_ROUTE ? PAGE_OSC : PAGE_PULSE);
            app_say("PAGE", PAGE_NAME[page]);
        } else if (k == B_SEL) {                 /* MODOSC, then MODDST, then back to OSC */
            page = page == PAGE_MODOSC ? PAGE_MODDST : (page == PAGE_MODDST ? PAGE_OSC : PAGE_MODOSC);
            app_say("PAGE", PAGE_NAME[page]);
        } else if (k == B_FX) {                  /* K1..K4: the REVERB page (FX again: OSC) */
            page = page == PAGE_RVB ? PAGE_OSC : PAGE_RVB;
            app_say("PAGE", PAGE_NAME[page]);
        } else if (k == B_EDIT) {                /* SEQ, then STAGES, then back to OSC */
            page = page == PAGE_SEQ ? PAGE_STAGES : (page == PAGE_STAGES ? PAGE_OSC : PAGE_SEQ);
            app_say("PAGE", PAGE_NAME[page]);
        } else if (k == B_SEQ) {                 /* the sequencer's manual advance */
            seq_step_req = 1;
            app_say("SEQ", seq_adv_i == ADV_OFF ? "OFF" : "STEP");
        } else if (k == B_HOME) {                /* the sequencer back to stage 1 */
            seq_reset_req = 1;
            app_say("SEQ", "RESET");
        } else if (k == B_ARP) {                 /* the pulser's manual trigger (TRIG: one cycle; CYCLE: restart) */
            pulse_manual_req = 1;
            app_say("PULSER", pulse_mode_i == EASEL_PULSER_OFF ? "OFF" : "TRIGGER");
        } else if (k == B_PLAY) {
            drone_on ^= 1u;
            app_say("DRONE", drone_on ? "ON" : "OFF");
        } else if (k == B_SAVE) {
            if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
                set_dirty = 0;
                app_say("SAVED", "");
            } else {
                app_say("SAVE", "FAILED");
            }
        } else {
            app_say("BUTTON", BTN_NAME[k]);
        }
    }
    if (FM1B_BLE && ui.rec_t) {             /* REC: held a second, Bluetooth on / off; a press, a device */
        if (btn >> B_REC & 1u) {
            if (plat_ms() - ui.rec_t >= 1000u) {
                ui.rec_t = 0;
                ble_toggle();
            }
        } else {
            ui.rec_t = 0;
            if (FM1B_BLE_CENTRAL && !set.ble_off)
                ble_device_button();
            else
                app_say("BUTTON", "REC");
        }
    }
    for (k = 0; k < NE; k++) {               /* an encoder turned: its count; PRESET also changes the wave */
        char t[12];
        if ((e = plat_enc((int)k)) == 0)
            continue;
        ui.turns[k] += e;
        ui.turned_at[k] = plat_ms();
        ui.redraw = 1;
        if (k == EN_ALGO && FM1B_BLE_CENTRAL && ui.looking) {
            btdev_choose(btdev_pick() + e);
            ble_device_say();
        } else if (k == EN_SELECT) {             /* the PATCH page: a turn opens it, the next ones pick the slot */
            char s[24], n[12];
            if (page == PAGE_PATCH)
                pat_sel = clamp(pat_sel + e, 0, (int32_t)EASEL_MX_SLOTS - 1);
            page = PAGE_PATCH;
            s[0] = 0;
            text_cat(s, "SLOT ");
            int_text(pat_sel + 1, n);
            text_cat(s, n);
            text_cat(s, " ");
            text_cat(s, PAT_STATE_NAME[pat_state[pat_sel]]);
            app_say("PATCH", s);
        } else if (k == EN_ALGO && page == PAGE_ENV) {   /* the envelope's mode (provisional) */
            env_mode_i = clamp(env_mode_i + e, 0, EASEL_ENV_MODES - 1);
            app_say("ENV MODE", ENV_MODE_NAME[env_mode_i]);
        } else if (k == EN_ALGO) {               /* the PERF page, then CLOCK, then PERF again (provisional) */
            page = page == PAGE_PERF ? PAGE_CLOCK : PAGE_PERF;
            app_say("PAGE", PAGE_NAME[page]);
        } else if (is_mod_enc(k)) {
            mod_turn(k, e);
        } else if (k == EN_PRESET) {             /* the main wave: on in turn, both ways, round */
            set.wave = (uint8_t)(((int32_t)set.wave + e % (int32_t)WAVES + (int32_t)WAVES) % (int32_t)WAVES);
            set_dirty = 1;
            app_say("WAVE", WAVE_NAME[set.wave]);
        } else {
            int_text(ui.turns[k], t);
            app_say(ENC_NAME[k], t);
        }
    }
    if (keys != ui.keys || btn != ui.btn)
        ui.redraw = 1;
    ui.keys = keys;
    ui.btn = btn;
    plat_glow(1);                            /* the unlit buttons glow, readable in the dark */
    plat_leds(btn | (set_dirty ? 1u << B_SAVE : 0u), keys);
}

void app_input_only(void) { input(); }

static void cell(int32_t x, int32_t y, int32_t w, const char *s, int on)   /* a labelled box, lit when on */
{
    cv_rect(x, y, w, 18, on ? C_HI : C_LINE);
    cv_text(x + (w - text_w(&FONT_XS, s)) / 2, y + 2, &FONT_XS, s, on ? C_BLACK : C_GRAY);
}

static void key_cell(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t k, uint16_t off)
{
    int32_t v, p;
    cv_rect(x, y, w, h, off);
    if (!(ui.keys >> k & 1u))
        return;
    v = (ui.vel[k] * h + 126) / 127;
    p = (ui.prs[k] * h + 126) / 127;
    cv_rect(x, y + h - v, w, v, C_HI);
    if (p)
        cv_rect(x + 2, y + h - p, w - 4, p, C_WHITE);
}

static void draw(void)
{
    char t[24];
    int32_t note = voice_note;
    uint32_t i, now = plat_ms(), pct = plat_master() * 100u / 4096u;
    static const uint8_t WK[16] = PLAT_WHITE_KEYS, BK[11] = PLAT_BLACK_KEYS;
    /* the header: the name and the note, or a message for a moment */
    cv_begin(240, 32, C_BLACK);
    if (now < ui.msg_until) {
        int32_t x = cv_text(10, 6, &FONT_B, ui.msg[0], C_WHITE);
        cv_text(x + 8, 6, &FONT_B, ui.msg[1], C_HI);
    } else {
        int32_t x = cv_text(10, 6, &FONT_B, APP_NAME, C_WHITE);
        if (FM1B_BLE)                        /* Bluetooth: grey while it waits, lit while a computer is connected */
            x = cv_text(x + 8, 10, &FONT_XS, "BLE", plat_ble_connected() ? C_HI : C_DIM);
        if (FM1B_BLE_CENTRAL)                /* a Bluetooth MIDI device: lit while connected */
            cv_text(x + 6, 10, &FONT_XS, "DEV", plat_ble_device() == BLE_DEV_READY ? C_HI : C_DIM);
        if (note >= 0) {                     /* the note, and the last key's velocity and pressure */
            int32_t x;
            note_name(note, t);
            x = 230 - text_w(&FONT_B, t);
            cv_text(x, 6, &FONT_B, t, C_HI);
            if (ui.keys >> ui.last_key & 1u) {
                char n[24] = "V ";
                int_text(ui.vel[ui.last_key], t);
                text_cat(n, t);
                text_cat(n, "  P ");
                int_text(ui.prs[ui.last_key], t);
                text_cat(n, t);
                cv_text(x - 12 - text_w(&FONT_XS, n), 10, &FONT_XS, n, C_GRAY);
            }
        }
    }
    cv_blit(0, 0);
    /* the buttons, 4 to a row, lit while held; the encoders and their counts, lit for a moment after a turn */
    cv_begin(240, 144, C_BLACK);
    for (i = 0; i < NB; i++)
        cell(4 + (int32_t)(i % 4u) * 58, (int32_t)(i / 4u) * 21, 56, BTN_NAME[i],
             ((ui.btn >> i) & 1u) || (i == (uint32_t)B_ENV && page == PAGE_ENV)    /* ENV / GLO lit on their page */
             || (i == (uint32_t)B_GLO && page == PAGE_MIX)
             || (i == (uint32_t)B_LFO && (page == PAGE_PULSE || page == PAGE_ROUTE))
             || (i == (uint32_t)B_EDIT && (page == PAGE_SEQ || page == PAGE_STAGES))
             || (i == (uint32_t)B_FX && page == PAGE_RVB)
             || (i == (uint32_t)B_SEL && (page == PAGE_MODOSC || page == PAGE_MODDST)));
    for (i = 0; i < NE; i++) {
        int32_t x = 4 + (int32_t)(i % 4u) * 58, y = 88 + (int32_t)(i / 4u) * 28;
        int lit = ui.turned_at[i] && now - ui.turned_at[i] < 300u, env_mode_enc = i == EN_ALGO && page == PAGE_ENV;
        int slot_enc = i == EN_SELECT && page == PAGE_PATCH;
        cv_text(x, y, &FONT_XS, is_mod_enc(i) ? mod_name(i) : (env_mode_enc ? "ENV MODE" : (slot_enc ? "SLOT" : ENC_NAME[i])),
                lit ? C_HI : C_GRAY);
        if (is_mod_enc(i))                   /* K1..K4: the value they set; ALGO on ENV: the mode; SELECT on PATCH:
                                              * the slot; others: their count */
            mod_text(i, t);
        else if (env_mode_enc) {
            t[0] = 0;
            text_cat(t, ENV_MODE_NAME[env_mode_i]);
        } else if (slot_enc)
            int_text(pat_sel + 1, t);
        else
            int_text(ui.turns[i], t);
        cv_text(x, y + 13, &FONT_XS, t, lit ? C_WHITE : C_DIM);
    }
    cv_blit(0, 36);
    /* the keys, black above white: a held key fills to its velocity (amber), its pressure over that (white) */
    cv_begin(240, 60, C_BLACK);
    for (i = 0; i < 16u; i++)
        key_cell(4 + (int32_t)i * 14, 14, 13, 14, WK[i], C_DIM);
    for (i = 0; i < 11u; i++) {
        static const uint8_t AT[11] = {0, 1, 2, 4, 5, 7, 8, 9, 11, 12, 14};   /* the white key each one follows */
        key_cell(4 + (int32_t)AT[i] * 14 + 8, 0, 11, 12, BK[i], C_LINE);
    }
    int_text(last_note, t);
    cv_text(4, 36, &FONT_XS, "NOTE", C_GRAY);
    cv_text(34, 36, &FONT_XS, t, C_HI);
    int_text((int32_t)(cur_hz + 0.5f), t);
    text_cat(t, " HZ");
    cv_text(62, 36, &FONT_XS, t, C_HI);
    if (drone_on)
        cv_text(120, 36, &FONT_XS, "DRONE", C_HI);
    if (midi_count) {                        /* the last MIDI message in, and where from */
        static const char *const PORT[NPORTS] = {"USB", "BLE", "TRS"};
        static const char HEX[] = "0123456789ABCDEF";
        uint32_t m = midi_last, b;
        char h[12];
        for (b = 0; b < 3u; b++) {
            uint32_t v = (m >> (8u + 8u * b)) & 0xFFu;
            h[3 * b] = HEX[v >> 4];
            h[3 * b + 1] = HEX[v & 15u];
            h[3 * b + 2] = b < 2u ? ' ' : 0;
        }
        cv_text(4, 48, &FONT_XS, "MIDI IN", C_GRAY);
        cv_text(52, 48, &FONT_XS, midi_last_port < NPORTS ? PORT[midi_last_port] : "", C_HI);
        cv_text(82, 48, &FONT_XS, h, C_WHITE);
    }
    cv_text(178, 36, &FONT_XS, "VOL", C_GRAY);
    int_text((int32_t)pct, t);
    text_cat(t, "%");
    cv_text(204, 36, &FONT_XS, t, C_HI);
    cv_blit(0, 180);
}

void app_ui_init(void)
{
    touch_on(1);                             /* velocity and pressure: the keys' readings on */
    lcd_fill(0, 0, 240, 240, C_BLACK);
    ui.redraw = 1;
}

void app_frame(void)
{
    static uint32_t last_pct, lit_until, last_ble, last_midi;
    uint32_t i, now = plat_ms(), pct = plat_master() * 100u / 4096u;
    input();
    speak();
    for (i = 0; i < NE; i++)                 /* an encoder's light goes out */
        if (ui.turned_at[i] && now - ui.turned_at[i] < 400u && now > lit_until)
            lit_until = ui.turned_at[i] + 300u;
    if (lit_until && now >= lit_until) {
        lit_until = 0;
        ui.redraw = 1;
    }
    if (FM1B_BLE_CENTRAL) {                  /* looking: a device found is named at once (REC connects to it) */
        static int found;
        int n = ui.looking ? btdev_count() : 0, ev;
        btdev_page(ui.looking && !set.ble_off);
        if (n > found && btdev_pick() < n)
            ble_device_say();
        found = n;
        while ((ev = btdev_event()) != BTDEV_NONE)   /* a device connected, given up or lost */
            if (ev == BTDEV_CONNECTED || ev == BTDEV_NO_ANSWER || ev == BTDEV_LOST)
                app_say("DEVICE", btdev_word(ev));
    }
    if (midi_count != last_midi) {
        last_midi = midi_count;
        ui.redraw = 1;
    }
    if (pct != last_pct || (uint32_t)(plat_ble_connected() | plat_ble_device() << 1) != last_ble ||
        (ui.msg_until && now >= ui.msg_until)) {
        last_pct = pct;
        last_ble = (uint32_t)(plat_ble_connected() | plat_ble_device() << 1);
        if (now >= ui.msg_until)
            ui.msg_until = 0;
        ui.redraw = 1;
    }
    if (ui.redraw) {
        ui.redraw = 0;
        draw();
    }
}

/* ------------------------------------------------------------ companion --- */
/* the computer's side (fm1.toml companion = true: docs/COMPANION.md): the saved settings are a file a page can
 * download and send back (app.h APP_FILE_OBJS); the platform checks a file whole before it saves it */
int app_file_busy(void) { return 0; }   /* (nothing plays on its own here: a file may come at any time) */
void app_file_changed(uint32_t obj)      /* the computer replaced the settings: use them */
{
    if (obj != OBJ_SETTINGS)
        return;
    settings_load();
    set_dirty = 0;
    ui.redraw = 1;
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "octave"))
        *got = set.octave;
    else if (!strcmp(what, "wave"))
        *got = set.wave;
    else if (!strcmp(what, "note"))
        *got = voice_note;
    else if (!strcmp(what, "pitch100"))      /* the oscillator's frequency, Hz x 100 */
        *got = (int)(cur_hz * 100.0f + 0.5f);
    else if (!strcmp(what, "velq"))          /* the sounding note's velocity, 0..127 */
        *got = (int)(voice_vel * 127.0f + 0.5f);
    else if (!strcmp(what, "held"))          /* notes held now, keyboard and MIDI */
        *got = notes.n;
    else if (!strcmp(what, "kdrop"))         /* keyboard events the ring dropped */
        *got = (int)kev_dropped;
    else if (!strcmp(what, "lastnote"))
        *got = last_note;
    else if (!strcmp(what, "ratio1000"))     /* K1: the modulator's ratio x 1000 */
        *got = MOD_RATIO_X1000[mod_ratio_i];
    else if (!strcmp(what, "pm100"))         /* K2: the PM index in turns x 100 */
        *got = pm_idx_q * 5;
    else if (!strcmp(what, "fold"))          /* K3: % */
        *got = fold_pct;
    else if (!strcmp(what, "am"))            /* K4: % */
        *got = am_pct;
    else if (!strcmp(what, "page"))          /* 0 OSC, 1 ENV */
        *got = page;
    else if (!strcmp(what, "attack_ms"))     /* ENV page K1..K4 */
        *got = env_ms(env_a_i);
    else if (!strcmp(what, "sustain_ms"))
        *got = sus_ms(env_s_i);
    else if (!strcmp(what, "decay_ms"))
        *got = env_ms(env_d_i);
    else if (!strcmp(what, "lpg"))           /* 0 off (bypass), 1 VCA, 2 LPF, 3 BOTH */
        *got = lpg_mode_i;
    else if (!strcmp(what, "lpgmix"))        /* bypass 0 .. 256 LPG path */
        *got = lpg_mix;
    else if (!strcmp(what, "env1000"))       /* the envelope and the vactrol cell now, x 1000 */
        *got = (int)(env.level * 1000.0f + 0.5f);
    else if (!strcmp(what, "porta"))         /* PERF page: 0 off, 1 on, 2 legato */
        *got = porta_i;
    else if (!strcmp(what, "glide_ms"))
        *got = GLIDE_MS[clamp(glide_i, 0, GLIDE_N - 1)];
    else if (!strcmp(what, "press_bi"))      /* 0 unipolar, 1 bipolar */
        *got = press_bi;
    else if (!strcmp(what, "seq_cont"))      /* 0 quantised, 1 continuous */
        *got = seq_cont;
    else if (!strcmp(what, "press_raw"))     /* the held keys' highest pressure, 0..127 (main loop) */
        *got = press_raw;
    else if (!strcmp(what, "press1000"))     /* the PRESSURE source as smoothed, 0..1 x 1000 */
        *got = (int)(press_sm * 1000.0f + 0.5f);
    else if (!strcmp(what, "glide100"))      /* the glide's pitch now, MIDI note x 100 */
        *got = (int)(glide.cur * 100.0f + 0.5f);
    else if (!strcmp(what, "arp"))           /* CLOCK page: 0 off, 1 up, 2 down, 3 updown, 4 random */
        *got = arp_i;
    else if (!strcmp(what, "arp_note"))      /* the arpeggio's note sounding, -1 none */
        *got = arp_note;
    else if (!strcmp(what, "sync"))          /* 0 internal, 1 MIDI */
        *got = sync_i;
    else if (!strcmp(what, "clk_div"))       /* MIDI clock ticks per firing */
        *got = CLK_DIV[clamp(div_i, 0, CLK_DIV_N - 1)];
    else if (!strcmp(what, "clk_run"))       /* Start / Continue: 1, Stop: 0 */
        *got = clk.running;
    else if (!strcmp(what, "clk_ticks"))     /* clock ticks seen since boot */
        *got = (int)clk.ticks;
    else if (!strcmp(what, "clk_pos"))       /* ticks since Start */
        *got = (int)clk.pos;
    else if (!strcmp(what, "clk_bpm10"))     /* the measured tempo, BPM x 10 (0: unknown) */
        *got = clk.per > 0.0f ? (int)(44100.0f * 600.0f / (clk.per * (float)EASEL_CLOCK_PPQN) + 0.5f) : 0;
    else if (!strcmp(what, "pat_sel"))       /* PATCH page: the slot edited, 1..16; and its cord as the page holds it */
        *got = pat_sel + 1;
    else if (!strcmp(what, "pat_src"))       /* easel_mx_src_t */
        *got = pat_src[pat_sel];
    else if (!strcmp(what, "pat_dst"))       /* easel_mx_dst_t */
        *got = pat_dst[pat_sel];
    else if (!strcmp(what, "pat_depth"))     /* % */
        *got = pat_depth[pat_sel];
    else if (!strcmp(what, "pat_state"))     /* 0 empty, 1 off, 2 on */
        *got = pat_state[pat_sel];
    else if (!strcmp(what, "mx_used"))       /* the matrix: slots in use (fading ones too) */
    {
        int k, u = 0;
        for (k = 0; k < (int)EASEL_MX_SLOTS; k++) u += mx.c[k].used;
        *got = u;
    }
    else if (!strcmp(what, "mx_dup"))        /* the slot edited is a duplicate */
        *got = mx.dup[pat_sel];
    else if (!strcmp(what, "mx_busy"))
        *got = easel_mx_busy(&mx);
    else if (!strcmp(what, "mx_ticks"))      /* ticks evaluated since boot */
        *got = (int)mx.ticks;
    else if (!strncmp(what, "mxv", 3))       /* mxvN: destination N's offset now, in its unit, x 1000 */
    {
        float v = easel_mx_value(&mx, (easel_mx_dst_t)(atoi(what + 3) % EASEL_MX_DST_COUNT)) * 1000.0f;
        *got = (int)(v < 0.0f ? v - 0.5f : v + 0.5f);
    }
    else if (!strcmp(what, "env_mode"))      /* ALGO on the ENV page: 0 sustained, 1 transient */
        *got = env_mode_i;
    else if (!strcmp(what, "env_stage"))     /* 0 idle, 1 attack, 2 sustain, 3 decay */
        *got = env.stage;
    else if (!strcmp(what, "envcv1000"))     /* the envelope's CV (env_cv), the block's last sample, x 1000 */
        *got = (int)(env_cv[APP_BLOCK - 1] * 1000.0f + 0.5f);
    else if (!strncmp(what, "envnorm", 7))   /* envnormN: EP_* N on the time curve, x 1000 */
        *got = (int)(env_param_norm(atoi(what + 7) % EP_COUNT) * 1000.0f + 0.5f);
    else if (!strcmp(what, "cell1000"))
        *got = (int)(vac.l * 1000.0f + 0.5f);
    else if (!strcmp(what, "mix1"))          /* MIX page: the channels' levels, % */
        *got = mix1_pct;
    else if (!strcmp(what, "mix2"))
        *got = mix2_pct;
    else if (!strcmp(what, "lpg2"))          /* LPG 2's mode: 0 VCA, 1 LPF, 2 BOTH */
        *got = lpg2_mode_i;
    else if (!strcmp(what, "src2"))          /* LPG 2's source: 0 envelope, 1 open */
        *got = lpg2_src;
    else if (!strcmp(what, "cell2_1000"))    /* LPG 2's vactrol cell now, x 1000 */
        *got = (int)(vac2.l * 1000.0f + 0.5f);
    else if (!strcmp(what, "pulser"))        /* PULSE page: 0 off, 1 trig, 2 cycle */
        *got = pulse_mode_i;
    else if (!strcmp(what, "period_ms"))
        *got = period_ms();
    else if (!strcmp(what, "rnd_pitch"))     /* semitones */
        *got = rnd_pitch_st;
    else if (!strcmp(what, "rnd_tim"))       /* % */
        *got = rnd_tim_pct;
    else if (!strcmp(what, "lpg1_src"))      /* ROUTE page: 0 env, 1 open, 2 pulse */
        *got = lpg1_src;
    else if (!strcmp(what, "env_trig"))      /* 0 keys, 1 pulse, 2 both */
        *got = env_trig_src;
    else if (!strcmp(what, "pulse_ext"))     /* 0 off, 1 keys */
        *got = pulse_ext;
    else if (!strcmp(what, "rnd_trig"))      /* 0 keys, 1 pulse, 2 both */
        *got = rnd_trig_src;
    else if (!strcmp(what, "pulses"))        /* the pulser's firings since boot */
        *got = (int)pulser.count;
    else if (!strcmp(what, "rnd_count"))     /* random draws (triggers) since boot */
        *got = (int)rnd.count;
    else if (!strncmp(what, "rnd", 3) && what[3] >= '0' && what[3] <= '3' && !what[4])   /* rnd0..rnd3: x 1000 */
        *got = (int)(rnd.v[what[3] - '0'] * 1000.0f + 0.5f);
    else if (!strcmp(what, "ev_dropped"))    /* events lost to a full list: pulser, advances, pulses, cuts */
        *got = (int)(pev.dropped + adv_ev.dropped + sev.dropped + cut_ev.dropped);
    else if (!strcmp(what, "seq_adv"))       /* SEQ page: 0 off, 1 manual, 2 pulse, 3 keys, 4 pulse + keys */
        *got = seq_adv_i;
    else if (!strcmp(what, "seq_len"))
        *got = seq_len;
    else if (!strcmp(what, "seq_pitch"))     /* semitones */
        *got = seq_pitch_st;
    else if (!strcmp(what, "seq_tim"))       /* % */
        *got = seq_tim_pct;
    else if (!strcmp(what, "seq_sel"))       /* STAGES page: the stage edited, 1..5 */
        *got = seq_sel + 1;
    else if (!strcmp(what, "seq_stage"))     /* the stage playing, 1..5 */
        *got = seq.stage + 1;
    else if (!strcmp(what, "seq_steps"))     /* advances since boot */
        *got = (int)seq.steps;
    else if (!strcmp(what, "seq_pulses"))    /* pulses sent since boot */
        *got = (int)seq.pulses;
    else if (!strncmp(what, "seq_val", 7) && what[7] >= '1' && what[7] <= '5' && !what[8])   /* seq_val1..5: % */
        *got = seq_val[what[7] - '1'];
    else if (!strcmp(what, "mod_wave"))      /* MODOSC page: 0 sine, 1 triangle, 2 saw, 3 pulse */
        *got = osc_pv[P_MOD_WAVE];
    else if (!strcmp(what, "mod_mode"))      /* 0 track (ratio), 1 free */
        *got = osc_pv[P_MOD_MODE];
    else if (!strcmp(what, "mod_note"))      /* the free frequency's note, 440 * 2^((n - 69) / 12) */
        *got = osc_pv[P_MOD_NOTE];
    else if (!strcmp(what, "mod_fine"))      /* cents */
        *got = osc_pv[P_MOD_FINE];
    else if (!strcmp(what, "mod_hz1000"))    /* the free frequency, Hz x 1000 */
        *got = (int)(mod_free_hz() * 1000.0f + 0.5f);
    else if (!strcmp(what, "pitch_mod"))     /* MODDST page: octaves x 100 */
        *got = osc_pv[P_PITCH_MOD];
    else if (!strcmp(what, "tim_mod"))       /* % */
        *got = osc_pv[P_TIM_MOD];
    else if (!strcmp(what, "pw"))            /* % */
        *got = osc_pv[P_PW];
    else if (!strncmp(what, "pnorm", 5))     /* pnormN: parameter N (OSC_PARAM row) as 0..1000 */
        *got = (int)(param_norm(atoi(what + 5) % P_COUNT) * 1000.0f + 0.5f);
    else if (!strcmp(what, "rvb_amt"))       /* REVERB page: % */
        *got = rvb_amt;
    else if (!strcmp(what, "rvb_decay_ms"))
        *got = rvb_ms();
    else if (!strcmp(what, "rvb_damp"))
        *got = rvb_damp;
    else if (!strcmp(what, "rvb_char"))
        *got = rvb_char;
    else if (!strcmp(what, "rvb_active"))    /* the springs running (amount or its ramp above 0) */
        *got = spring.active;
    else if (!strncmp(what, "seq_pulse", 9) && what[9] >= '1' && what[9] <= '5' && !what[10])   /* seq_pulse1..5 */
        *got = seq_pulse_on[what[9] - '1'];
    else if (!strcmp(what, "drone"))
        *got = drone_on;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "vel"))           /* the last key's velocity and pressure */
        *got = ui.vel[ui.last_key];
    else if (!strcmp(what, "prs"))
        *got = ui.prs[ui.last_key];
    else if (!strncmp(what, "turns", 5))    /* turnsN: encoder N's count (plat.h EN_*) */
        *got = ui.turns[atoi(what + 5) % NE];
    else
        return 0;
    return 1;
}
#endif
